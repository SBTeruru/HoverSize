#include "core/scanner.hpp"

#include "core/cache_manager.hpp"

#include "file_tree.hpp"
#include "nt_api.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <filesystem>
#include <format>
#include <optional>
#include <thread>

using namespace hoversize::core;
using hoversize::testing::CreateJunction;
using hoversize::testing::CreateSizedFile;
using hoversize::testing::LockedFolder;
using hoversize::testing::TempDir;

namespace
{

// プールはテストごとに作って破棄する (静的に持つと、テストの終了後も残るメモリがリーク検出に掛かるため)
constexpr uint32_t kTestPoolThreads = 4;

ScanResult ScanAndWait(const std::filesystem::path& root, const ScanOptions& options = {})
{
  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, root.wstring(), 1, nullptr, 0, options);
  job.Wait();
  REQUIRE(job.IsFinished());
  CHECK_FALSE(job.IsCancelled());
  return job.Snapshot();
}

// 列挙 API (Native / Win32) と並列数の組み合わせ
ScanOptions GenerateEngine()
{
  return GENERATE(ScanOptions{ true, 0 }, ScanOptions{ true, 1 }, ScanOptions{ false, 0 }, ScanOptions{ false, 1 });
}

} // namespace

TEST_CASE("ScanJob totals files, folders and sizes recursively", "[scanner]")
{
  const ScanOptions options = GenerateEngine();
  CAPTURE(options.use_native_api, options.max_workers);
  TempDir temp;
  const auto& root = temp.path();
  CreateSizedFile(root / L"a.bin", 5000);
  CreateSizedFile(root / L"b.bin", 10000);
  std::filesystem::create_directories(root / L"sub1" / L"deep");
  std::filesystem::create_directory(root / L"sub2");
  CreateSizedFile(root / L"sub1" / L"c.bin", 4096);
  CreateSizedFile(root / L"sub1" / L"deep" / L"d.bin", 12345);

  const ScanResult result = ScanAndWait(root, options);
  CHECK(result.file_count == 4);
  CHECK(result.folder_count == 3);
  CHECK(result.total_bytes == 5000 + 10000 + 4096 + 12345);
  // どのファイルも MFT に収まらない大きさなので、割り当てサイズは論理サイズ以上になる
  CHECK(result.allocated_bytes >= result.total_bytes);
  CHECK_FALSE(result.is_partial);
  CHECK(result.is_complete);
}

TEST_CASE("ScanJob handles an empty folder", "[scanner]")
{
  TempDir temp;
  const ScanResult result = ScanAndWait(temp.path());
  CHECK(result.file_count == 0);
  CHECK(result.folder_count == 0);
  CHECK(result.total_bytes == 0);
  CHECK(result.child_folder_names.empty());
  CHECK_FALSE(result.has_more_child_folders);
}

TEST_CASE("ScanJob keeps up to three direct child folder names", "[scanner]")
{
  TempDir temp;
  const auto& root = temp.path();
  const std::vector<std::wstring> names{ L"alpha", L"bravo", L"charlie", L"delta", L"echo" };

  SECTION("more than three children")
  {
    for (const auto& name : names)
    {
      std::filesystem::create_directory(root / name);
    }
    // 孫フォルダーは子フォルダー名に含めない
    std::filesystem::create_directory(root / L"alpha" / L"grandchild");

    const ScanResult result = ScanAndWait(root);
    REQUIRE(result.child_folder_names.size() == kMaxChildFolderNames);
    CHECK(result.has_more_child_folders);
    for (const auto& name : result.child_folder_names)
    {
      CHECK(std::ranges::find(names, name) != names.end());
    }
    CHECK(result.folder_count == 6);
  }

  SECTION("exactly three children")
  {
    for (size_t i = 0; i < 3; ++i)
    {
      std::filesystem::create_directory(root / names[i]);
    }
    const ScanResult result = ScanAndWait(root);
    CHECK(result.child_folder_names.size() == 3);
    CHECK_FALSE(result.has_more_child_folders);
  }
}

