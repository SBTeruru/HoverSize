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
  return stats;
}

} // namespace

TEST_CASE("CacheManager returns stored results", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));
  CHECK_FALSE(cache.Find(MakeKey(1)).has_value());

  cache.Store(MakeKey(1), MakeStats(100));
  const auto found = cache.Find(MakeKey(1));
  REQUIRE(found.has_value());
  CHECK(found->total_bytes == 100);
  CHECK(found->allocated_bytes == 200);
  CHECK(found->child_folder_names == std::vector<std::wstring>{ L"child" });
  CHECK_FALSE(cache.Find(MakeKey(2)).has_value());
}

TEST_CASE("CacheManager overwrites an existing entry", "[cache]")
{
  CacheManager cache(4, std::chrono::seconds(60));
  cache.Store(MakeKey(1), MakeStats(100));
  cache.Store(MakeKey(1), MakeStats(300));
  CHECK(cache.Find(MakeKey(1))->total_bytes == 300);
}

TEST_CASE("CacheManager evicts the least recently used entry", "[cache]")
{
  CacheManager cache(2, std::chrono::seconds(60));
  cache.Store(MakeKey(1), MakeStats(1));
  cache.Store(MakeKey(2), MakeStats(2));
  // 1 を参照して最近使ったものにする -> 次の追加で 2 が追い出される
  REQUIRE(cache.Find(MakeKey(1)).has_value());
  cache.Store(MakeKey(3), MakeStats(3));

  CHECK(cache.Find(MakeKey(1)).has_value());
  CHECK_FALSE(cache.Find(MakeKey(2)).has_value());
  CHECK(cache.Find(MakeKey(3)).has_value());
}

TEST_CASE("CacheManager drops expired entries", "[cache]")
{
  CacheManager cache(4, std::chrono::milliseconds(1));
  cache.Store(MakeKey(1), MakeStats(1));
  // GetTickCount64 の分解能 (約 16ms) より十分長く待つ
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK_FALSE(cache.Find(MakeKey(1)).has_value());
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
