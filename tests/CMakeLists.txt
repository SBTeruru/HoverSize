FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG        v3.16.0
  SYSTEM
)
# Catch2 はメッセージ (CAPTURE 等) を関数内 static の変数に持ち、プロセスの終了まで解放しない。
# このオプションで thread_local にすると、テストを実行したスレッドの終了時に解放されるので、
# test_main.cpp のリーク検出 (スレッドの終了後に確認する) にリークとして数えられない
set(CATCH_CONFIG_THREAD_SAFE_ASSERTIONS ON CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(Catch2)

include(Catch)

add_executable(hoversize_tests
  test_main.cpp
  test_cache_manager.cpp
  test_disk_space.cpp
  test_file_info.cpp
  test_hover_surface.cpp
  test_overlay_style.cpp
  test_path_util.cpp
  test_scanner.cpp
  test_settings.cpp
  test_startup.cpp
  test_usn_monitor.cpp
  # 表示する行の組み立て (描画やウィンドウには依存しない) はアプリ本体のソースを直接テストする
  ${PROJECT_SOURCE_DIR}/src/ui/overlay_style.cpp
)

# 走査のテストは、返らない I/O を再現するために hoversize_core 内部の nt_api.hpp (SetApiForTesting) を使う
target_include_directories(hoversize_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/core)

target_link_libraries(hoversize_tests PRIVATE
  hoversize_core
  # main は test_main.cpp (Debug ビルドでメモリリークを検出する)
  Catch2::Catch2
)

catch_discover_tests(hoversize_tests)
