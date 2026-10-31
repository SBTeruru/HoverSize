// キャッシュエンジンの計測

#include "core/cache_manager.hpp"

#include "file_tree.hpp"

#include <benchmark/benchmark.h>

#include <chrono>
#include <cstring>
#include <vector>

using namespace hoversize::core;

namespace
{

constexpr size_t kCapacity = 512;

CacheKey MakeKey(uint64_t id)
{
  CacheKey key;
  key.volume_serial = 0x1234;
  std::memcpy(key.file_id.data(), &id, sizeof(id));
  return key;
}

ScanResult MakeStats()
{
  ScanResult stats;
  stats.total_bytes = 123456789;
  stats.allocated_bytes = 123461632;
  stats.file_count = 1000;
  stats.folder_count = 100;
  stats.child_folder_names = { L"folder1", L"folder2", L"folder3" };
  stats.has_more_child_folders = true;
  return stats;
}

// 容量いっぱいのキャッシュからの検索 (ホバー時のキャッシュヒット)
void BM_CacheFindHit(benchmark::State& state)
{
  CacheManager cache(kCapacity, std::chrono::hours(1));
  for (uint64_t i = 0; i < kCapacity; ++i)
  {
    cache.Store(MakeKey(i), MakeStats());
  }
  uint64_t i = 0;
  for (auto _ : state)
  {
    const ScanResult* found = cache.Find(MakeKey(i++ % kCapacity));
    // ポインターを返すだけで終わらないよう、表示で使う値に触れる (DoNotOptimize には非 const の左辺値を渡す)
    uint64_t total_bytes = found->total_bytes;
    size_t child_count = found->child_folder_names.size();
    benchmark::DoNotOptimize(total_bytes);
    benchmark::DoNotOptimize(child_count);
  }
}

BENCHMARK(BM_CacheFindHit);

void BM_CacheFindMiss(benchmark::State& state)
{
  CacheManager cache(kCapacity, std::chrono::hours(1));
  for (uint64_t i = 0; i < kCapacity; ++i)
  {
    cache.Store(MakeKey(i), MakeStats());
  }
  uint64_t i = kCapacity;
  for (auto _ : state)
  {
    benchmark::DoNotOptimize(cache.Find(MakeKey(i++)));
  }
}

BENCHMARK(BM_CacheFindMiss);

// 容量いっぱいのキャッシュへの追加 (毎回 LRU の追い出しが起きる)
void BM_CacheStoreEvict(benchmark::State& state)
{
  CacheManager cache(kCapacity, std::chrono::hours(1));
  const ScanResult stats = MakeStats();
  uint64_t i = 0;
  for (auto _ : state)
  {
    cache.Store(MakeKey(i++), stats);
  }
}

BENCHMARK(BM_CacheStoreEvict);

// フォルダーの (ボリュームシリアル, FileID) の取得 (パス取得のたびに 1 回呼ばれる)
void BM_QueryCacheKey(benchmark::State& state)
{
  hoversize::testing::TempDir temp;
  const std::wstring path = temp.path().wstring();
  for (auto _ : state)
  {
    benchmark::DoNotOptimize(QueryCacheKey(path));
  }
}

BENCHMARK(BM_QueryCacheKey)->Unit(benchmark::kMicrosecond);

} // namespace
