// 走査エンジンの計測。ファイルシステムキャッシュがウォームな状態の値になる
// (2 回目以降の反復はディレクトリ情報が OS のキャッシュに載っているため)。
//
// 第 2 引数で列挙 API と並列数を切り替える:
//   0 = Win32 (GetFileInformationByHandleEx)・1 スレッド
//   1 = Native (NtQueryDirectoryFileEx)・1 スレッド
//   2 = Native・並列 (ボリュームの種類から自動)
//
// 環境変数 HOVERSIZE_BENCH_DIR を設定すると、そのフォルダーの走査も計測する。

#include "core/scanner.hpp"

#include "file_tree.hpp"

#include <benchmark/benchmark.h>

#include <array>
#include <exception>
#include <string>

using namespace hoversize::core;

namespace
{

// ScanOptions は known_children (shared_ptr) を持つので constexpr にできない
const std::array<ScanOptions, 3> kEngines{ ScanOptions{ false, 1 }, ScanOptions{ true, 1 }, ScanOptions{ true, 0 } };
constexpr std::array<const char*, 3> kEngineNames{ "win32_1thread", "native_1thread", "native_parallel" };

ScanPool& BenchPool()
{
  static ScanPool pool;
  return pool;
}

void RunScanBenchmark(benchmark::State& state, const std::wstring& root, const ScanOptions& options)
{
  ScanResult result;
  for (auto _ : state)
  {
    ScanJob job(BenchPool(), root, 1, nullptr, 0, options);
    job.Wait();
    result = job.Snapshot();
    benchmark::DoNotOptimize(result);
  }
  state.counters["files"] = static_cast<double>(result.file_count);
  state.counters["folders"] = static_cast<double>(result.folder_count);
  state.SetItemsProcessed(static_cast<int64_t>(state.iterations()) * (result.file_count + result.folder_count));
}

void BM_ScanTree(benchmark::State& state)
{
  const auto root = hoversize::testing::EnsureBenchTree(static_cast<uint32_t>(state.range(0)));
  const auto engine = static_cast<size_t>(state.range(1));
  state.SetLabel(kEngineNames[engine]);
  RunScanBenchmark(state, root.wstring(), kEngines[engine]);
}

BENCHMARK(BM_ScanTree)->ArgsProduct({ { 10'000, 100'000 }, { 0, 1, 2 } })->Unit(benchmark::kMillisecond)->UseRealTime();

void BM_ScanEnvDir(benchmark::State& state, const std::wstring& root, size_t engine)
{
  try
  {
    RunScanBenchmark(state, root, kEngines[engine]);
  }
  catch (const std::exception& error)
  {
    state.SkipWithError(error.what());
  }
}

// 静的初期化で例外を出さないよう、登録に失敗したら登録しないだけにする
bool RegisterEnvDirBenchmarks() noexcept
{
  try
  {
    std::array<wchar_t, 32768> buffer{};
    const DWORD length = GetEnvironmentVariableW(L"HOVERSIZE_BENCH_DIR", buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size())
    {
      return false;
    }
    const std::wstring root(buffer.data(), length);
    for (size_t engine = 0; engine < kEngines.size(); ++engine)
    {
      benchmark::RegisterBenchmark(std::string("BM_ScanEnvDir/") + kEngineNames[engine], BM_ScanEnvDir, root, engine)->Unit(benchmark::kMillisecond)->UseRealTime();
    }
    return true;
  }
  catch (...)
  {
    return false;
  }
}

const bool kEnvDirRegistered = RegisterEnvDirBenchmarks();

} // namespace
