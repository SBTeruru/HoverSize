#include "core/path_util.hpp"

#include <catch2/catch_test_macros.hpp>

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