TEST_CASE("ScanJob counts junctions but does not follow them", "[scanner]")
{
  TempDir temp;
  const auto root = temp.path() / L"root";
  const auto outside = temp.path() / L"outside";
  std::filesystem::create_directories(root);
  std::filesystem::create_directories(outside);
  CreateSizedFile(outside / L"big.bin", 1'000'000);
  CreateSizedFile(root / L"small.bin", 100);
  CreateJunction(root / L"link", outside);

  const ScanResult result = ScanAndWait(root);
  CHECK(result.file_count == 1);
  CHECK(result.total_bytes == 100);
  CHECK(result.folder_count == 1);
}

TEST_CASE("ScanJob reports a missing folder as partial", "[scanner]")
{
  TempDir temp;
  const ScanResult result = ScanAndWait(temp.path() / L"missing");
  CHECK(result.is_partial);
  CHECK(result.file_count == 0);
}

TEST_CASE("ScanJob reports a folder whose ACL denies access as partial", "[scanner]")
{
  TempDir temp;
  const auto locked_path = temp.path() / L"locked";
  std::filesystem::create_directory(locked_path);
  CreateSizedFile(temp.path() / L"open.bin", 10);
  CreateSizedFile(locked_path / L"secret.bin", 20);
  const LockedFolder locked(locked_path);
  REQUIRE(locked.locked());

  // 特権を使わないので、読めないフォルダーの中身は数えず「概算」にする (走査自体は最後まで終わる)
  const ScanResult result = ScanAndWait(temp.path());
  CHECK(result.is_complete);
  CHECK(result.is_partial);
  CHECK(result.folder_count == 1);
  CHECK(result.file_count == 1);
  CHECK(result.total_bytes == 10);
}

TEST_CASE("LockedFolder restores the folder so that it can be deleted", "[scanner]")
{
  TempDir temp;
  const auto locked_path = temp.path() / L"locked";
  std::filesystem::create_directory(locked_path);
  CreateSizedFile(locked_path / L"secret.bin", 20);
  {
    const LockedFolder locked(locked_path);
    REQUIRE(locked.locked());
  }
  std::error_code error;
  std::filesystem::remove_all(locked_path, error);
  CHECK_FALSE(error);
  CHECK_FALSE(std::filesystem::exists(locked_path));
}

TEST_CASE("ScanJob stops when requested", "[scanner]")
{
  TempDir temp;
  for (int i = 0; i < 200; ++i)
  {
    const auto dir = temp.path() / std::format(L"dir{:03}", i);
    std::filesystem::create_directory(dir);
    CreateSizedFile(dir / L"f.bin", 10);
  }

  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0);
  job.RequestStop();
  job.Wait();
  CHECK(job.IsFinished());
  // 停止が間に合わず完了することもあるので、中断時の集計値は完了時以下であることだけ確かめる
  CHECK(job.Snapshot().file_count <= 200);
}

TEST_CASE("All scan engines agree on a wide and deep tree", "[scanner]")
{
  TempDir temp;
  const auto& root = temp.path();
  // 並列走査で子ディレクトリが他のスレッドへ渡される程度の幅と深さを持たせる
  uint64_t expected_bytes = 0;
  uint32_t expected_files = 0;
  uint32_t expected_folders = 0;
  for (int group = 0; group < 8; ++group)
  {
    for (int dir = 0; dir < 12; ++dir)
    {
      const auto path = root / std::format(L"g{}", group) / std::format(L"d{}", dir) / L"leaf";
      std::filesystem::create_directories(path);
      for (int file = 0; file < 5; ++file)
      {
        const auto size = (static_cast<uint64_t>(group) * 1000) + (static_cast<uint64_t>(dir) * 10) + static_cast<uint64_t>(file);
        CreateSizedFile(path / std::format(L"f{}.bin", file), size);
        expected_bytes += size;
        ++expected_files;
      }
    }
  }
  expected_folders = 8 + 8 * 12 * 2;

  const ScanOptions options = GenerateEngine();
  CAPTURE(options.use_native_api, options.max_workers);
  const ScanResult result = ScanAndWait(root, options);
  CHECK(result.file_count == expected_files);
  CHECK(result.folder_count == expected_folders);
  CHECK(result.total_bytes == expected_bytes);
  CHECK_FALSE(result.is_partial);
}

