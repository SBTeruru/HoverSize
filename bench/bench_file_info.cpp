// ファイルにホバーしたときのメタデータ取得の計測 (KPI: 1 ms 未満)

#include "core/file_info.hpp"

#include "file_tree.hpp"

#include <benchmark/benchmark.h>

#include <objbase.h>

using namespace hoversize::core;

namespace
{

void BM_QueryFileInfo(benchmark::State& state)
{
  // パス取得スレッドと同じく STA で呼ぶ (種類名の取得にシェルを使うため)
  const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  hoversize::testing::TempDir temp;
  const auto path = temp.path() / L"document.txt";
  hoversize::testing::CreateSizedFile(path, 123456);
  const std::wstring path_string = path.wstring();
  for (auto _ : state)
  {
    benchmark::DoNotOptimize(QueryFileInfo(path_string));
  }
  if (SUCCEEDED(init))
  {
    CoUninitialize();
  }
}

BENCHMARK(BM_QueryFileInfo)->Unit(benchmark::kMicrosecond);

} // namespace
