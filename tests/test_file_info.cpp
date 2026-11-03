#include "core/file_info.hpp"

#include "file_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

using namespace hoversize::core;
using hoversize::testing::CreateJunction;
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

TEST_CASE("FindFilesByStem finds files shown without their extension", "[file_info]")
{
  TempDir temp;
  const auto& dir = temp.path();
  CreateSizedFile(dir / L"note.txt", 1);
  CreateSizedFile(dir / L"archive.tar.gz", 1);
  CreateSizedFile(dir / L"twin.md", 1);
  CreateSizedFile(dir / L"twin.txt", 1);
  std::filesystem::create_directory(dir / L"folder.d");
  const auto find = [&](const wchar_t* stem)
  {
    auto files = FindFilesByStem(dir.wstring(), stem);
    std::ranges::sort(files);
    return files;
  };

  CHECK(find(L"note") == std::vector<std::wstring>{ (dir / L"note.txt").wstring() });
  CHECK(find(L"NOTE") == std::vector<std::wstring>{ (dir / L"note.txt").wstring() });
  // 隠れるのは最後の拡張子だけ
  CHECK(find(L"archive.tar") == std::vector<std::wstring>{ (dir / L"archive.tar.gz").wstring() });
  CHECK(find(L"archive").empty());
  // 同じ表示名のファイルはすべて返す (どれにするかは呼び出し側で決める)
  CHECK(find(L"twin") == std::vector<std::wstring>{ (dir / L"twin.md").wstring(), (dir / L"twin.txt").wstring() });
  // フォルダーは対象外
  CHECK(find(L"folder").empty());
  CHECK(find(L"missing").empty());
}

TEST_CASE("ShellTypeName tells folders and shortcuts apart", "[file_info]")
{
  TempDir temp;
  const auto& dir = temp.path();
  std::filesystem::create_directory(dir / L"MultiMC");
  CreateSizedFile(dir / L"MultiMC.lnk", 1);
  CreateSizedFile(dir / L"note.txt", 1);

  // 種類名は表示言語で変わる (「ファイル フォルダー」「File folder」) ので、空でないことと互いに違うことだけを確かめる
  const std::wstring folder = ShellTypeName((dir / L"MultiMC").wstring());
  const std::wstring shortcut = ShellTypeName((dir / L"MultiMC.lnk").wstring());
  const std::wstring text = ShellTypeName((dir / L"note.txt").wstring());
  CHECK_FALSE(folder.empty());
  CHECK_FALSE(shortcut.empty());
  CHECK_FALSE(text.empty());
  CHECK(folder != shortcut);
  CHECK(shortcut != text);
  CHECK(ShellTypeName((dir / L"missing.txt").wstring()).empty());
}

TEST_CASE("IsFolderLink detects junctions and directory symbolic links", "[file_info]")
{
  TempDir temp;
  const auto target = temp.path() / L"target";
  std::filesystem::create_directory(target);
  CreateSizedFile(target / L"file.bin", 1);
  CreateJunction(temp.path() / L"junction", target);
  CreateSizedFile(temp.path() / L"file.txt", 1);

  CHECK(IsFolderLink((temp.path() / L"junction").wstring()));
  CHECK_FALSE(IsFolderLink(target.wstring()));
  CHECK_FALSE(IsFolderLink((temp.path() / L"file.txt").wstring()));
  CHECK_FALSE(IsFolderLink((temp.path() / L"missing").wstring()));
  // ショートカット (.lnk) はリパースポイントではない
  CreateSizedFile(temp.path() / L"target.lnk", 1);
  CHECK_FALSE(IsFolderLink((temp.path() / L"target.lnk").wstring()));

  // ディレクトリのシンボリックリンクは、開発者モードでないと作れない (作れたときだけ確かめる)
  const auto symlink = temp.path() / L"symlink";
  if (CreateSymbolicLinkW(symlink.c_str(), target.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE))
  {
    CHECK(IsFolderLink(symlink.wstring()));
  }
}

TEST_CASE("ShellDisplayName always hides the extension of a shortcut", "[file_info]")
{
  TempDir temp;
  CreateSizedFile(temp.path() / L"MultiMC.lnk", 1);
  // .lnk は拡張子の表示設定にかかわらず拡張子を隠す (NeverShowExt)
  CHECK(ShellDisplayName((temp.path() / L"MultiMC.lnk").wstring()) == L"MultiMC");
}