TEST_CASE("ScanPool can be destroyed while a scan is running", "[scanner]")
{
  TempDir temp;
  for (int i = 0; i < 100; ++i)
  {
    std::filesystem::create_directories(temp.path() / std::format(L"a{}", i) / L"b" / L"c");
  }

  std::optional<ScanJob> job;
  {
    ScanPool pool(2);
    job.emplace(pool, temp.path().wstring(), 1, nullptr, 0);
  } // 走査中でもプールの破棄は終了し、ジョブは終了扱いになる
  CHECK(job->IsFinished());
}

TEST_CASE("ScanJob returns a partial result when the timeout expires", "[scanner][timeout]")
{
  // 1 スレッドで 1 万ファイルを走査すると数 ms かかるので、1 ms の制限時間なら途中で打ち切られる
  const auto root = hoversize::testing::EnsureBenchTree(10'000);
  ScanOptions options;
  options.max_workers = 1;
  options.timeout = std::chrono::milliseconds(1);

  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, root.wstring(), 1, nullptr, 0, options);
  job.Wait();
  const ScanResult result = job.Snapshot();
  CHECK(job.IsFinished());
  // 打ち切りは中断ではない (概算の結果としてキャッシュしてよい)
  CHECK_FALSE(job.IsCancelled());
  CHECK(result.timed_out);
  CHECK_FALSE(result.is_complete);
  CHECK(result.file_count < 10'000);
}

TEST_CASE("ScanJob completes normally within the timeout", "[scanner][timeout]")
{
  const auto root = hoversize::testing::EnsureBenchTree(10'000);
  ScanOptions options;
  options.timeout = std::chrono::seconds(60);

  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, root.wstring(), 1, nullptr, 0, options);
  job.Wait();
  const ScanResult result = job.Snapshot();
  CHECK_FALSE(result.timed_out);
  CHECK_FALSE(job.IsCancelled());
  CHECK(result.is_complete);
  CHECK(result.file_count == 10'000);
}

TEST_CASE("ScanJob without a timeout never times out", "[scanner][timeout]")
{
  TempDir temp;
  CreateSizedFile(temp.path() / L"a.bin", 1);
  const ScanResult result = ScanAndWait(temp.path());
  CHECK_FALSE(result.timed_out);
  CHECK(result.is_complete);
}

TEST_CASE("ScanJob without a timeout scans a large tree to the end", "[scanner][timeout]")
{
  // 1 スレッドで、1 ms の制限時間なら打ち切られる大きさのツリーを、制限時間 0 (既定) で最後まで走査する
  const auto root = hoversize::testing::EnsureBenchTree(10'000);
  ScanOptions options;
  options.max_workers = 1;
  REQUIRE(options.timeout.count() == 0);

  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, root.wstring(), 1, nullptr, 0, options);
  job.Wait();
  const ScanResult result = job.Snapshot();
  CHECK(result.is_complete);
  CHECK_FALSE(result.timed_out);
  CHECK_FALSE(job.IsCancelled());
  CHECK(result.file_count == 10'000);
}

// 応答しないネットワークドライブの代わりに、子ディレクトリを開く NtOpenFile を、
// 何も書き込まれないパイプの読み取り (CancelSynchronousIo で取り消すまで返らない同期 I/O) に差し替える。
// Release() でパイプに書き込むと、読み取りが返って本来の NtOpenFile で開く (走査中の状態を作るため)
class HangingOpenFile
{
public:
  HangingOpenFile()
  {
    CreatePipe(&read_, &write_, nullptr, 0);
    entered_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    instance_ = this;
    real_open_file_ = nt::GetApi().open_file;
    api_.open_file = &OpenFile;
    api_.query_directory_file_ex = nt::GetApi().query_directory_file_ex;
    nt::SetApiForTesting(&api_);
  }

  ~HangingOpenFile()
  {
    nt::SetApiForTesting(nullptr);
    instance_ = nullptr;
    CloseHandle(entered_);
    CloseHandle(write_);
    CloseHandle(read_);
  }

  HangingOpenFile(const HangingOpenFile&) = delete;
  HangingOpenFile& operator=(const HangingOpenFile&) = delete;

  // 走査スレッドが返らない I/O に入るまで待つ
  [[nodiscard]] bool WaitEntered() const
  {
    return WaitForSingleObject(entered_, 5000) == WAIT_OBJECT_0;
  }

  // 止めている NtOpenFile を 1 回分進める
  void Release() const
  {
    const char byte = 1;
    DWORD written = 0;
    WriteFile(write_, &byte, 1, &written, nullptr);
  }

private:
  static NTSTATUS NTAPI OpenFile(PHANDLE handle, ACCESS_MASK access, POBJECT_ATTRIBUTES attributes, PIO_STATUS_BLOCK io, ULONG share, ULONG options)
  {
    SetEvent(instance_->entered_);
    char byte = 0;
    DWORD read = 0;
    // Release() されるか、取り消されるまで返らない
    if (ReadFile(instance_->read_, &byte, 1, &read, nullptr) && read == 1)
    {
      return instance_->real_open_file_(handle, access, attributes, io, share, options);
    }
    return kStatusCancelled;
  }

  static constexpr NTSTATUS kStatusCancelled = static_cast<NTSTATUS>(0xC0000120L);
  static inline HangingOpenFile* instance_ = nullptr;

  HANDLE read_ = nullptr;
  HANDLE write_ = nullptr;
  HANDLE entered_ = nullptr;
  nt::NtOpenFileFn real_open_file_ = nullptr;
  nt::Api api_;
};

// 返らない I/O を取り消さなければ終わらないので、取り消しが効いていれば十分に短い時間で終わる
constexpr auto kCancelDeadline = std::chrono::seconds(5);

TEST_CASE("The timeout cancels an I/O call that does not return", "[scanner][timeout]")
{
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"sub");
  CreateSizedFile(temp.path() / L"a.bin", 10);
  HangingOpenFile hang;
  ScanOptions options;
  options.timeout = std::chrono::milliseconds(200);

  ScanPool pool(kTestPoolThreads);
  const auto start = std::chrono::steady_clock::now();
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0, options);
  job.Wait();
  CHECK(std::chrono::steady_clock::now() - start < kCancelDeadline);
  CHECK(hang.WaitEntered());
  CHECK_FALSE(job.IsCancelled());
  const ScanResult result = job.Snapshot();
  CHECK(result.timed_out);
  CHECK(result.file_count == 1); // ルートの列挙までは集計されている
  // 取り消した I/O の失敗は「アクセスできなかった項目」として扱わない
  CHECK_FALSE(result.is_partial);
}

TEST_CASE("A stop request cancels an I/O call that does not return", "[scanner][timeout]")
{
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"sub");
  HangingOpenFile hang;

  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0);
  REQUIRE(hang.WaitEntered());
  const auto start = std::chrono::steady_clock::now();
  job.RequestStop();
  job.Wait();
  CHECK(std::chrono::steady_clock::now() - start < kCancelDeadline);
  CHECK(job.IsCancelled());
  CHECK_FALSE(job.Snapshot().is_partial);
  CHECK_FALSE(job.Snapshot().is_complete);
}

