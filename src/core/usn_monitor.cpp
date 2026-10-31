#include "core/usn_monitor.hpp"

#include <winioctl.h>
#include <wrl/wrappers/corewrappers.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <map>
#include <mutex>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

using Microsoft::WRL::Wrappers::Event;
using Microsoft::WRL::Wrappers::FileHandle;

namespace hoversize::core
{

namespace
{

constexpr DWORD kJournalBufferSize = 64 * 1024;
// 短時間に大量の変更があってもまとめて処理する間隔 (この間の変更は次の読み取りでまとめて受け取る)
constexpr DWORD kCoalesceMs = 1000;
// 祖先を辿る深さの上限 (異常な循環に備える)
constexpr int kMaxDepth = 512;
// FileID → 親の FileID の対応表の上限 (超えたら作り直す)
constexpr size_t kMaxParentCache = size_t{ 16 } * 1024;
// 読み取りの失敗がこの回数続いたら追跡をあきらめ、TTL だけの運用にする
constexpr int kMaxConsecutiveErrors = 3;

// フォルダーのサイズ・件数に影響する変更
constexpr DWORD kReasonMask = USN_REASON_FILE_CREATE | USN_REASON_FILE_DELETE | USN_REASON_DATA_EXTEND | USN_REASON_DATA_TRUNCATION | USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME | USN_REASON_COMPRESSION_CHANGE | USN_REASON_STREAM_CHANGE | USN_REASON_REPARSE_POINT_CHANGE;
// 親フォルダーが変わる (または無くなる) 変更
constexpr DWORD kParentChangingReasons = USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME | USN_REASON_FILE_DELETE;

using FileId = std::array<uint8_t, 16>;

struct FileIdHash
{
  size_t operator()(const FileId& id) const noexcept
  {
    uint64_t lo = 0;
    uint64_t hi = 0;
    std::memcpy(&lo, id.data(), sizeof(lo));
    std::memcpy(&hi, id.data() + sizeof(lo), sizeof(hi));
    return static_cast<size_t>(lo ^ (hi * 0x9E3779B97F4A7C15ULL));
  }
};

using FileIdSet = std::unordered_set<FileId, FileIdHash>;

// NTFS の 64bit FileReferenceNumber は、128bit FileID (FILE_ID_INFO) の下位 64bit と同じ
FileId FromFileReference(DWORDLONG reference) noexcept
{
  FileId id{};
  std::memcpy(id.data(), &reference, sizeof(reference));
  return id;
}

FileId FromFileId128(const FILE_ID_128& file_id) noexcept
{
  FileId id{};
  std::memcpy(id.data(), file_id.Identifier, id.size());
  return id;
}

struct RecordFields
{
  FileId id;
  FileId parent;
  DWORD reason;
  DWORD attributes;
};

// USN_RECORD_V2 / V3 の共通部分を取り出す (それ以外の版は nullopt)
std::optional<RecordFields> ReadRecord(const std::byte* record)
{
  const auto* header = reinterpret_cast<const USN_RECORD_COMMON_HEADER*>(record);
  if (header->MajorVersion == 2)
  {
    const auto* v2 = reinterpret_cast<const USN_RECORD_V2*>(record);
    return RecordFields{ FromFileReference(v2->FileReferenceNumber), FromFileReference(v2->ParentFileReferenceNumber), v2->Reason, v2->FileAttributes };
  }
  if (header->MajorVersion == 3)
  {
    const auto* v3 = reinterpret_cast<const USN_RECORD_V3*>(record);
    return RecordFields{ FromFileId128(v3->FileReferenceNumber), FromFileId128(v3->ParentFileReferenceNumber), v3->Reason, v3->FileAttributes };
  }
  return std::nullopt;
}

// 監視スレッドから UI スレッドへ渡す無効化キー
class InvalidationQueue
{
public:
  InvalidationQueue(HWND notify_hwnd, UINT notify_message)
    : notify_hwnd_(notify_hwnd)
    , notify_message_(notify_message)
  {
  }

  void PushKeys(uint64_t volume_serial, const FileIdSet& ids)
  {
    {
      std::scoped_lock lock(mutex_);
      for (const FileId& id : ids)
      {
        pending_.keys.push_back(CacheKey{ volume_serial, id });
      }
    }
    Notify();
  }

