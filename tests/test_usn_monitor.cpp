#include "core/usn_monitor.hpp"

#include "file_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

using namespace hoversize::core;
using hoversize::testing::CreateSizedFile;
using hoversize::testing::TempDir;
using namespace std::chrono_literals;

namespace
{

constexpr auto kTimeout = 10s;

CacheKey KeyOf(const std::filesystem::path& path)
{
  const auto key = QueryCacheKey(path.wstring());
  REQUIRE(key.has_value());
  return *key;
}

VolumeWatchState WaitWhileStarting(const UsnMonitor& monitor, uint64_t volume_serial)
{
  const auto deadline = std::chrono::steady_clock::now() + kTimeout;
  while (monitor.State(volume_serial) == VolumeWatchState::kStarting && std::chrono::steady_clock::now() < deadline)
  {
    std::this_thread::sleep_for(10ms);
  }
  return monitor.State(volume_serial);
}

// root のボリュームの追跡を始める。USN ジャーナルを読めない環境 (FAT 上の TEMP など) ではテストを飛ばす
void StartWatching(UsnMonitor& monitor, const std::filesystem::path& root)
{
  const uint64_t volume = KeyOf(root).volume_serial;
  monitor.Watch(root.wstring(), volume);
  if (WaitWhileStarting(monitor, volume) != VolumeWatchState::kWatching)
  {
    SKIP("この環境では USN ジャーナルを読めない");
  }
}

// expected のキーがすべて通知されるまで待ち、それまでに通知されたキーを返す
std::vector<CacheKey> WaitForKeys(UsnMonitor& monitor, const std::vector<CacheKey>& expected)
{
  std::vector<CacheKey> seen;
  const auto deadline = std::chrono::steady_clock::now() + kTimeout;
  while (std::chrono::steady_clock::now() < deadline)
  {
    const Invalidations invalidations = monitor.TakeInvalidations();
    seen.insert(seen.end(), invalidations.keys.begin(), invalidations.keys.end());
    const bool all = std::ranges::all_of(expected, [&seen](const CacheKey& key)
    {
      return std::ranges::find(seen, key) != seen.end();
    });
    if (all)
    {
      break;
    }
    std::this_thread::sleep_for(50ms);
  }
  return seen;
}

bool Contains(const std::vector<CacheKey>& keys, const CacheKey& key)
{
  return std::ranges::find(keys, key) != keys.end();
}

} // namespace

TEST_CASE("UsnMonitor invalidates the folder of a new file and all its ancestors", "[usn]")
{
  TempDir temp;
  const auto root = temp.path() / L"root";
  std::filesystem::create_directories(root / L"a" / L"b");
  std::filesystem::create_directories(root / L"untouched");

  UsnMonitor monitor(nullptr, 0);
  StartWatching(monitor, root);
  CreateSizedFile(root / L"a" / L"b" / L"new.bin", 5000);

  const auto keys = WaitForKeys(monitor, { KeyOf(root / L"a" / L"b"), KeyOf(root / L"a"), KeyOf(root), KeyOf(temp.path()) });
  CHECK(Contains(keys, KeyOf(root / L"a" / L"b")));
  CHECK(Contains(keys, KeyOf(root / L"a")));
  CHECK(Contains(keys, KeyOf(root)));
  // 祖先はボリュームのルートまで辿る
  CHECK(Contains(keys, KeyOf(temp.path())));
  // 変更の無い兄弟フォルダーは無効にしない
  CHECK_FALSE(Contains(keys, KeyOf(root / L"untouched")));
}

TEST_CASE("UsnMonitor reports deleted and grown files", "[usn]")
{
  TempDir temp;
  const auto dir = temp.path() / L"dir";
  std::filesystem::create_directories(dir);
  CreateSizedFile(dir / L"delete.bin", 100);
  CreateSizedFile(dir / L"grow.bin", 100);

  UsnMonitor monitor(nullptr, 0);
  StartWatching(monitor, dir);

  SECTION("deletion")
  {
    std::filesystem::remove(dir / L"delete.bin");
  }
  SECTION("appended data")
  {
    std::ofstream(dir / L"grow.bin", std::ios::app | std::ios::binary) << "more data";
  }
  CHECK(Contains(WaitForKeys(monitor, { KeyOf(dir) }), KeyOf(dir)));
}

TEST_CASE("UsnMonitor invalidates both the old and new parents of a moved folder", "[usn]")
{
  TempDir temp;
  const auto source = temp.path() / L"source";
  const auto destination = temp.path() / L"destination";
  std::filesystem::create_directories(source / L"moved");
  std::filesystem::create_directories(destination);
  CreateSizedFile(source / L"moved" / L"file.bin", 4096);
  const CacheKey moved = KeyOf(source / L"moved");

  UsnMonitor monitor(nullptr, 0);
  StartWatching(monitor, temp.path());
  std::filesystem::rename(source / L"moved", destination / L"moved");

  const auto keys = WaitForKeys(monitor, { KeyOf(source), KeyOf(destination), moved });
  CHECK(Contains(keys, KeyOf(source)));
  CHECK(Contains(keys, KeyOf(destination)));
  // 移動したフォルダー自身も無効にする (FileID は移動後も同じ)
  CHECK(Contains(keys, moved));
  CHECK(Contains(keys, KeyOf(temp.path())));
}

TEST_CASE("UsnMonitor falls back for volumes it cannot track", "[usn]")
{
  UsnMonitor monitor(nullptr, 0);

  SECTION("network path")
  {
    constexpr uint64_t kVolume = 0x1234;
    monitor.Watch(L"\\\\localhost\\hoversize-no-such-share\\dir", kVolume);
    CHECK(WaitWhileStarting(monitor, kVolume) == VolumeWatchState::kUnsupported);
    CHECK_FALSE(monitor.WatchingSince(kVolume).has_value());
  }

  SECTION("volume serial does not match the path")
  {
    TempDir temp;
    const uint64_t wrong_volume = KeyOf(temp.path()).volume_serial ^ 1;
    monitor.Watch(temp.path().wstring(), wrong_volume);
    CHECK(WaitWhileStarting(monitor, wrong_volume) == VolumeWatchState::kUnsupported);
  }

  SECTION("missing path")
  {
    constexpr uint64_t kVolume = 0x5678;
    monitor.Watch(L"Q:\\hoversize\\no\\such\\path", kVolume);
    CHECK(WaitWhileStarting(monitor, kVolume) == VolumeWatchState::kUnsupported);
  }
}

TEST_CASE("UsnMonitor stops watching on Unwatch and on destruction", "[usn]")
{
  TempDir temp;
  const uint64_t volume = KeyOf(temp.path()).volume_serial;

  {
    UsnMonitor monitor(nullptr, 0);
    StartWatching(monitor, temp.path());
    REQUIRE(monitor.WatchingSince(volume).has_value());
    CHECK(monitor.WatchedVolumes() == std::vector<uint64_t>{ volume });

    monitor.Unwatch(volume);
    CHECK(monitor.State(volume) == VolumeWatchState::kNone);
    CHECK(monitor.WatchedVolumes().empty());

    // 監視中のまま破棄しても、ブロックしている読み取りを取り消してすぐに終わる
    monitor.Watch(temp.path().wstring(), volume);
    REQUIRE(WaitWhileStarting(monitor, volume) == VolumeWatchState::kWatching);
  }
  SUCCEED();
}