TEST_CASE("ScanJob moves from scanning to complete when the whole tree is scanned", "[scanner][streaming]")
{
  TempDir temp;
  CreateSizedFile(temp.path() / L"a.bin", 10);
  std::filesystem::create_directory(temp.path() / L"sub");
  CreateSizedFile(temp.path() / L"sub" / L"b.bin", 20);
  HangingOpenFile hang;

  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0);
  REQUIRE(hang.WaitEntered());

  // 走査中: 子フォルダーを開く途中で止めている
  const ScanResult scanning = job.Snapshot();
  CHECK_FALSE(job.IsFinished());
  CHECK_FALSE(scanning.is_complete);
  CHECK(scanning.file_count <= 1);
  CHECK_FALSE(IsCacheable(scanning));

  // 完了: 止めていた I/O を進めると、サブツリーまで集計して確定する
  hang.Release();
  job.Wait();
  const ScanResult complete = job.Snapshot();
  CHECK(job.IsFinished());
  CHECK_FALSE(job.IsCancelled());
  CHECK(complete.is_complete);
  CHECK_FALSE(complete.timed_out);
  CHECK_FALSE(complete.is_partial);
  CHECK(complete.file_count == 2);
  CHECK(complete.total_bytes == 30);
  CHECK(IsCacheable(complete));
}

