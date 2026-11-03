#include "core/scanner.hpp"

#include "core/path_util.hpp"
#include "nt_api.hpp"

#include <blockingconcurrentqueue.h>
#include <winioctl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <memory_resource>
#include <mutex>
#include <stop_token>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace hoversize::core
{

namespace detail
{

// 1 回の走査で共有する状態。ScanJob と、キュー内・処理中のタスクが shared_ptr で持つ
struct ScanState
{
  ScanState() = default;
  ~ScanState();
  ScanState(const ScanState&) = delete;
  ScanState& operator=(const ScanState&) = delete;

  std::wstring root;
  HWND notify_hwnd = nullptr;
  UINT notify_message = 0;
  uint32_t id = 0;
  bool use_native_api = true;
  uint32_t requested_workers = 0;
  // 制限時間 (timeout が 0 なら time_point::max())
  std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::time_point::max();

  std::stop_source stop;
  // 同時に使うスレッド数の上限。ルートのタスクがボリュームの種類から決める (それまでは 1)
  std::atomic<uint32_t> max_workers{ 1 };
  // 未完了のタスク数 (キュー内 + 処理中)。0 になったら走査の終了
  std::atomic<uint32_t> outstanding{ 0 };
  // FileIdExtdDirectoryInfo に対応しない FS (FAT 等) なら true にして FileFullDirectoryInfo を使う
  std::atomic<bool> use_full_info{ false };
  std::atomic<uint64_t> last_notify_tick{ 0 };

  std::atomic<uint64_t> total_bytes{ 0 };
  std::atomic<uint64_t> allocated_bytes{ 0 };
  std::atomic<uint32_t> file_count{ 0 };
  std::atomic<uint32_t> folder_count{ 0 };
  std::atomic<bool> partial{ false };
  std::atomic<bool> cancelled{ false };
  std::atomic<bool> timed_out{ false };
  std::atomic<bool> finished{ false };

  // 直下の列挙が終わった時点で一度だけ書き込み、child_folders_ready で公開する
  std::vector<std::wstring> child_folder_names;
  bool has_more_child_folders = false;
  std::atomic<bool> child_folders_ready{ false };

  // 直下の子フォルダーごとの集計 (ScanOptions::collect_children)。ルートの列挙が終わった時点で作り、
  // それ以降は各要素の値だけが変わる (子のタスクはその後でキューに積まれるので、作った内容は見える)
  struct Child
  {
    std::array<uint8_t, 16> file_id{};
    std::atomic<uint64_t> total_bytes{ 0 };
    std::atomic<uint64_t> allocated_bytes{ 0 };
    std::atomic<uint32_t> file_count{ 0 };
    std::atomic<uint32_t> folder_count{ 0 };
    std::atomic<bool> partial{ false };
    // この子の配下を処理中の単位 (子自身を辿り始めたもの、または配下の一部を渡されたタスク) の数。0 になったら読み終えた
    std::atomic<uint32_t> pending{ 0 };
    // 子自身の直下の子フォルダー名 (子自身を列挙するスレッドが 1 回だけ書く。pending の減算で完了を判定するスレッドへ見える)
    std::vector<std::wstring> child_folder_names;
    bool has_more_child_folders = false;
  };
  bool collect_children = false;
  uint32_t child_min_entries = 0;
  // 配下を読まずに値を使える直下の子 (ScanOptions::known_children)。読むだけで変更しない
  std::shared_ptr<const std::vector<KnownFolder>> known_children;
  std::atomic<uint32_t> reused_children{ 0 };
  std::unique_ptr<Child[]> children;
  size_t child_count = 0;
  std::mutex completed_mutex;
  std::vector<ChildScanResult> completed_children;

  // この走査のタスクを処理中のスレッド。停止後に、応答しないネットワークドライブ等で止まっている
  // 同期 I/O (NtOpenFile・NtQueryDirectoryFileEx 等) を CancelSynchronousIo で取り消すために使う
  std::mutex busy_mutex;
  std::vector<HANDLE> busy_threads;
  // 制限時間になったら停止を要求し、停止後は処理中のスレッドの同期 I/O を一定間隔で取り消す (スレッドプールのタイマー)
  PTP_TIMER stop_timer = nullptr;
};

} // namespace detail

namespace
{

using detail::ScanState;

// ネットワークドライブ (SMB) で 1 回に返せる上限に合わせる
constexpr ULONG kDirectoryBufferSize = 64 * 1024;
constexpr uint64_t kProgressIntervalMs = 100;
constexpr uint32_t kMaxPoolThreads = 8;
// ネットワークドライブは遅延を隠すために並列化するが、サーバーへの負荷を考えて抑える
constexpr uint32_t kNetworkWorkers = 4;
// タスクごとの一時メモリ (pmr) の初期領域。超えた分だけヒープから確保する
constexpr size_t kArenaInitialSize = size_t{ 16 } * 1024;
// 停止後に同期 I/O の取り消しを繰り返す間隔 (I/O に入る直前に取り消すと空振りするので、走査が終わるまで繰り返す)
constexpr DWORD kCancelRetryMs = 100;

bool IsDotEntry(std::wstring_view name) noexcept
{
  return name == L"." || name == L"..";
}

// FILE_ID_EXTD_DIR_INFO / FILE_FULL_DIR_INFO の共通部分
// (NtQueryDirectoryFileEx の FILE_ID_EXTD_DIR_INFORMATION / FILE_FULL_DIR_INFORMATION と同じレイアウト)
struct DirEntry
{
  DWORD attributes;
  uint64_t size;
  uint64_t allocated;
  std::wstring_view name;
  const FILE_ID_128* file_id; // FILE_FULL_DIR_INFO (FAT 等) では nullptr
};

// 列挙バッファー内のエントリを順に fn へ渡す
template <typename Info, typename Fn>
void ForEachEntry(const std::byte* buffer, Fn&& fn)
{
  for (const std::byte* cursor = buffer;;)
  {
    const auto* info = reinterpret_cast<const Info*>(cursor);
    const FILE_ID_128* file_id = nullptr;
    if constexpr (std::is_same_v<Info, FILE_ID_EXTD_DIR_INFO>)
    {
      file_id = &info->FileId;
    }
    fn(DirEntry{ info->FileAttributes, static_cast<uint64_t>(info->EndOfFile.QuadPart), static_cast<uint64_t>(info->AllocationSize.QuadPart), std::wstring_view(info->FileName, info->FileNameLength / sizeof(WCHAR)), file_id });
    if (info->NextEntryOffset == 0)
    {
      break;
    }
    cursor += info->NextEntryOffset;
  }
}

enum class ReadStatus : uint8_t
{
  kData,
  kEnd,
  kError,
};

// ディレクトリの続きを buffer へ読み込む。full_info には使った情報クラスを返す
ReadStatus ReadDirectory(ScanState& state, HANDLE directory, std::byte* buffer, bool& full_info)
{
  const nt::Api& api = nt::GetApi();
  while (true)
  {
    full_info = state.use_full_info.load(std::memory_order_relaxed);
    bool unsupported_class = false;
    if (state.use_native_api && api.query_directory_file_ex)
    {
      IO_STATUS_BLOCK io{};
      const NTSTATUS status = api.query_directory_file_ex(directory, nullptr, nullptr, nullptr, &io, buffer, kDirectoryBufferSize, full_info ? nt::kFileFullDirectoryInformation : nt::kFileIdExtdDirectoryInformation, 0, nullptr);
      if (status == nt::kStatusNoMoreFiles || status == nt::kStatusNoSuchFile)
      {
        return ReadStatus::kEnd;
      }
      if (status >= 0)
      {
        return io.Information == 0 ? ReadStatus::kEnd : ReadStatus::kData;
      }
      unsupported_class = status == nt::kStatusInvalidInfoClass || status == nt::kStatusInvalidParameter || status == nt::kStatusNotSupported;
    }
    else
    {
      if (GetFileInformationByHandleEx(directory, full_info ? FileFullDirectoryInfo : FileIdExtdDirectoryInfo, buffer, kDirectoryBufferSize))
      {
        return ReadStatus::kData;
      }
      const DWORD error = GetLastError();
      if (error == ERROR_NO_MORE_FILES || error == ERROR_FILE_NOT_FOUND)
      {
        return ReadStatus::kEnd;
      }
      unsupported_class = error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED || error == ERROR_INVALID_FUNCTION;
    }

    if (!unsupported_class || full_info)
    {
      return ReadStatus::kError;
    }
    // 失敗した呼び出しでは列挙位置が進まないので、同じハンドルのまま情報クラスを切り替えられる
    state.use_full_info.store(true, std::memory_order_relaxed);
  }
}

HANDLE OpenRootDirectory(const std::wstring& root)
{
  HANDLE handle = CreateFileW(ToExtendedLengthPath(root).c_str(), FILE_LIST_DIRECTORY | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  return handle == INVALID_HANDLE_VALUE ? nullptr : handle;
}

// 親ディレクトリのハンドルからの相対名で開く (フルパスの文字列を組み立てない)
HANDLE OpenChildDirectory(HANDLE parent, std::wstring_view name)
{
  const nt::Api& api = nt::GetApi();
  if (!api.open_file)
  {
    return nullptr;
  }

  const auto bytes = static_cast<USHORT>(name.size() * sizeof(wchar_t));
  UNICODE_STRING object_name{ bytes, bytes, const_cast<PWSTR>(name.data()) };
  OBJECT_ATTRIBUTES attributes{};
  // 列挙で得た名前そのものなので大文字小文字を区別して開く (大文字小文字を区別するフォルダーにも対応)
  InitializeObjectAttributes(&attributes, &object_name, 0, parent, nullptr);
  IO_STATUS_BLOCK io{};
  HANDLE handle = nullptr;
  const NTSTATUS status = api.open_file(&handle, FILE_LIST_DIRECTORY | SYNCHRONIZE, &attributes, &io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nt::kFileDirectoryFile | nt::kFileSynchronousIoNonalert | nt::kFileOpenForBackupIntent);
  return status >= 0 ? handle : nullptr;
}

// ボリュームの種類から同時に使うスレッド数を決める
uint32_t DetectWorkers(const std::wstring& root, uint32_t pool_threads)
{
  std::array<wchar_t, MAX_PATH> volume_path{};
  if (!GetVolumePathNameW(root.c_str(), volume_path.data(), static_cast<DWORD>(volume_path.size())))
  {
    return pool_threads;
  }
  if (GetDriveTypeW(volume_path.data()) == DRIVE_REMOTE)
  {
    return std::min(kNetworkWorkers, pool_threads);
  }

  // "C:\" -> "\\?\Volume{...}\" -> 末尾の \ を除くとボリュームそのものを開ける (アクセス権 0 なら管理者権限は不要)
  std::array<wchar_t, 64> volume_name{};
  if (!GetVolumeNameForVolumeMountPointW(volume_path.data(), volume_name.data(), static_cast<DWORD>(volume_name.size())))
  {
    return pool_threads;
  }
  std::wstring device(volume_name.data());
  if (!device.empty() && device.back() == L'\\')
  {
    device.pop_back();
  }
  HANDLE volume = CreateFileW(device.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (volume == INVALID_HANDLE_VALUE)
  {
    return pool_threads;
  }

  STORAGE_PROPERTY_QUERY query{};
  query.PropertyId = StorageDeviceSeekPenaltyProperty;
  query.QueryType = PropertyStandardQuery;
  DEVICE_SEEK_PENALTY_DESCRIPTOR descriptor{};
  DWORD returned = 0;
  const BOOL ok = DeviceIoControl(volume, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), &descriptor, sizeof(descriptor), &returned, nullptr);
  CloseHandle(volume);
  // HDD は並列に読むとシークが増えて遅くなる
  return ok && descriptor.IncursSeekPenalty ? 1 : pool_threads;
}

void PostNotify(const ScanState& state)
{
  if (state.notify_hwnd)
  {
    PostMessageW(state.notify_hwnd, state.notify_message, state.id, 0);
  }
}

void MaybeNotifyProgress(ScanState& state)
{
  if (!state.notify_hwnd)
  {
    return;
  }
  const uint64_t now = GetTickCount64();
  uint64_t last = state.last_notify_tick.load(std::memory_order_relaxed);
  // 複数のスレッドが同時に間隔を超えても、通知するのは 1 つだけ
  if (now - last >= kProgressIntervalMs && state.last_notify_tick.compare_exchange_strong(last, now, std::memory_order_relaxed))
  {
    PostNotify(state);
  }
}

// 停止要求・プールの破棄・制限時間のいずれかで走査をやめるべきか。
// 制限時間を超えたら timed_out を立ててから停止を要求する (他のスレッドも停止要求を見て止まる)
bool ShouldStop(ScanState& state, const std::stop_token& pool_stop)
{
  if (pool_stop.stop_requested() || state.stop.stop_requested())
  {
    return true;
  }
  if (std::chrono::steady_clock::now() >= state.deadline)
  {
    state.timed_out.store(true, std::memory_order_release);
    state.stop.request_stop();
    return true;
  }
  return false;
}

// 読めない項目があったことを記録する (child は、その項目がどの直下の子の配下か。-1 ならどの子でもない)。
// 停止後に取り消された I/O の失敗は、アクセスできなかった項目として扱わない
void MarkPartial(ScanState& state, int32_t child) noexcept
{
  if (!state.stop.stop_requested())
  {
    state.partial.store(true, std::memory_order_relaxed);
    if (child >= 0)
    {
      state.children[static_cast<size_t>(child)].partial.store(true, std::memory_order_relaxed);
    }
  }
}

// 直下の子の配下を処理する単位が 1 つ終わった。最後の単位なら、その子は読み終えたので結果を集める
void FinishChildUnit(ScanState& state, int32_t child)
{
  ScanState::Child& entry = state.children[static_cast<size_t>(child)];
  if (entry.pending.fetch_sub(1, std::memory_order_acq_rel) != 1)
  {
    return;
  }
  ChildScanResult result;
  result.file_id = entry.file_id;
  result.stats.total_bytes = entry.total_bytes.load(std::memory_order_relaxed);
  result.stats.allocated_bytes = entry.allocated_bytes.load(std::memory_order_relaxed);
  result.stats.file_count = entry.file_count.load(std::memory_order_relaxed);
  result.stats.folder_count = entry.folder_count.load(std::memory_order_relaxed);
  result.stats.is_partial = entry.partial.load(std::memory_order_relaxed);
  result.stats.is_complete = true;
  if (static_cast<uint64_t>(result.stats.file_count) + result.stats.folder_count < state.child_min_entries)
  {
    return; // 小さい子は読み直してもすぐ終わる
  }
  result.stats.child_folder_names = std::move(entry.child_folder_names);
  result.stats.has_more_child_folders = entry.has_more_child_folders;
  const std::scoped_lock lock(state.completed_mutex);
  state.completed_children.push_back(std::move(result));
}

// 処理中のスレッドが止まっている同期 I/O を取り消す (処理中の登録・解除と同じロックの中で行うので、
// 別の走査のタスクへ移ったスレッドの I/O は取り消さない)
void CancelBlockingIo(ScanState& state) noexcept
{
  const std::scoped_lock lock(state.busy_mutex);
  for (HANDLE thread : state.busy_threads)
  {
    CancelSynchronousIo(thread);
  }
}

// due 後に初めて発火し、以降は kCancelRetryMs 間隔で発火させる
void ArmStopTimer(PTP_TIMER timer, std::chrono::milliseconds due) noexcept
{
  // 負の値は相対時間 (100 ns 単位)。最短でも 1 (100 ns) にする
  const int64_t relative = -std::max<int64_t>(due.count() * 10'000, 1);
  ULARGE_INTEGER value{};
  value.QuadPart = static_cast<uint64_t>(relative);
  FILETIME due_time{ value.LowPart, value.HighPart };
  SetThreadpoolTimer(timer, &due_time, kCancelRetryMs, 0);
}

// 制限時間・停止要求のタイマー。走査中の 1 回の I/O が返らなくても、制限時間・停止要求で打ち切れるようにする
void CALLBACK OnStopTimer(PTP_CALLBACK_INSTANCE, void* context, PTP_TIMER timer)
{
  auto& state = *static_cast<ScanState*>(context);
  if (state.finished.load(std::memory_order_acquire))
  {
    SetThreadpoolTimer(timer, nullptr, 0, 0);
    return;
  }
  if (!state.stop.stop_requested())
  {
    // 制限時間になった。ShouldStop と同じく、timed_out を立ててから停止を要求する
    state.timed_out.store(true, std::memory_order_release);
    state.stop.request_stop();
  }
  CancelBlockingIo(state);
}

void PublishChildFolders(ScanState& state, std::vector<std::wstring> names, bool has_more)
{
  state.child_folder_names = std::move(names);
  state.has_more_child_folders = has_more;
  state.child_folders_ready.store(true, std::memory_order_release);
}

struct Task
{
  std::shared_ptr<ScanState> state; // nullptr ならスレッド終了の合図
  HANDLE directory = nullptr; // nullptr ならルートを開くところから始める
  int32_t child = -1; // directory がどの直下の子の配下か (子の集計をしないとき・どの子でもないときは -1)
  bool child_root = false; // directory が直下の子そのもの
};

// 走査中のディレクトリ。子ディレクトリ名はタスクごとの pmr 領域に置く
struct Frame
{
  Frame(HANDLE directory, std::pmr::memory_resource* memory, int32_t child_index = -1, bool starts_unit = false)
    : handle(directory)
    , names(memory)
    , spans(memory)
    , child(child_index)
    , unit_root(starts_unit)
  {
  }

  HANDLE handle;
  std::pmr::vector<wchar_t> names; // 子ディレクトリ名を連結したもの
  std::pmr::vector<std::pair<uint32_t, uint32_t>> spans; // names 内の (開始位置, 長さ)
  size_t next = 0; // 次に開く子ディレクトリ
  int32_t child; // どの直下の子の配下か (-1 ならどの子でもない)
  bool unit_root; // 直下の子の配下を処理する単位の起点 (このフレームを閉じたら FinishChildUnit)
};

// ListDirectory に渡す、列挙するディレクトリの位置づけ
struct ListContext
{
  bool is_root = false; // 走査のルート
  bool is_child_root = false; // 直下の子そのもの (子自身の直下の子フォルダー名を記録する)
  int32_t child = -1; // どの直下の子の配下か
  std::vector<std::array<uint8_t, 16>>* child_ids = nullptr; // ルートのとき、辿る子ディレクトリの FileID を spans と同じ順に集める
  bool* child_ids_missing = nullptr; // FileID の無いエントリがあった (FAT 等)
};

} // namespace

struct ScanPool::Impl
{
  explicit Impl(uint32_t threads);
  ~Impl();

  void Submit(Task task);
  void WorkerLoop(const std::stop_token& stop);
  void ProcessTask(Task& task, std::byte* buffer, std::pmr::memory_resource* memory, const std::stop_token& pool_stop);
  void ListDirectory(ScanState& state, Frame& frame, std::byte* buffer, const ListContext& context, const std::stop_token& pool_stop);
  bool ShouldDonate(const ScanState& state) const noexcept;
  static void FinishTask(const std::shared_ptr<ScanState>& state);

  uint32_t thread_count;
  moodycamel::BlockingConcurrentQueue<Task> queue;
  std::atomic<uint32_t> idle_workers{ 0 };
  std::vector<std::jthread> workers;
};

ScanPool::Impl::Impl(uint32_t threads)
  : thread_count(threads)
{
  workers.reserve(thread_count);
  for (uint32_t i = 0; i < thread_count; ++i)
  {
    workers.emplace_back([this](const std::stop_token& stop)
    {
      WorkerLoop(stop);
    });
  }
}

ScanPool::Impl::~Impl()
{
  for (std::jthread& worker : workers)
  {
    worker.request_stop();
  }
  for (uint32_t i = 0; i < thread_count; ++i)
  {
    queue.enqueue(Task{});
  }
  // 応答しないネットワークドライブ等の同期 I/O で止まっているスレッドは、I/O を取り消して終了させる
  for (std::jthread& worker : workers)
  {
    while (WaitForSingleObject(worker.native_handle(), kCancelRetryMs) == WAIT_TIMEOUT)
    {
      CancelSynchronousIo(worker.native_handle());
    }
  }
  workers.clear(); // join

  // 終了の合図より後に積まれたタスクを片付ける
  Task task;
  while (queue.try_dequeue(task))
  {
    if (task.directory)
    {
      CloseHandle(task.directory);
    }
    if (task.state)
    {
      task.state->cancelled.store(true, std::memory_order_release);
      FinishTask(task.state);
    }
  }
}

void ScanPool::Impl::Submit(Task task)
{
  task.state->outstanding.fetch_add(1, std::memory_order_relaxed);
  queue.enqueue(std::move(task));
}

bool ScanPool::Impl::ShouldDonate(const ScanState& state) const noexcept
{
  // 手の空いているスレッドがいて、この走査の並列数に余裕があるときだけ子ディレクトリを渡す
  // (渡さなければ自分で深さ優先に辿るので、開いたままのハンドルは深さ分だけで済む)
  return idle_workers.load(std::memory_order_relaxed) > queue.size_approx() && state.outstanding.load(std::memory_order_relaxed) < state.max_workers.load(std::memory_order_relaxed);
}

void ScanPool::Impl::FinishTask(const std::shared_ptr<ScanState>& state)
{
  if (state->outstanding.fetch_sub(1, std::memory_order_acq_rel) != 1)
  {
    return;
  }
  state->finished.store(true, std::memory_order_release);
  state->finished.notify_all();
  PostNotify(*state);
}

void ScanPool::Impl::WorkerLoop(const std::stop_token& stop)
{
  // CPU・I/O・メモリの優先度を下げる (長い制限時間で大きなフォルダーを走査し続けても、他のアプリの操作を妨げないため)
  SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);
  // CancelSynchronousIo には実ハンドルが要る (GetCurrentThread は疑似ハンドル)
  HANDLE self = nullptr;
  DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, THREAD_TERMINATE, FALSE, 0);

  const auto buffer = std::make_unique<std::byte[]>(kDirectoryBufferSize); // new[] は 16 バイト境界 (要件は 8 バイト)
  std::array<std::byte, kArenaInitialSize> arena_initial{};
  while (true)
  {
    Task task;
    idle_workers.fetch_add(1, std::memory_order_relaxed);
    queue.wait_dequeue(task);
    idle_workers.fetch_sub(1, std::memory_order_relaxed);
    if (!task.state)
    {
      break;
    }

    ScanState& state = *task.state;
    if (self)
    {
      const std::scoped_lock lock(state.busy_mutex);
      state.busy_threads.push_back(self);
    }
    {
      std::pmr::monotonic_buffer_resource arena(arena_initial.data(), arena_initial.size());
      std::pmr::unsynchronized_pool_resource memory(&arena);
      ProcessTask(task, buffer.get(), &memory, stop);
    } // タスクで使った一時メモリをまとめて解放する
    if (self)
    {
      const std::scoped_lock lock(state.busy_mutex);
      std::erase(state.busy_threads, self);
    }
    FinishTask(task.state);
  }
  if (self)
  {
    CloseHandle(self);
  }
}

void ScanPool::Impl::ProcessTask(Task& task, std::byte* buffer, std::pmr::memory_resource* memory, const std::stop_token& pool_stop)
{
  ScanState& state = *task.state;
  const bool is_root = task.directory == nullptr;
  if (ShouldStop(state, pool_stop))
  {
    if (task.directory)
    {
      CloseHandle(task.directory);
    }
    state.cancelled.store(true, std::memory_order_release);
    return;
  }

  HANDLE first = task.directory;
  if (is_root)
  {
    state.max_workers.store(state.requested_workers ? state.requested_workers : DetectWorkers(state.root, thread_count), std::memory_order_relaxed);
    first = OpenRootDirectory(state.root);
    if (!first)
    {
      // 停止後に取り消された (応答しないネットワークドライブ等) なら中断、そうでなければ読めなかった項目として扱う
      if (ShouldStop(state, pool_stop))
      {
        state.cancelled.store(true, std::memory_order_release);
      }
      else
      {
        state.partial.store(true, std::memory_order_relaxed);
      }
      PublishChildFolders(state, {}, false);
      return;
    }
  }

  std::pmr::vector<Frame> stack(memory);
  // 渡されたタスクが直下の子の配下なら、このタスクの最初のディレクトリが、その子の配下を処理する単位の起点
  stack.emplace_back(first, memory, task.child, task.child >= 0);
  // ルートの直下で辿る子ディレクトリ (spans) の FileID。子の集計・キャッシュにある子の再利用に使う (ルートのタスクだけが使う)
  std::vector<std::array<uint8_t, 16>> root_child_ids;
  if (is_root)
  {
    const bool want_ids = state.collect_children || state.known_children;
    bool child_ids_missing = false;
    ListDirectory(state, stack.back(), buffer, ListContext{ true, false, -1, want_ids ? &root_child_ids : nullptr, &child_ids_missing }, pool_stop);
    // FileID が無い FS (FAT 等) では子をキーで識別できないので、子の集計も再利用もしない
    if (child_ids_missing || root_child_ids.size() != stack.back().spans.size())
    {
      root_child_ids.clear();
    }
    // 辿る子ディレクトリごとに集計を用意する
    if (state.collect_children && !root_child_ids.empty())
    {
      state.child_count = root_child_ids.size();
      state.children = std::make_unique<ScanState::Child[]>(state.child_count);
      for (size_t i = 0; i < state.child_count; ++i)
      {
        state.children[i].file_id = root_child_ids[i];
      }
    }
  }
  else
  {
    ListDirectory(state, stack.back(), buffer, ListContext{ false, task.child_root, task.child }, pool_stop);
  }
  while (!stack.empty())
  {
    if (ShouldStop(state, pool_stop))
    {
      // 閉じていない単位の子は読み終えていないので、結果を集めない
      state.cancelled.store(true, std::memory_order_release);
      break;
    }

    Frame& top = stack.back();
    if (top.next == top.spans.size())
    {
      CloseHandle(top.handle);
      if (top.unit_root)
      {
        FinishChildUnit(state, top.child);
      }
      stack.pop_back();
      continue;
    }
    // ルートの直下の子で、キャッシュにある (中身が変わっていないことが保証できる) ものは、配下を読まずにその値を足す。
    // 子自身はルートの列挙でフォルダー数に数えてある
    if (is_root && stack.size() == 1 && state.known_children && !root_child_ids.empty())
    {
      const auto& known = *state.known_children;
      const auto found = std::ranges::lower_bound(known, root_child_ids[top.next], {}, &KnownFolder::file_id);
      if (found != known.end() && found->file_id == root_child_ids[top.next])
      {
        state.total_bytes.fetch_add(found->total_bytes, std::memory_order_relaxed);
        state.allocated_bytes.fetch_add(found->allocated_bytes, std::memory_order_relaxed);
        state.file_count.fetch_add(found->file_count, std::memory_order_relaxed);
        state.folder_count.fetch_add(found->folder_count, std::memory_order_relaxed);
        if (found->is_partial)
        {
          state.partial.store(true, std::memory_order_relaxed);
        }
        state.reused_children.fetch_add(1, std::memory_order_relaxed);
        ++top.next;
        continue;
      }
    }
    // ルートの列挙で用意した子の集計があれば、ルートの子ディレクトリは spans の順番がそのまま子の番号になる
    const bool opening_child_root = is_root && stack.size() == 1 && state.children != nullptr;
    const int32_t child_index = opening_child_root ? static_cast<int32_t>(top.next) : top.child;
    const auto [offset, length] = top.spans[top.next++];
    HANDLE child = OpenChildDirectory(top.handle, std::wstring_view(top.names.data() + offset, length));
    if (!child)
    {
      // 直下の子そのものを開けなければ、その子の結果は作れない (親の結果だけ概算にする)
      MarkPartial(state, opening_child_root ? -1 : top.child);
      continue;
    }
    // 渡すかどうかは 1 回だけ判定する (判定の間に変わると、単位の数え方と食い違う)
    const bool donate = ShouldDonate(state);
    if (opening_child_root)
    {
      // 直下の子を辿り始める (このタスクが辿るか、他のスレッドへ渡すかのどちらか 1 つの単位)
      state.children[static_cast<size_t>(child_index)].pending.store(1, std::memory_order_relaxed);
    }
    else if (child_index >= 0 && donate)
    {
      // 子の配下の一部を他のスレッドへ渡す。渡したタスクも 1 つの単位として数える
      // (このフレームの単位がまだ閉じていないので、ここで 0 になることはない)
      state.children[static_cast<size_t>(child_index)].pending.fetch_add(1, std::memory_order_relaxed);
    }
    if (donate)
    {
      Submit(Task{ task.state, child, child_index, opening_child_root });
      continue;
    }
    stack.emplace_back(child, memory, child_index, opening_child_root); // top は無効になる
    ListDirectory(state, stack.back(), buffer, ListContext{ false, opening_child_root, child_index }, pool_stop);
  }

  for (const Frame& frame : stack)
  {
    CloseHandle(frame.handle);
  }
}

void ScanPool::Impl::ListDirectory(ScanState& state, Frame& frame, std::byte* buffer, const ListContext& context, const std::stop_token& pool_stop)
{
  uint64_t total_bytes = 0;
  uint64_t allocated_bytes = 0;
  uint32_t file_count = 0;
  uint32_t folder_count = 0;
  std::vector<std::wstring> child_names;
  bool has_more_children = false;
  // 走査のルートと直下の子そのものでは、直下の子フォルダー名を記録する
  const bool record_names = context.is_root || context.is_child_root;

  const auto on_entry = [&](const DirEntry& entry)
  {
    if (IsDotEntry(entry.name))
    {
      return;
    }
    if (entry.attributes & FILE_ATTRIBUTE_DIRECTORY)
    {
      ++folder_count;
      if (record_names)
      {
        if (child_names.size() < kMaxChildFolderNames)
        {
          child_names.emplace_back(entry.name);
        }
        else
        {
          has_more_children = true;
        }
      }
      // ジャンクション・シンボリックリンクは辿らない (二重計上と循環を防ぐ)
      if (!(entry.attributes & FILE_ATTRIBUTE_REPARSE_POINT))
      {
        frame.spans.emplace_back(static_cast<uint32_t>(frame.names.size()), static_cast<uint32_t>(entry.name.size()));
        frame.names.insert(frame.names.end(), entry.name.begin(), entry.name.end());
        if (context.child_ids)
        {
          if (entry.file_id)
          {
            std::array<uint8_t, 16> id{};
            static_assert(sizeof(entry.file_id->Identifier) == sizeof(id));
            std::memcpy(id.data(), entry.file_id->Identifier, id.size());
            context.child_ids->push_back(id);
          }
          else
          {
            *context.child_ids_missing = true;
          }
        }
      }
    }
    else
    {
      ++file_count;
      total_bytes += entry.size;
      allocated_bytes += entry.allocated;
    }
  };

  bool full_info = false;
  while (true)
  {
    const ReadStatus status = ReadDirectory(state, frame.handle, buffer, full_info);
    if (status == ReadStatus::kEnd)
    {
      break;
    }
    if (status == ReadStatus::kError)
    {
      MarkPartial(state, context.child);
      break;
    }
    if (full_info)
    {
      ForEachEntry<FILE_FULL_DIR_INFO>(buffer, on_entry);
    }
    else
    {
      ForEachEntry<FILE_ID_EXTD_DIR_INFO>(buffer, on_entry);
    }
    if (ShouldStop(state, pool_stop))
    {
      break;
    }
  }

  // ディレクトリごとにまとめて反映する (エントリごとのアトミック操作を避ける)
  state.total_bytes.fetch_add(total_bytes, std::memory_order_relaxed);
  state.allocated_bytes.fetch_add(allocated_bytes, std::memory_order_relaxed);
  state.file_count.fetch_add(file_count, std::memory_order_relaxed);
  state.folder_count.fetch_add(folder_count, std::memory_order_relaxed);
  if (context.child >= 0)
  {
    ScanState::Child& child = state.children[static_cast<size_t>(context.child)];
    child.total_bytes.fetch_add(total_bytes, std::memory_order_relaxed);
    child.allocated_bytes.fetch_add(allocated_bytes, std::memory_order_relaxed);
    child.file_count.fetch_add(file_count, std::memory_order_relaxed);
    child.folder_count.fetch_add(folder_count, std::memory_order_relaxed);
    if (context.is_child_root)
    {
      // 子そのものを列挙するのは 1 回だけ (書くのはこのスレッドだけ)
      child.child_folder_names = std::move(child_names);
      child.has_more_child_folders = has_more_children;
    }
  }
  if (context.is_root)
  {
    PublishChildFolders(state, std::move(child_names), has_more_children);
  }
  MaybeNotifyProgress(state);
}

detail::ScanState::~ScanState()
{
  if (stop_timer)
  {
    // 実行中のコールバックを待ってから閉じる (コールバックはこの状態を生ポインターで参照する)
    SetThreadpoolTimer(stop_timer, nullptr, 0, 0);
    WaitForThreadpoolTimerCallbacks(stop_timer, TRUE);
    CloseThreadpoolTimer(stop_timer);
  }
}

ScanPool::ScanPool(uint32_t thread_count)
  : impl_(std::make_unique<Impl>(thread_count != 0 ? thread_count : std::clamp(std::thread::hardware_concurrency(), 1u, kMaxPoolThreads)))
{
}

ScanPool::~ScanPool() = default;

uint32_t ScanPool::thread_count() const noexcept
{
  return impl_->thread_count;
}

ScanJob::ScanJob(ScanPool& pool, std::wstring root, uint32_t job_id, HWND notify_hwnd, UINT notify_message, const ScanOptions& options)
  : state_(std::make_shared<ScanState>())
  , id_(job_id)
{
  state_->root = std::move(root);
  state_->notify_hwnd = notify_hwnd;
  state_->notify_message = notify_message;
  state_->id = job_id;
  state_->use_native_api = options.use_native_api;
  state_->requested_workers = options.max_workers;
  state_->collect_children = options.collect_children;
  state_->child_min_entries = options.child_min_entries;
  state_->known_children = options.known_children;
  if (options.timeout.count() > 0)
  {
    state_->deadline = std::chrono::steady_clock::now() + options.timeout;
  }
  state_->last_notify_tick.store(GetTickCount64(), std::memory_order_relaxed);
  // 作れなければ、停止要求・制限時間は I/O の合間でだけ確認する
  state_->stop_timer = CreateThreadpoolTimer(OnStopTimer, state_.get(), nullptr);
  if (state_->stop_timer && options.timeout.count() > 0)
  {
    ArmStopTimer(state_->stop_timer, options.timeout);
  }
  pool.impl_->Submit(Task{ state_, nullptr });
}

ScanJob::~ScanJob()
{
  RequestStop();
}

void ScanJob::RequestStop() noexcept
{
  state_->stop.request_stop();
  // 走査スレッドが I/O で止まっていても終わるよう、すぐに取り消しを始める
  if (state_->stop_timer && !IsFinished())
  {
    ArmStopTimer(state_->stop_timer, std::chrono::milliseconds(0));
  }
}

bool ScanJob::IsFinished() const noexcept
{
  return state_->finished.load(std::memory_order_acquire);
}

bool ScanJob::IsCancelled() const noexcept
{
  return state_->cancelled.load(std::memory_order_acquire) && !state_->timed_out.load(std::memory_order_acquire);
}

void ScanJob::Wait() const noexcept
{
  state_->finished.wait(false, std::memory_order_acquire);
}

ScanResult ScanJob::Snapshot() const
{
  ScanResult result;
  // 完了を先に読む (完了後の集計値は増えないので、完了と読めたら以下は確定値)
  const bool finished = state_->finished.load(std::memory_order_acquire);
  result.total_bytes = state_->total_bytes.load(std::memory_order_relaxed);
  result.allocated_bytes = state_->allocated_bytes.load(std::memory_order_relaxed);
  result.file_count = state_->file_count.load(std::memory_order_relaxed);
  result.folder_count = state_->folder_count.load(std::memory_order_relaxed);
  result.is_partial = state_->partial.load(std::memory_order_relaxed);
  result.timed_out = state_->timed_out.load(std::memory_order_acquire);
  result.is_complete = finished && !state_->cancelled.load(std::memory_order_acquire) && !result.timed_out;
  if (state_->child_folders_ready.load(std::memory_order_acquire))
  {
    result.child_folder_names = state_->child_folder_names;
    result.has_more_child_folders = state_->has_more_child_folders;
  }
  return result;
}

std::vector<ChildScanResult> ScanJob::TakeCompletedChildren()
{
  const std::scoped_lock lock(state_->completed_mutex);
  return std::exchange(state_->completed_children, {});
}

uint32_t ScanJob::ReusedChildren() const noexcept
{
  return state_->reused_children.load(std::memory_order_relaxed);
}

} // namespace hoversize::core
