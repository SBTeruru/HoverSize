#include "core/cache_manager.hpp"

#include "file_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <thread>

using namespace hoversize::core;
using hoversize::testing::TempDir;

namespace
{

CacheKey MakeKey(uint8_t id)
{
  CacheKey key;
  key.volume_serial = 1;
  key.file_id[0] = id;
  return key;
}

ScanResult MakeStats(uint64_t bytes)
{
  ScanResult stats;
  stats.total_bytes = bytes;
  stats.allocated_bytes = bytes * 2;
  stats.file_count = 3;
  stats.folder_count = 1;
  stats.child_folder_names = { L"child" };
  stats.is_complete = true;
  return stats;
}

} // namespace

TEST_CASE("CacheManager returns stored results", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));
  CHECK(cache.Find(MakeKey(1)) == nullptr);

  cache.Store(MakeKey(1), MakeStats(100));
  const auto result = cache.Find(MakeKey(1));
  const ScanResult& found = hoversize::testing::Unwrap(result);
  CHECK(found.total_bytes == 100);
  CHECK(found.allocated_bytes == 200);
  CHECK(found.child_folder_names == std::vector<std::wstring>{ L"child" });
  CHECK(cache.Find(MakeKey(2)) == nullptr);
}

TEST_CASE("CacheManager stores complete and timed-out results but not interrupted ones", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));

  ScanResult interrupted = MakeStats(100);
  interrupted.is_complete = false;
  CHECK_FALSE(IsCacheable(interrupted));
  CHECK_FALSE(cache.Store(MakeKey(1), interrupted));
  CHECK(cache.Find(MakeKey(1)) == nullptr);
  CHECK(cache.size() == 0);

  // 制限時間で打ち切った概算はキャッシュする
  ScanResult timed_out = MakeStats(200);
  timed_out.is_complete = false;
  timed_out.timed_out = true;
  CHECK(cache.Store(MakeKey(2), timed_out));
  CHECK(cache.Find(MakeKey(2)) != nullptr);

  CHECK(cache.Store(MakeKey(3), MakeStats(300)));
  CHECK(cache.Find(MakeKey(3)) != nullptr);
}

TEST_CASE("CacheManager keeps the previous entry when an interrupted result is stored", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));
  REQUIRE(cache.Store(MakeKey(1), MakeStats(100)));
  ScanResult interrupted = MakeStats(5);
  interrupted.is_complete = false;
  CHECK_FALSE(cache.Store(MakeKey(1), interrupted));
  const auto result = cache.Find(MakeKey(1));
  CHECK(hoversize::testing::Unwrap(result).total_bytes == 100);
}

TEST_CASE("CacheManager::Clear removes every entry", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));
  REQUIRE(cache.Store(MakeKey(1), MakeStats(100)));
  REQUIRE(cache.Store(MakeKey(2), MakeStats(200)));
  cache.Clear();
  CHECK(cache.size() == 0);
  CHECK(cache.Find(MakeKey(1)) == nullptr);
  CHECK(cache.Find(MakeKey(2)) == nullptr);
  CHECK_FALSE(cache.HasVolume(1));
  // クリアした後も使える
  CHECK(cache.Store(MakeKey(3), MakeStats(300)));
  CHECK(cache.Find(MakeKey(3)) != nullptr);
}

TEST_CASE("CacheManager overwrites an existing entry", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));
  cache.Store(MakeKey(1), MakeStats(100));
  cache.Store(MakeKey(1), MakeStats(300));
  const auto result = cache.Find(MakeKey(1));
  CHECK(hoversize::testing::Unwrap(result).total_bytes == 300);
}

TEST_CASE("CacheManager evicts the least recently used entry", "[cache]")
{
  CacheManager cache(2, std::chrono::seconds(60));
  cache.Store(MakeKey(1), MakeStats(1));
  cache.Store(MakeKey(2), MakeStats(2));
  // 1 を参照して最近使ったものにする -> 次の追加で 2 が追い出される
  REQUIRE(cache.Find(MakeKey(1)) != nullptr);
  cache.Store(MakeKey(3), MakeStats(3));

  CHECK(cache.Find(MakeKey(1)) != nullptr);
  CHECK(cache.Find(MakeKey(2)) == nullptr);
  CHECK(cache.Find(MakeKey(3)) != nullptr);
}

TEST_CASE("CacheManager drops expired entries", "[cache]")
{
  CacheManager cache(4, std::chrono::milliseconds(1));
  cache.Store(MakeKey(1), MakeStats(1));
  // GetTickCount64 の分解能 (約 16ms) より十分長く待つ
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK(cache.Find(MakeKey(1)) == nullptr);
}

TEST_CASE("CacheManager::Peek does not change the LRU order", "[cache]")
{
  CacheManager cache(2, std::chrono::seconds(60));
  cache.Store(MakeKey(1), MakeStats(1));
  cache.Store(MakeKey(2), MakeStats(2));
  // Find と違い、参照しても最近使ったものにならない -> 次の追加で 1 が追い出される
  CHECK(hoversize::testing::Unwrap(cache.Peek(MakeKey(1))).total_bytes == 1);
  CHECK(cache.Peek(MakeKey(3)) == nullptr);
  cache.Store(MakeKey(3), MakeStats(3));

  CHECK(cache.Peek(MakeKey(1)) == nullptr);
  CHECK(cache.Peek(MakeKey(2)) != nullptr);
  CHECK(cache.Peek(MakeKey(3)) != nullptr);
}

TEST_CASE("CacheManager::Peek ignores expired entries without removing them", "[cache]")
{
  CacheManager cache(4, std::chrono::milliseconds(1));
  cache.Store(MakeKey(1), MakeStats(1));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK(cache.Peek(MakeKey(1)) == nullptr);
  // const なので消さない (消すのは Find と PurgeExpired)
  CHECK(cache.size() == 1);
  CHECK(cache.PurgeExpired() == 1);
}