TEST_CASE("An interrupted scan is discarded instead of cached", "[scanner][streaming]")
{
  TempDir temp;
  CreateSizedFile(temp.path() / L"a.bin", 10);
  std::filesystem::create_directory(temp.path() / L"sub");
  HangingOpenFile hang;

  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0);
  REQUIRE(hang.WaitEntered());
  // ホバーを外したとき (ScanJob の破棄) と同じ停止要求
  job.RequestStop();
  job.Wait();
  const ScanResult result = job.Snapshot();
  CHECK(job.IsCancelled());
  CHECK_FALSE(result.is_complete);
  CHECK_FALSE(result.timed_out);

  const auto key = QueryCacheKey(temp.path().wstring());
  REQUIRE(key);
  CacheManager cache(4, std::chrono::seconds(60));
  CHECK_FALSE(cache.Store(*key, result));
  CHECK(cache.Find(*key) == nullptr);
}

TEST_CASE("Destroying the pool cancels an I/O call that does not return", "[scanner][timeout]")
{
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"sub");
  HangingOpenFile hang;

  std::optional<ScanJob> job;
  std::chrono::steady_clock::time_point start;
  {
    ScanPool pool(kTestPoolThreads);
    job.emplace(pool, temp.path().wstring(), 1, nullptr, 0);
    REQUIRE(hang.WaitEntered());
    start = std::chrono::steady_clock::now();
  }
  CHECK(std::chrono::steady_clock::now() - start < kCancelDeadline);
  CHECK(job->IsFinished());
  CHECK(job->IsCancelled());
}

TEST_CASE("A stop request is a cancellation, not a timeout", "[scanner][timeout]")
{
  const auto root = hoversize::testing::EnsureBenchTree(10'000);
  ScanOptions options;
  options.max_workers = 1;
  options.timeout = std::chrono::seconds(60);

  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, root.wstring(), 1, nullptr, 0, options);
  job.RequestStop();
  job.Wait();
  CHECK_FALSE(job.Snapshot().timed_out);
}

namespace
{

// ルートの直下の子フォルダーごとに、子を単独で走査した結果と、親の走査で集めた子の結果が一致するか確かめる
void CheckChildrenMatch(const std::filesystem::path& root, const std::vector<ChildScanResult>& children, const ScanOptions& options)
{
  for (const auto& entry : std::filesystem::directory_iterator(root))
  {
    if (!entry.is_directory() || entry.is_symlink() || (GetFileAttributesW(entry.path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT))
    {
      continue;
    }
    CAPTURE(entry.path().wstring());
    const auto key = QueryCacheKey(entry.path().wstring());
    REQUIRE(key);
    const auto found = std::ranges::find(children, key->file_id, &ChildScanResult::file_id);
    REQUIRE(found != children.end());
    ScanOptions alone = options;
    alone.collect_children = false;
    const ScanResult expected = ScanAndWait(entry.path(), alone);
    CHECK(found->stats.file_count == expected.file_count);
    CHECK(found->stats.folder_count == expected.folder_count);
    CHECK(found->stats.total_bytes == expected.total_bytes);
    CHECK(found->stats.allocated_bytes == expected.allocated_bytes);
    CHECK(found->stats.is_partial == expected.is_partial);
    CHECK(found->stats.is_complete);
    CHECK(found->stats.has_more_child_folders == expected.has_more_child_folders);
    auto names = found->stats.child_folder_names;
    auto expected_names = expected.child_folder_names;
    std::ranges::sort(names);
    std::ranges::sort(expected_names);
    CHECK(names == expected_names);
  }
}

} // namespace

TEST_CASE("Each child folder's result equals scanning the child alone", "[scanner][children]")
{
  TempDir temp;
  const auto& root = temp.path();
  // 並列走査で子の配下が他のスレッドへ渡される程度の幅と深さを持たせる
  for (int group = 0; group < 6; ++group)
  {
    for (int dir = 0; dir < 10; ++dir)
    {
      const auto path = root / std::format(L"g{}", group) / std::format(L"d{}", dir) / L"leaf";
      std::filesystem::create_directories(path);
      for (int file = 0; file <= group; ++file)
      {
        CreateSizedFile(path / std::format(L"f{}.bin", file), (static_cast<uint64_t>(group) * 1000) + (static_cast<uint64_t>(dir) * 10) + static_cast<uint64_t>(file));
      }
    }
  }
  std::filesystem::create_directory(root / L"empty");
  CreateSizedFile(root / L"top.bin", 7);
  // ジャンクションは辿らないので、子の結果にも含めない
  CreateJunction(root / L"link", root / L"g0");

  ScanOptions options = GenerateEngine();
  CAPTURE(options.use_native_api, options.max_workers);
  options.collect_children = true;
  options.child_min_entries = 0;
  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, root.wstring(), 1, nullptr, 0, options);
  job.Wait();
  REQUIRE(job.Snapshot().is_complete);
  const std::vector<ChildScanResult> children = job.TakeCompletedChildren();
  CHECK(children.size() == 7); // g0〜g5 と empty
  CheckChildrenMatch(root, children, options);
  // 取り出した分は次の呼び出しでは返らない
  CHECK(job.TakeCompletedChildren().empty());
}

