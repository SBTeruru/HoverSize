#include "core/file_info.hpp"

#include "file_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>

using namespace hoversize::core;
using hoversize::testing::CreateSizedFile;
using hoversize::testing::TempDir;

TEST_CASE("QueryFileInfo returns size, allocation, time and type", "[file_info]")
{
  TempDir temp;
  const auto path = temp.path() / L"report.txt";
  CreateSizedFile(path, 10000);

  const auto result = QueryFileInfo(path.wstring());
  const FileInfo& info = hoversize::testing::Unwrap(result);
  CHECK(info.size == 10000);
  // MFT に収まらない大きさなので、割り当てサイズは論理サイズ以上になる
  CHECK(info.allocated_bytes >= info.size);
  CHECK(info.extension == L".txt");
  CHECK_FALSE(info.type_name.empty());

  // 更新日時はファイルシステムの値と一致する
  WIN32_FILE_ATTRIBUTE_DATA data{};
  REQUIRE(GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data));
  CHECK(info.last_write_time.dwLowDateTime == data.ftLastWriteTime.dwLowDateTime);
  CHECK(info.last_write_time.dwHighDateTime == data.ftLastWriteTime.dwHighDateTime);
}

TEST_CASE("QueryFileInfo handles a file without an extension", "[file_info]")
{
  TempDir temp;
  const auto path = temp.path() / L"README";
  CreateSizedFile(path, 0);

  const auto result = QueryFileInfo(path.wstring());
  const FileInfo& info = hoversize::testing::Unwrap(result);
  CHECK(info.size == 0);
  CHECK(info.extension.empty());
}

TEST_CASE("QueryFileInfo ignores dots in folder names", "[file_info]")
{
  TempDir temp;
  const auto dir = temp.path() / L"v1.2";
  std::filesystem::create_directory(dir);
  CreateSizedFile(dir / L"Makefile", 1);

  const auto result = QueryFileInfo((dir / L"Makefile").wstring());
  const FileInfo& info = hoversize::testing::Unwrap(result);
  CHECK(info.extension.empty());
}

TEST_CASE("QueryFileInfo rejects folders and missing files", "[file_info]")
{
  TempDir temp;
  CHECK_FALSE(QueryFileInfo(temp.path().wstring()).has_value());
  CHECK_FALSE(QueryFileInfo((temp.path() / L"missing.txt").wstring()).has_value());
}

TEST_CASE("FindFileByStem resolves a name shown without its extension", "[file_info]")
{
  TempDir temp;
  const auto& dir = temp.path();
  CreateSizedFile(dir / L"note.txt", 1);
  CreateSizedFile(dir / L"archive.tar.gz", 1);
  CreateSizedFile(dir / L"twin.md", 1);
  CreateSizedFile(dir / L"twin.txt", 1);
  std::filesystem::create_directory(dir / L"folder.d");

  CHECK(FindFileByStem(dir.wstring(), L"note") == (dir / L"note.txt").wstring());
  CHECK(FindFileByStem(dir.wstring(), L"NOTE") == (dir / L"note.txt").wstring());
  // 隠れるのは最後の拡張子だけ
  CHECK(FindFileByStem(dir.wstring(), L"archive.tar") == (dir / L"archive.tar.gz").wstring());
  CHECK_FALSE(FindFileByStem(dir.wstring(), L"archive").has_value());
  // 同じ表示名のファイルが複数あるときは決められない
  CHECK_FALSE(FindFileByStem(dir.wstring(), L"twin").has_value());
  // フォルダーは対象外
  CHECK_FALSE(FindFileByStem(dir.wstring(), L"folder").has_value());
  CHECK_FALSE(FindFileByStem(dir.wstring(), L"missing").has_value());
}
