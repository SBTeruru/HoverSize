#include "core/path_util.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>

using namespace hoversize::core;

TEST_CASE("ToExtendedLengthPath converts to \\\\?\\ form", "[path_util]")
{
  CHECK(ToExtendedLengthPath(L"C:\\foo\\bar") == L"\\\\?\\C:\\foo\\bar");
  CHECK(ToExtendedLengthPath(L"C:\\") == L"\\\\?\\C:\\");
  CHECK(ToExtendedLengthPath(L"\\\\server\\share\\dir") == L"\\\\?\\UNC\\server\\share\\dir");
  // 変換済みのものはそのまま
  CHECK(ToExtendedLengthPath(L"\\\\?\\C:\\foo") == L"\\\\?\\C:\\foo");
}

TEST_CASE("JoinPath inserts a separator only when needed", "[path_util]")
{
  CHECK(JoinPath(L"C:\\foo", L"bar") == L"C:\\foo\\bar");
  CHECK(JoinPath(L"C:\\", L"bar") == L"C:\\bar");
  CHECK(JoinPath(L"", L"bar") == L"bar");
}

TEST_CASE("SamePath ignores case", "[path_util]")
{
  CHECK(SamePath(L"C:\\Users\\Foo", L"c:\\users\\FOO"));
  CHECK_FALSE(SamePath(L"C:\\Users\\Foo", L"C:\\Users\\Bar"));
  CHECK_FALSE(SamePath(L"C:\\Users\\Foo", L"C:\\Users\\Foo2"));
}

TEST_CASE("IsNetworkPath detects UNC paths", "[path_util]")
{
  CHECK(IsNetworkPath(L"\\\\server\\share\\dir"));
  // \\?\ 形式はローカルのパス
  CHECK_FALSE(IsNetworkPath(L"\\\\?\\C:\\Windows"));
  // システムドライブはネットワークドライブではない
  CHECK_FALSE(IsNetworkPath(L"C:\\Windows"));
  CHECK_FALSE(IsNetworkPath(L"relative\\path"));
}

TEST_CASE("SystemDirectoryPath points into System32", "[path_util]")
{
  std::array<wchar_t, MAX_PATH> system{};
  const UINT length = GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
  REQUIRE(length > 0);
  const std::wstring notepad = SystemDirectoryPath(L"notepad.exe");
  CHECK(notepad == std::wstring(system.data(), length) + L"\\notepad.exe");
  CHECK(std::filesystem::exists(notepad));
}
