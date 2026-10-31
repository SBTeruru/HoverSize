#include "core/hover_surface.hpp"

#include "file_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <string>
#include <vector>

using namespace hoversize::core;
using hoversize::testing::CreateSizedFile;
using hoversize::testing::TempDir;

namespace
{

// 先頭がカーソル下のウィンドウ、末尾がトップレベルウィンドウ (実際のウィンドウ構成を Spy++ / UIA で確かめたもの)
HoverSurface Classify(std::vector<std::wstring> classes)
{
  return ClassifySurface(classes);
}

} // namespace

TEST_CASE("ClassifySurface recognizes the Explorer file list", "[hover_surface]")
{
  CHECK(Classify({ L"DirectUIHWND", L"SHELLDLL_DefView", L"DUIViewWndClassName", L"ShellTabWindowClass", L"CabinetWClass" }) == HoverSurface::kExplorerFileList);
}

TEST_CASE("ClassifySurface recognizes the Explorer navigation pane", "[hover_surface]")
{
  CHECK(Classify({ L"SysTreeView32", L"NamespaceTreeControl", L"CtrlNotifySink", L"DirectUIHWND", L"DUIViewWndClassName", L"ShellTabWindowClass", L"CabinetWClass" }) == HoverSurface::kExplorerNavigationPane);
}

TEST_CASE("ClassifySurface recognizes the desktop", "[hover_surface]")
{
  // Windows 11 24H2 以降
  CHECK(Classify({ L"SysListView32", L"SHELLDLL_DefView", L"Progman" }) == HoverSurface::kDesktop);
  // それより前 (壁紙の切り替え等で WorkerW の下に移る)
  CHECK(Classify({ L"SysListView32", L"SHELLDLL_DefView", L"WorkerW" }) == HoverSurface::kDesktop);
}

TEST_CASE("ClassifySurface recognizes the common file dialog list", "[hover_surface]")
{
  CHECK(Classify({ L"DirectUIHWND", L"SHELLDLL_DefView", L"DUIViewWndClassName", L"DirectUIHWND", L"#32770" }) == HoverSurface::kFileDialog);
}

TEST_CASE("ClassifySurface ignores unsupported places", "[hover_surface]")
{
  // ダイアログのナビゲーションペイン (ツリーをアプリのプロセスが持っていて、外から項目を引けない)
  CHECK(Classify({ L"SysTreeView32", L"NamespaceTreeControl", L"CtrlNotifySink", L"DirectUIHWND", L"#32770" }) == HoverSurface::kNone);
  // エクスプローラーのアドレスバー
  CHECK(Classify({ L"ToolbarWindow32", L"Breadcrumb Parent", L"msctls_progress32", L"Address Band Root", L"CabinetWClass" }) == HoverSurface::kNone);
  // 他のアプリ
  CHECK(Classify({ L"Chrome_RenderWidgetHostHWND", L"Chrome_WidgetWin_1" }) == HoverSurface::kNone);
  // シェルのファイル一覧を埋め込んだ未知のウィンドウ
  CHECK(Classify({ L"DirectUIHWND", L"SHELLDLL_DefView", L"SomeAppWindow" }) == HoverSurface::kNone);
  CHECK(Classify({}) == HoverSurface::kNone);
}

TEST_CASE("ParseAddressBarText extracts the path regardless of the UI language", "[hover_surface]")
{
  CHECK(ParseAddressBarText(L"アドレス: C:\\Users\\sbter") == L"C:\\Users\\sbter");
  CHECK(ParseAddressBarText(L"Address: D:\\Work Folder") == L"D:\\Work Folder");
  CHECK(ParseAddressBarText(L"Address: \\\\server\\share") == L"\\\\server\\share");
  // 「PC」などはパスにならないが、ここではそのまま返す (呼び出し側がフォルダーとして存在するか確かめる)
  CHECK(ParseAddressBarText(L"アドレス: PC") == L"PC");
  CHECK_FALSE(ParseAddressBarText(L"C:\\Users").has_value());
  CHECK_FALSE(ParseAddressBarText(L"Address: ").has_value());
  CHECK_FALSE(ParseAddressBarText(L"").has_value());
}

TEST_CASE("ResolveInFolders searches every folder in order", "[hover_surface]")
{
  // 自分のデスクトップとパブリックのデスクトップを重ねて表示する場合を模す
  TempDir temp;
  const auto user = temp.path() / L"user";
  const auto shared = temp.path() / L"public";
  std::filesystem::create_directories(user / L"Projects");
  std::filesystem::create_directories(shared / L"Shared Folder");
  CreateSizedFile(user / L"report.txt", 1);
  CreateSizedFile(shared / L"report.txt", 1);
  CreateSizedFile(shared / L"manual.pdf", 1);
  const std::vector<std::wstring> folders{ user.wstring(), shared.wstring() };

  CHECK(ResolveInFolders(folders, L"Projects") == (user / L"Projects").wstring());
  CHECK(ResolveInFolders(folders, L"Shared Folder") == (shared / L"Shared Folder").wstring());
  // 両方にあれば先のフォルダーを優先する
  CHECK(ResolveInFolders(folders, L"report.txt") == (user / L"report.txt").wstring());
  // 拡張子を非表示にしている場合
  CHECK(ResolveInFolders(folders, L"manual") == (shared / L"manual.pdf").wstring());
  CHECK_FALSE(ResolveInFolders(folders, L"PC").has_value());
  CHECK_FALSE(ResolveInFolders({}, L"Projects").has_value());
}

TEST_CASE("DesktopFolders returns existing folders", "[hover_surface]")
{
  const auto folders = DesktopFolders();
  REQUIRE_FALSE(folders.empty());
  for (const auto& folder : folders)
  {
    CHECK(std::filesystem::is_directory(folder));
  }
}
