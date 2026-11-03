cmake_minimum_required(VERSION 3.25)

project(HoverSize VERSION 1.2.1 LANGUAGES CXX RC)

if(NOT MSVC OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "HoverSize は現在 MSVC (cl.exe) のみ対応しています")
endif()

option(HOVERSIZE_BUILD_TESTS "Catch2 による単体テストをビルドする" OFF)
option(HOVERSIZE_BUILD_BENCHMARKS "Google Benchmark による KPI 計測をビルドする" OFF)
option(HOVERSIZE_WARNINGS_AS_ERRORS "自前のコードの警告をエラーにする (CI 用。外部ライブラリには適用しない)" OFF)
option(HOVERSIZE_ENABLE_ASAN "AddressSanitizer (/fsanitize=address) でビルドする (外部ライブラリを含む全ターゲット)" OFF)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Release でも PDB を出す (Intel VTune Profiler の Hotspots 解析で、関数・行単位に結果を対応付けるため)。
# コンパイルは /Zi (CMP0141 の仕組みで指定し、PDB の出力先・/FS は CMake に任せる)、リンクは /DEBUG:FULL。
# /DEBUG を付けると既定で /OPT:REF と /OPT:ICF が無効になるので、Release の最適化を保つために明示する。
# /PDBALTPATH:%_PDB% で、exe に記録する PDB のパスをファイル名だけにする (配布する exe にビルド環境の絶対パスを残さない。
# デバッガーやプロファイラーは exe と同じフォルダー・シンボルパスから PDB を探す)
set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,Release,RelWithDebInfo>:ProgramDatabase>")
add_link_options(
  $<$<CONFIG:Release>:/DEBUG:FULL>
  $<$<CONFIG:Release>:/OPT:REF>
  $<$<CONFIG:Release>:/OPT:ICF>
  $<$<CONFIG:Release>:/PDBALTPATH:%_PDB%>
)

# C/C++ ランタイムを exe に静的リンクする (/MT、Debug は /MTd)。DLL 版 (/MD) だと MSVCP140.dll などの
# Visual C++ 再頒布可能パッケージが入っていない・古い PC で起動できない。exe は約 230 KB 増えるが、
# 待機中のプライベートメモリは変わらなかった (実測 4.93 MB → 4.85 MB)。
# ランタイムはオブジェクト間で揃っていないとリンクエラー (LNK2038) になるので、FetchContent より前に全ターゲットへ設定する
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(HOVERSIZE_ENABLE_ASAN)
  # STL のアノテーション (annotate_vector 等) はオブジェクト間で揃っていないとリンクエラー (LNK2038) になるので、
  # 外部ライブラリを含むすべてのターゲットを ASan でビルドする。FetchContent より前に設定する。
  # /RTC (ランタイムチェック) と /INCREMENTAL は ASan と併用できない
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/fsanitize=address>)
  add_link_options(/INCREMENTAL:NO)
  string(REPLACE "/RTC1" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
endif()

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

# リソースコンパイラ (.rc) には渡さない
target_compile_options(hoversize_options INTERFACE
  $<$<COMPILE_LANGUAGE:CXX>:/W4>
  $<$<COMPILE_LANGUAGE:CXX>:/permissive->
  $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
  $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>
  $<$<COMPILE_LANGUAGE:CXX>:/Zc:preprocessor>
  $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<BOOL:${HOVERSIZE_WARNINGS_AS_ERRORS}>>:/WX>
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

# 設定ファイル (config.json) の読み書き
FetchContent_Declare(
  nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
  SYSTEM
)
FetchContent_MakeAvailable(nlohmann_json)

# 走査・キャッシュ・パス取得 (アプリ本体・テスト・ベンチマークで共有する)
add_library(hoversize_core STATIC
  src/core/cache_manager.cpp
  src/core/disk_space.cpp
  src/core/file_info.cpp
  src/core/hover_surface.cpp
  src/core/nt_api.cpp
  src/core/path_fetcher.cpp
  src/core/scanner.cpp
  src/core/settings.cpp
  src/core/startup.cpp
  src/core/trace.cpp
  src/core/usn_monitor.cpp
)

target_include_directories(hoversize_core PUBLIC include)

target_link_libraries(hoversize_core PUBLIC
  hoversize_options
  ole32
  oleaut32
  uuid
  shell32
  advapi32
)

# moodycamel / nlohmann のヘッダーは .cpp の内部でだけ使う (公開ヘッダーには出さない)
target_link_libraries(hoversize_core PRIVATE concurrentqueue nlohmann_json::nlohmann_json)

add_executable(HoverSize WIN32
  src/main.cpp
  src/app.cpp
  src/ui/dcomp_overlay.cpp
  src/ui/gdi_overlay.cpp
  src/ui/overlay.cpp
  src/ui/overlay_style.cpp
  src/ui/tooltip_suppressor.cpp
  res/HoverSize.manifest
  res/HoverSize.rc
)

# バージョン番号は project(VERSION) から生成する (C++ のバージョン表示と .rc の VERSIONINFO で共有する)
configure_file(res/version.h.in ${CMAKE_CURRENT_BINARY_DIR}/generated/version.h @ONLY)
target_include_directories(HoverSize PRIVATE res ${CMAKE_CURRENT_BINARY_DIR}/generated)
# .rc は UTF-8 で書いている。リソースコンパイラは .rc が参照するアイコンやヘッダーの変更を検知しないので、依存関係を明示する
# (version.h を書かないと、バージョンを上げても exe の VERSIONINFO が古いままになる)
set_source_files_properties(res/HoverSize.rc PROPERTIES
  COMPILE_OPTIONS "/c65001"
  OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/res/HoverSize.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/resource.h;${CMAKE_CURRENT_BINARY_DIR}/generated/version.h"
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
  comctl32
)

if(HOVERSIZE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(HOVERSIZE_BUILD_BENCHMARKS)
  add_subdirectory(bench)
endif()