TEST_CASE("Small child folders are not collected", "[scanner][children]")
{
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"small");
  CreateSizedFile(temp.path() / L"small" / L"a.bin", 1);
  std::filesystem::create_directories(temp.path() / L"large" / L"sub");
  for (int i = 0; i < 10; ++i)
  {
    CreateSizedFile(temp.path() / L"large" / L"sub" / std::format(L"{}.bin", i), 1);
  }

  ScanOptions options;
  options.collect_children = true;
  options.child_min_entries = 10; // small は 1 件、large は 11 件 (フォルダー 1 + ファイル 10)
  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0, options);
  job.Wait();
  const auto children = job.TakeCompletedChildren();
  REQUIRE(children.size() == 1);
  CHECK(children[0].stats.file_count == 10);
  CHECK(children[0].stats.folder_count == 1);
}

TEST_CASE("Child folders are not collected unless requested", "[scanner][children]")
{
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"sub");
  CreateSizedFile(temp.path() / L"sub" / L"a.bin", 1);
  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0);
  job.Wait();
  CHECK(job.TakeCompletedChildren().empty());
}

TEST_CASE("Children finished before a stop request are kept, the others are not", "[scanner][children]")
{
  // a はファイルだけ、b は子フォルダーを持つ。1 スレッドで a → b の順に辿り、b/sub を開くところで止めて停止を要求する
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"a");
  CreateSizedFile(temp.path() / L"a" / L"1.bin", 10);
  CreateSizedFile(temp.path() / L"a" / L"2.bin", 20);
  std::filesystem::create_directories(temp.path() / L"b" / L"sub");
  CreateSizedFile(temp.path() / L"b" / L"3.bin", 30);
  HangingOpenFile hang;
  // 子ディレクトリを開く NtOpenFile を 2 回 (a と b) だけ進める。3 回目 (b/sub) は返らない
  hang.Release();
  hang.Release();

  ScanOptions options;
  options.max_workers = 1;
  options.collect_children = true;
  options.child_min_entries = 0;
  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0, options);

  // a を読み終えるまで待つ (b/sub で止まっている間に、a の結果は集まる)
  std::vector<ChildScanResult> children;
  const auto deadline = std::chrono::steady_clock::now() + kCancelDeadline;
  while (children.empty() && std::chrono::steady_clock::now() < deadline)
  {
    children = job.TakeCompletedChildren();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  CHECK_FALSE(job.IsFinished());
  job.RequestStop();
  job.Wait();
  CHECK(job.IsCancelled());
  // 止めた後も、読み終えていなかった b は返らない
  for (auto& late : job.TakeCompletedChildren())
  {
    children.push_back(std::move(late));
  }

  REQUIRE(children.size() == 1);
  const auto key = QueryCacheKey((temp.path() / L"a").wstring());
  REQUIRE(key);
  CHECK(children[0].file_id == key->file_id);
  CHECK(children[0].stats.file_count == 2);
  CHECK(children[0].stats.total_bytes == 30);
  CHECK(children[0].stats.is_complete);
  CHECK_FALSE(children[0].stats.is_partial);
}

namespace
{

// 子の結果 (ChildScanResult) を、走査に渡す写し (KnownFolder) にする
std::shared_ptr<const std::vector<KnownFolder>> ToKnown(const std::vector<ChildScanResult>& children)
{
  std::vector<KnownFolder> known;
  for (const ChildScanResult& child : children)
  {
    known.push_back(KnownFolder{ child.file_id, child.stats.total_bytes, child.stats.allocated_bytes, child.stats.file_count, child.stats.folder_count, child.stats.is_partial });
  }
  std::ranges::sort(known, {}, &KnownFolder::file_id);
  return std::make_shared<const std::vector<KnownFolder>>(std::move(known));
}

} // namespace

