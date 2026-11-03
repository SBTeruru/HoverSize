#include "core/disk_space.hpp"

#include "core/path_util.hpp"
#include "file_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <optional>
#include <string>

using namespace hoversize::core;
using hoversize::testing::TempDir;
using hoversize::testing::Unwrap;

namespace
{

// 割り当てられていないドライブ文字のルート (例: 「Q:\」)。すべて使われていれば nullopt
std::optional<std::wstring> UnusedDriveRoot()
{
  const DWORD drives = GetLogicalDrives();
  for (wchar_t letter = L'Z'; letter >= L'D'; --letter)
  {
    if (!(drives & (1u << (letter - L'A'))))
    {
      return std::wstring{ letter, L':', L'\\' };
    }
  }
  return std::nullopt;
}

} // namespace

TEST_CASE("VolumeRootOf returns the root of the drive", "[disk_space]")
{
  TempDir temp;
  std::filesystem::create_directories(temp.path() / L"a" / L"b");
  const std::wstring drive_root{ temp.path().wstring()[0], L':', L'\\' };

  CHECK(SameDirectory(Unwrap(VolumeRootOf((temp.path() / L"a" / L"b").wstring())), drive_root));
  // 末尾は必ず「\」
  CHECK(Unwrap(VolumeRootOf(drive_root)).back() == L'\\');
  CHECK(SameDirectory(Unwrap(VolumeRootOf(drive_root)), drive_root));
  CHECK(SameDirectory(Unwrap(VolumeRootOf(drive_root.substr(0, 2))), drive_root));
}

TEST_CASE("QueryVolumeUsage returns consistent numbers", "[disk_space]")
{
  TempDir temp;
  const std::wstring root = Unwrap(VolumeRootOf(temp.path().wstring()));
  const VolumeUsage usage = Unwrap(QueryVolumeUsage(root));
  CHECK(usage.total_bytes > 0);
  CHECK(usage.used_bytes > 0); // テスト用の一時フォルダーがあるので 0 ではない
  CHECK(usage.free_bytes <= usage.total_bytes);
  CHECK(usage.used_bytes + usage.free_bytes == usage.total_bytes);
}

TEST_CASE("QueryVolumeUsage fails for a drive that does not exist", "[disk_space]")
{
  const auto unused = UnusedDriveRoot();
  if (!unused)
  {
    SKIP("every drive letter is in use");
  }
  CHECK_FALSE(QueryVolumeUsage(Unwrap(unused)).has_value());
}