  void PushVolume(uint64_t volume_serial)
  {
    {
      std::scoped_lock lock(mutex_);
      pending_.volumes.push_back(volume_serial);
    }
    Notify();
  }

  Invalidations Take()
  {
    std::scoped_lock lock(mutex_);
    return std::exchange(pending_, Invalidations{});
  }

private:
  void Notify() const
  {
    if (notify_hwnd_)
    {
      PostMessageW(notify_hwnd_, notify_message_, 0, 0);
    }
  }

  HWND notify_hwnd_;
  UINT notify_message_;
  std::mutex mutex_;
  Invalidations pending_;
};

// 1 つのボリュームの変更を追跡するスレッド
class VolumeWatcher
{
public:
  VolumeWatcher(InvalidationQueue& queue, std::wstring path, uint64_t volume_serial)
    : queue_(queue)
    , path_(std::move(path))
    , volume_serial_(volume_serial)
    , stop_event_(CreateEventW(nullptr, TRUE, FALSE, nullptr))
    , thread_([this](const std::stop_token& stop)
    {
      Run(stop);
    })
  {
  }

  ~VolumeWatcher()
  {
    thread_.request_stop();
    SetEvent(stop_event_.Get());
    // 変更待ちの読み取りは同期 I/O でブロックしているので取り消す。
    // 取り消した直後に次の読み取りへ入る競合に備え、スレッドが終わるまで繰り返す (join は thread_ の破棄で行う)
    while (WaitForSingleObject(thread_.native_handle(), 10) == WAIT_TIMEOUT)
    {
      CancelSynchronousIo(thread_.native_handle());
    }
  }

  VolumeWatcher(const VolumeWatcher&) = delete;
  VolumeWatcher& operator=(const VolumeWatcher&) = delete;

  [[nodiscard]] VolumeWatchState state() const noexcept
  {
    return state_.load(std::memory_order_acquire);
  }

  [[nodiscard]] uint64_t since() const noexcept
  {
    return since_.load(std::memory_order_acquire);
  }

private:
  void Run(const std::stop_token& stop);
  bool OpenVolume();
  bool QueryJournal(USN_JOURNAL_DATA_V2& journal) const;
  void ProcessRecords(const std::byte* records, DWORD size);
  void AddAncestors(const FileId& start, FileIdSet& out);
  std::optional<FileId> ParentOf(const FileId& id);

  InvalidationQueue& queue_;
  std::wstring path_;
  uint64_t volume_serial_;
  std::atomic<VolumeWatchState> state_{ VolumeWatchState::kStarting };
  std::atomic<uint64_t> since_{ 0 };
  Event stop_event_; // 変更をまとめる待ち時間を、停止要求で打ち切る

  // 以下は監視スレッドだけが使う
  FileHandle root_; // ジャーナルの読み取りと OpenFileById の基準に使う
  std::unordered_map<FileId, FileId, FileIdHash> parents_;

