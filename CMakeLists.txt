cmake_minimum_required(VERSION 3.25)

project(HoverSize VERSION 0.2.0 LANGUAGES CXX)

if(NOT MSVC OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "HoverSize は現在 MSVC (cl.exe) のみ対応しています")
endif()

option(HOVERSIZE_BUILD_TESTS "Catch2 による単体テストをビルドする" OFF)
option(HOVERSIZE_BUILD_BENCHMARKS "Google Benchmark による KPI 計測をビルドする" OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

# 自前のターゲットにだけ付けるコンパイル設定 (外部ライブラリには付けない)
add_library(hoversize_options INTERFACE)

target_compile_definitions(hoversize_options INTERFACE
  UNICODE
  _UNICODE
  # WIN32_LEAN_AND_MEAN は exdisp.h (IShellWindows) が依存する OLE ヘッダーを除外してしまうため定義しない
  NOMINMAX
  # Windows 10 1709 (NtQueryDirectoryFileEx の最小バージョン) 以降
  _WIN32_WINNT=0x0A00
  WINVER=0x0A00
  NTDDI_VERSION=0x0A000004
)

target_compile_options(hoversize_options INTERFACE
  /W4
  /permissive-
  /utf-8
  /Zc:__cplusplus
  /Zc:preprocessor
)

# 並列走査のタスクキュー (ヘッダーオンリー)
FetchContent_Declare(
  concurrentqueue
  GIT_REPOSITORY https://github.com/cameron314/concurrentqueue.git
  GIT_TAG        v1.0.4
  SYSTEM
)
# v1.0.4 の CMakeLists.txt は古い cmake_minimum_required (3.10 未満) を使っていて非推奨の警告が出るので、
# 取り込む間だけ最小バージョンを読み替える
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)
FetchContent_MakeAvailable(concurrentqueue)
unset(CMAKE_POLICY_VERSION_MINIMUM)

# 走査・キャッシュ・パス取得 (アプリ本体・テスト・ベンチマークで共有する)
add_library(hoversize_core STATIC
  src/core/cache_manager.cpp
  src/core/file_info.cpp
  src/core/nt_api.cpp
  src/core/path_fetcher.cpp
  src/core/scanner.cpp
  src/core/usn_monitor.cpp
)

target_include_directories(hoversize_core PUBLIC include)

target_link_libraries(hoversize_core PUBLIC
  hoversize_options
  ole32
  oleaut32
  uuid
  shell32
)

# moodycamel のヘッダーは scanner.cpp の内部でだけ使う (公開ヘッダーには出さない)
target_link_libraries(hoversize_core PRIVATE concurrentqueue)

add_executable(HoverSize WIN32
  src/main.cpp
  src/app.cpp
  src/ui/dcomp_overlay.cpp
  src/ui/gdi_overlay.cpp
  src/ui/overlay.cpp
  src/ui/overlay_style.cpp
  src/ui/tooltip_suppressor.cpp
  res/HoverSize.manifest
)

target_link_libraries(HoverSize PRIVATE
  hoversize_core
  shcore
  user32
  gdi32
  advapi32
  d3d11
  dxgi
  d2d1
  dwrite
  dcomp
  dxguid
)

if(HOVERSIZE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(HOVERSIZE_BUILD_BENCHMARKS)
  add_subdirectory(bench)
endif()
