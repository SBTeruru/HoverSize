set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  GoogleBenchmark
  GIT_REPOSITORY https://github.com/google/benchmark.git
  GIT_TAG        v1.9.5
  SYSTEM
)
FetchContent_MakeAvailable(GoogleBenchmark)

add_executable(hoversize_bench
  bench_cache.cpp
  bench_file_info.cpp
  bench_scanner.cpp
)

target_link_libraries(hoversize_bench PRIVATE
  hoversize_core
  benchmark::benchmark_main
)

# テスト用のファイルツリー作成ヘルパー (tests/file_tree.hpp) を共有する
target_include_directories(hoversize_bench PRIVATE ${PROJECT_SOURCE_DIR}/tests)