  // 最後に宣言する: 他のメンバーの初期化後に起動し、破棄時は最初に join する
  std::jthread thread_;
};

bool VolumeWatcher::OpenVolume()
{
  // UNC パスはネットワークドライブ (USN ジャーナルを読めない)
  if (path_.starts_with(L"\\\\"))
  {
    return false;
  }
  std::array<wchar_t, MAX_PATH> volume_path{};
  if (!GetVolumePathNameW(path_.c_str(), volume_path.data(), static_cast<DWORD>(volume_path.size())) || GetDriveTypeW(volume_path.data()) == DRIVE_REMOTE)
  {
    return false;
  }

  // ボリュームそのものを開くには管理者権限が要るので、ルートディレクトリを開く (属性の読み取り権限だけでよい)。
  // 非特権の読み取りは、変更を待つ読み取りをオーバーラップ I/O で行うと ERROR_INVALID_USER_BUFFER で失敗する (実測) ので、同期 I/O のハンドルにする
  root_.Attach(CreateFileW(volume_path.data(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  FILE_ID_INFO info{};
  return root_.IsValid() && GetFileInformationByHandleEx(root_.Get(), FileIdInfo, &info, sizeof(info)) && info.VolumeSerialNumber == volume_serial_;
}

bool VolumeWatcher::QueryJournal(USN_JOURNAL_DATA_V2& journal) const
{
  DWORD bytes = 0;
  // FAT / exFAT は ERROR_INVALID_FUNCTION、ジャーナルが無効な NTFS は ERROR_JOURNAL_NOT_ACTIVE で失敗する
  return DeviceIoControl(root_.Get(), FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &journal, sizeof(journal), &bytes, nullptr) != FALSE;
}

void VolumeWatcher::Run(const std::stop_token& stop)
{
  // ジャーナルの現在位置より後の変更を追跡するので、時刻は位置を得る前に記録する
  const uint64_t since = GetTickCount64();
  USN_JOURNAL_DATA_V2 journal{};
  if (!stop_event_.IsValid() || !OpenVolume() || !QueryJournal(journal))
  {
    state_.store(VolumeWatchState::kUnsupported, std::memory_order_release);
    return;
  }

  READ_USN_JOURNAL_DATA_V1 read{};
  read.StartUsn = journal.NextUsn;
  read.ReasonMask = kReasonMask;
  read.ReturnOnlyOnClose = FALSE; // 名前変更の旧名側のレコード (旧親フォルダー) も受け取るため
  read.Timeout = 0;
  read.UsnJournalID = journal.UsnJournalID;
  read.MinMajorVersion = 2;
  read.MaxMajorVersion = 3;

  const auto buffer = std::make_unique<std::byte[]>(kJournalBufferSize);
  bool started = false;
  int consecutive_errors = 0;
  while (!stop.stop_requested())
  {
    // 初回は待たずに読んで、読み取りの権限があるかを確かめる。以降は変更が来るまでブロックする
    read.BytesToWaitFor = started ? 1 : 0;
    DWORD bytes = 0;
    if (!DeviceIoControl(root_.Get(), FSCTL_READ_UNPRIVILEGED_USN_JOURNAL, &read, sizeof(read), buffer.get(), kJournalBufferSize, &bytes, nullptr))
    {
      if (stop.stop_requested())
      {
        break; // CancelSynchronousIo で取り消された
      }
      if (!started)
      {
        // Windows 10 1709 より前 (非特権の読み取りが無い) など
        state_.store(VolumeWatchState::kUnsupported, std::memory_order_release);
        return;
      }
      // ジャーナルの一周・作り直しなどで記録が欠けた。どこが変わったか分からないので、ボリューム上のキャッシュをすべて無効にし、最新の位置から続ける
      queue_.PushVolume(volume_serial_);
      parents_.clear();
      if (++consecutive_errors >= kMaxConsecutiveErrors || !QueryJournal(journal))
      {
        state_.store(VolumeWatchState::kUnsupported, std::memory_order_release);
        return;
      }
      read.UsnJournalID = journal.UsnJournalID;
      read.StartUsn = journal.NextUsn;
      continue;
    }

    consecutive_errors = 0;
    if (bytes >= sizeof(USN))
    {
      std::memcpy(&read.StartUsn, buffer.get(), sizeof(USN));
      ProcessRecords(buffer.get() + sizeof(USN), bytes - static_cast<DWORD>(sizeof(USN)));
    }
    if (!started)
    {
      started = true;
      since_.store(since, std::memory_order_release);
      state_.store(VolumeWatchState::kWatching, std::memory_order_release);
      continue;
    }
    if (WaitForSingleObject(stop_event_.Get(), kCoalesceMs) == WAIT_OBJECT_0)
    {
      break;
    }
  }
}

void VolumeWatcher::ProcessRecords(const std::byte* records, DWORD size)
{
  // 変更のあった項目の親フォルダーと、その祖先フォルダーを無効にする
  FileIdSet starts;
  FileIdSet invalidated;
  for (DWORD offset = 0; offset + sizeof(USN_RECORD_COMMON_HEADER) <= size;)
  {
    const std::byte* record = records + offset;
    const DWORD length = reinterpret_cast<const USN_RECORD_COMMON_HEADER*>(record)->RecordLength;
    if (length == 0 || offset + length > size)
    {
      break;
    }
    offset += length;

    const auto fields = ReadRecord(record);
    if (!fields || !(fields->reason & kReasonMask))
    {
      continue;
    }
    starts.insert(fields->parent);
    if (fields->attributes & FILE_ATTRIBUTE_DIRECTORY)
    {
      // フォルダー自身の削除・名前変更 (移動) は、そのフォルダーのキャッシュも無効にする。親が変わるので対応表からも消す
      invalidated.insert(fields->id);
      if (fields->reason & kParentChangingReasons)
      {
        parents_.erase(fields->id);
      }
    }
  }

  for (const FileId& start : starts)
  {
    AddAncestors(start, invalidated);
  }
  if (!invalidated.empty())
  {
    queue_.PushKeys(volume_serial_, invalidated);
  }
}

void VolumeWatcher::AddAncestors(const FileId& start, FileIdSet& out)
{
  FileId current = start;
  for (int depth = 0; depth < kMaxDepth; ++depth)
  {
    if (!out.insert(current).second && depth > 0)
    {
      return; // ここから上は追加済み
    }
    const auto parent = ParentOf(current);
    // ルート (親が自分自身)、または開けない (削除済み・アクセス拒否) ならそこで止める
    if (!parent || *parent == current)
    {
      return;
    }
    current = *parent;
  }
}

std::optional<FileId> VolumeWatcher::ParentOf(const FileId& id)
{
  if (const auto found = parents_.find(id); found != parents_.end())
  {
    return found->second;
  }

  FILE_ID_DESCRIPTOR descriptor{};
  descriptor.dwSize = sizeof(descriptor);
  descriptor.Type = ExtendedFileIdType;
  std::memcpy(descriptor.ExtendedFileId.Identifier, id.data(), id.size());
  FileHandle file(OpenFileById(root_.Get(), &descriptor, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, FILE_FLAG_BACKUP_SEMANTICS));
  if (!file.IsValid())
  {
    return std::nullopt;
  }

  // 項目自身の USN レコードに親の FileID が入っている (名前の分を含めても 1KB に収まる)
  READ_FILE_USN_DATA input{ 2, 3 };
  alignas(8) std::array<std::byte, 1024> output{};
  DWORD bytes = 0;
  if (!DeviceIoControl(file.Get(), FSCTL_READ_FILE_USN_DATA, &input, sizeof(input), output.data(), static_cast<DWORD>(output.size()), &bytes, nullptr))
  {
    return std::nullopt;
  }
  const auto fields = ReadRecord(output.data());
  if (!fields)
  {
    return std::nullopt;
  }

  if (parents_.size() >= kMaxParentCache)
  {
    parents_.clear();
  }
  parents_.emplace(id, fields->parent);
  return fields->parent;
}

} // namespace

struct UsnMonitor::Impl
{
  Impl(HWND notify_hwnd, UINT notify_message)
    : queue(notify_hwnd, notify_message)
  {
  }

  InvalidationQueue queue;
  std::map<uint64_t, std::unique_ptr<VolumeWatcher>> watchers;
};

UsnMonitor::UsnMonitor(HWND notify_hwnd, UINT notify_message)
  : impl_(std::make_unique<Impl>(notify_hwnd, notify_message))
{
}

UsnMonitor::~UsnMonitor() = default;

void UsnMonitor::Watch(const std::wstring& path, uint64_t volume_serial)
{
  if (!impl_->watchers.contains(volume_serial))
  {
    impl_->watchers.emplace(volume_serial, std::make_unique<VolumeWatcher>(impl_->queue, path, volume_serial));
  }
}

void UsnMonitor::Unwatch(uint64_t volume_serial)
{
  // 破棄で停止を要求し、スレッドの終了を待つ (ブロックしている読み取りは取り消すのですぐに終わる)
  impl_->watchers.erase(volume_serial);
}

VolumeWatchState UsnMonitor::State(uint64_t volume_serial) const
{
  const auto found = impl_->watchers.find(volume_serial);
  return found == impl_->watchers.end() ? VolumeWatchState::kNone : found->second->state();
}

std::optional<uint64_t> UsnMonitor::WatchingSince(uint64_t volume_serial) const
{
  const auto found = impl_->watchers.find(volume_serial);
  if (found == impl_->watchers.end() || found->second->state() != VolumeWatchState::kWatching)
  {
    return std::nullopt;
  }
  return found->second->since();
}

std::vector<uint64_t> UsnMonitor::WatchedVolumes() const
{
  std::vector<uint64_t> volumes;
  volumes.reserve(impl_->watchers.size());
  for (const auto& [serial, watcher] : impl_->watchers)
  {
    volumes.push_back(serial);
  }
  return volumes;
}

Invalidations UsnMonitor::TakeInvalidations()
{
  return impl_->queue.Take();
}

} // namespace hoversize::core
