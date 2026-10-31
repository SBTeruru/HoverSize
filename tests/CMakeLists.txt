FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG        v3.16.0
  SYSTEM
)
FetchContent_MakeAvailable(Catch2)

include(Catch)

add_executable(hoversize_tests
  test_cache_manager.cpp
  test_file_info.cpp
  test_hover_surface.cpp
  test_path_util.cpp
  test_scanner.cpp
  test_settings.cpp
  test_startup.cpp
  test_usn_monitor.cpp
)

target_link_libraries(hoversize_tests PRIVATE
  hoversize_core
  Catch2::Catch2WithMain
)

catch_discover_tests(hoversize_tests)