TEST_CASE("CacheManager::TrackedResults returns only results that can be trusted", "[cache]")
{
  CacheManager cache(8, std::chrono::seconds(60));
  CacheKey other_volume = MakeKey(5);
  other_volume.volume_serial = 2;
  ScanResult timed_out = MakeStats(4);
  timed_out.is_complete = false;
  timed_out.timed_out = true;

  cache.Store(MakeKey(3), MakeStats(3), std::chrono::seconds(60), true);
  cache.Store(MakeKey(1), MakeStats(1), std::chrono::seconds(60), true);
  cache.Store(MakeKey(2), MakeStats(2), std::chrono::seconds(60), false); // 追跡していない間の結果
  cache.Store(MakeKey(4), timed_out, std::chrono::seconds(60), true); // 打ち切った概算
  cache.Store(other_volume, MakeStats(5), std::chrono::seconds(60), true); // 別のボリューム
  cache.Store(MakeKey(6), MakeStats(6), std::chrono::milliseconds(1), true); // 期限切れになる
  std::this_thread::sleep_for(std::chrono::milliseconds(50));

  const std::vector<KnownFolder> known = cache.TrackedResults(1);
  REQUIRE(known.size() == 2);
  // FileID の昇順
  CHECK(known[0].file_id == MakeKey(1).file_id);
  CHECK(known[0].total_bytes == 1);
  CHECK(known[0].allocated_bytes == 2);
  CHECK(known[0].file_count == 3);
  CHECK(known[0].folder_count == 1);
  CHECK(known[1].file_id == MakeKey(3).file_id);
  // 既定の Store は追跡していない扱い
  cache.Clear();
  cache.Store(MakeKey(1), MakeStats(1));
  CHECK(cache.TrackedResults(1).empty());
}

TEST_CASE("QueryCacheKey identifies folders by FileID", "[cache]")
{
  TempDir temp;
  std::filesystem::create_directory(temp.path() / L"a");
  std::filesystem::create_directory(temp.path() / L"b");

  const auto a1 = QueryCacheKey((temp.path() / L"a").wstring());
  const auto a2 = QueryCacheKey((temp.path() / L"A").wstring()); // 大文字小文字が違っても同じフォルダー
  const auto b = QueryCacheKey((temp.path() / L"b").wstring());
  REQUIRE(a1.has_value());
  REQUIRE(a2.has_value());
  REQUIRE(b.has_value());
  CHECK(*a1 == *a2);
  CHECK_FALSE(*a1 == *b);
  CHECK(CacheKeyHash{}(*a1) == CacheKeyHash{}(*a2));

  CHECK_FALSE(QueryCacheKey((temp.path() / L"missing").wstring()).has_value());
}

TEST_CASE("CacheManager invalidates a single entry", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));
  cache.Store(MakeKey(1), MakeStats(1));
  cache.Store(MakeKey(2), MakeStats(2));

  cache.Invalidate(MakeKey(1));
  CHECK(cache.Find(MakeKey(1)) == nullptr);
  CHECK(cache.Find(MakeKey(2)) != nullptr);
  // 無いキーの無効化は何もしない
  cache.Invalidate(MakeKey(9));
  CHECK(cache.size() == 1);
}

TEST_CASE("CacheManager invalidates every entry on a volume", "[cache]")
{
  CacheManager cache(8, std::chrono::seconds(60));
  CacheKey other_volume = MakeKey(3);
  other_volume.volume_serial = 2;
  cache.Store(MakeKey(1), MakeStats(1));
  cache.Store(MakeKey(2), MakeStats(2));
  cache.Store(other_volume, MakeStats(3));

  CHECK(cache.HasVolume(1));
  cache.InvalidateVolume(1);
  CHECK_FALSE(cache.HasVolume(1));
  CHECK(cache.Find(MakeKey(1)) == nullptr);
  CHECK(cache.Find(MakeKey(2)) == nullptr);
  CHECK(cache.Find(other_volume) != nullptr);
}

TEST_CASE("CacheManager honors per-entry TTL", "[cache]")
{
  // 変更を追跡できないボリュームは短い TTL、追跡しているボリュームは長い TTL で保存する
  CacheManager cache(8, std::chrono::hours(1));
  cache.Store(MakeKey(1), MakeStats(1), std::chrono::milliseconds(1));
  cache.Store(MakeKey(2), MakeStats(2), std::chrono::hours(1));
  cache.Store(MakeKey(3), MakeStats(3)); // 既定の TTL
  std::this_thread::sleep_for(std::chrono::milliseconds(50));

  CHECK(cache.PurgeExpired() == 1);
  CHECK(cache.size() == 2);
  CHECK(cache.Find(MakeKey(1)) == nullptr);
  CHECK(cache.Find(MakeKey(2)) != nullptr);
  CHECK(cache.Find(MakeKey(3)) != nullptr);
}

TEST_CASE("CacheManager::Find returns the cached result without copying", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));
  cache.Store(MakeKey(1), MakeStats(100));
  cache.Store(MakeKey(2), MakeStats(200));

  const ScanResult* first = cache.Find(MakeKey(1));
  REQUIRE(first != nullptr);
  // LRU の並べ替え (splice) ではノードが移るだけなので、同じ要素を指し続ける
  REQUIRE(cache.Find(MakeKey(2)) != nullptr);
  const ScanResult* again = cache.Find(MakeKey(1));
  CHECK(again == first);
  CHECK(again->child_folder_names == std::vector<std::wstring>{ L"child" });
}