TEST_CASE("Reusing cached child results gives the same totals as a full scan", "[scanner][children]")
{
  TempDir temp;
  const auto& root = temp.path();
  for (int group = 0; group < 6; ++group)
  {
    for (int dir = 0; dir < 8; ++dir)
    {
      const auto path = root / std::format(L"g{}", group) / std::format(L"d{}", dir);
      std::filesystem::create_directories(path / L"leaf");
      CreateSizedFile(path / L"leaf" / L"a.bin", (static_cast<uint64_t>(group) * 100) + static_cast<uint64_t>(dir));
      CreateSizedFile(path / L"b.bin", 5000);
    }
  }
  CreateSizedFile(root / L"top.bin", 7);
  const ScanOptions engine = GenerateEngine();
  CAPTURE(engine.use_native_api, engine.max_workers);

  const ScanResult full = ScanAndWait(root, engine);
  // 子の結果を集める (アプリでは、これがキャッシュに入る)
  ScanOptions collect = engine;
  collect.collect_children = true;
  collect.child_min_entries = 0;
  std::vector<ChildScanResult> children;
  {
    ScanPool pool(kTestPoolThreads);
    ScanJob job(pool, root.wstring(), 1, nullptr, 0, collect);
    job.Wait();
    children = job.TakeCompletedChildren();
  }
  REQUIRE(children.size() == 6);

  SECTION("every child is reused")
  {
    ScanOptions reuse = engine;
    reuse.known_children = ToKnown(children);
    ScanPool pool(kTestPoolThreads);
    ScanJob job(pool, root.wstring(), 1, nullptr, 0, reuse);
    job.Wait();
    const ScanResult result = job.Snapshot();
    CHECK(job.ReusedChildren() == 6);
    CHECK(result.file_count == full.file_count);
    CHECK(result.folder_count == full.folder_count);
    CHECK(result.total_bytes == full.total_bytes);
    CHECK(result.allocated_bytes == full.allocated_bytes);
    CHECK(result.is_complete);
    CHECK_FALSE(result.is_partial);
    // 子フォルダー名は親の列挙で得るので変わらない
    CHECK(result.child_folder_names.size() == full.child_folder_names.size());
  }

  SECTION("only some children are reused")
  {
    children.resize(2);
    ScanOptions reuse = engine;
    reuse.known_children = ToKnown(children);
    ScanPool pool(kTestPoolThreads);
    ScanJob job(pool, root.wstring(), 1, nullptr, 0, reuse);
    job.Wait();
    const ScanResult result = job.Snapshot();
    CHECK(job.ReusedChildren() == 2);
    CHECK(result.file_count == full.file_count);
    CHECK(result.folder_count == full.folder_count);
    CHECK(result.total_bytes == full.total_bytes);
  }
}

TEST_CASE("A reused child with unreadable items makes the parent partial", "[scanner][children]")
{
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"sub");
  CreateSizedFile(temp.path() / L"sub" / L"a.bin", 10);
  const auto key = QueryCacheKey((temp.path() / L"sub").wstring());
  REQUIRE(key);

  ScanOptions options;
  options.known_children = std::make_shared<const std::vector<KnownFolder>>(std::vector<KnownFolder>{ KnownFolder{ key->file_id, 10, 4096, 1, 0, true } });
  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0, options);
  job.Wait();
  const ScanResult result = job.Snapshot();
  CHECK(job.ReusedChildren() == 1);
  CHECK(result.file_count == 1);
  CHECK(result.total_bytes == 10);
  CHECK(result.is_partial);
  CHECK(result.is_complete);
}

TEST_CASE("Results of other folders are not reused", "[scanner][children]")
{
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"sub");
  CreateSizedFile(temp.path() / L"sub" / L"a.bin", 10);

  ScanOptions options;
  KnownFolder other;
  other.file_id.fill(0xFF);
  other.file_count = 1000;
  options.known_children = std::make_shared<const std::vector<KnownFolder>>(std::vector<KnownFolder>{ other });
  ScanPool pool(kTestPoolThreads);
  ScanJob job(pool, temp.path().wstring(), 1, nullptr, 0, options);
  job.Wait();
  CHECK(job.ReusedChildren() == 0);
  CHECK(job.Snapshot().file_count == 1);
}