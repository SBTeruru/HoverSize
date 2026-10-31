cmake_minimum_required(VERSION 3.25)

project(HoverSize VERSION 0.1.0 LANGUAGES CXX)

if(NOT MSVC OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  message(FATAL_ERROR "HoverSize は現在 MSVC (cl.exe) のみ対応しています")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_executable(HoverSize WIN32
  src/main.cpp
  src/app.cpp
  src/core/cache_manager.cpp
  src/core/path_fetcher.cpp
  src/core/scanner.cpp
  src/ui/overlay_window.cpp
  src/ui/tooltip_suppressor.cpp
  res/HoverSize.manifest
)

target_include_directories(HoverSize PRIVATE include)

target_compile_definitions(HoverSize PRIVATE
  UNICODE
  _UNICODE
  # WIN32_LEAN_AND_MEAN は exdisp.h (IShellWindows) が依存する OLE ヘッダーを除外してしまうため定義しない
  NOMINMAX
  # Windows 10 1709 (NtQueryDirectoryFileEx の最小バージョン) 以降
  _WIN32_WINNT=0x0A00
  WINVER=0x0A00
  NTDDI_VERSION=0x0A000004
)

target_compile_options(HoverSize PRIVATE
  /W4
  /permissive-
  /utf-8
  /Zc:__cplusplus
  /Zc:preprocessor
)

target_link_libraries(HoverSize PRIVATE
  ole32
  oleaut32
  uuid
  shell32
  shcore
  user32
  gdi32
  advapi32
)
