#include "core/hover_surface.hpp"

#include "core/file_info.hpp"
#include "file_tree.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <optional>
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

TEST_CASE("FindCandidates searches every folder in order", "[hover_surface]")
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
  using Paths = std::vector<std::wstring>;

  CHECK(FindCandidates(folders, L"Projects") == Paths{ (user / L"Projects").wstring() });
  CHECK(FindCandidates(folders, L"Shared Folder") == Paths{ (shared / L"Shared Folder").wstring() });
  // 両方にあれば先のフォルダーを優先する
  CHECK(FindCandidates(folders, L"report.txt") == Paths{ (user / L"report.txt").wstring() });
  // 拡張子を非表示にしている場合
  CHECK(FindCandidates(folders, L"manual") == Paths{ (shared / L"manual.pdf").wstring() });
  CHECK(FindCandidates(folders, L"PC").empty());
  CHECK(FindCandidates({}, L"Projects").empty());
}

TEST_CASE("A folder and a shortcut with the same display name are told apart", "[hover_surface]")
{
  // C:\Users\...\minecraft に MultiMC (フォルダー) と MultiMC.lnk が並んでいた実例。
  // .lnk の拡張子は常に隠れるので、エクスプローラーではどちらも「MultiMC」と表示される
  TempDir temp;
  const auto folder = temp.path() / L"MultiMC";
  const auto shortcut = temp.path() / L"MultiMC.lnk";
  std::filesystem::create_directory(folder);
  CreateSizedFile(shortcut, 1);

  auto candidates = FindCandidates({ temp.path().wstring() }, L"MultiMC");
  std::ranges::sort(candidates);
  REQUIRE(candidates == std::vector<std::wstring>{ folder.wstring(), shortcut.wstring() });

  // 「種類」列の値 (詳細表示) で決める。値は表示言語で変わるので、同じ方法で求めた種類名を渡す
  CHECK(PickCandidate(candidates, L"MultiMC", ShellTypeName(shortcut.wstring())) == shortcut.wstring());
  CHECK(PickCandidate(candidates, L"MultiMC", ShellTypeName(folder.wstring())) == folder.wstring());
  // 「種類」列が無い (アイコン表示・デスクトップ) か、どの候補とも合わなければ、何も出さない (以前はフォルダーのサイズを出していた)
  CHECK_FALSE(PickCandidate(candidates, L"MultiMC", std::nullopt).has_value());
  CHECK_FALSE(PickCandidate(candidates, L"MultiMC", L"no such type").has_value());
}

TEST_CASE("PickCandidate uses the shown name, then the type", "[hover_surface]")
{
  TempDir temp;
  const auto md = temp.path() / L"twin.md";
  const auto txt = temp.path() / L"twin.txt";
  CreateSizedFile(md, 1);
  CreateSizedFile(txt, 1);
  const std::vector<std::wstring> twins{ md.wstring(), txt.wstring() };

  // 候補が 1 つなら確かめずにそれ
  CHECK(PickCandidate(std::vector<std::wstring>{ md.wstring() }, L"anything", std::nullopt) == md.wstring());
  CHECK_FALSE(PickCandidate({}, L"twin", std::nullopt).has_value());

  // 拡張子を表示する設定かどうかで表示名が変わるので、エクスプローラーでの表示名を使う
  const std::wstring shown = ShellDisplayName(md.wstring());
  if (shown == L"twin.md")
  {
    // 拡張子を表示している: 表示名だけで決まる
    CHECK(PickCandidate(twins, L"twin.md", std::nullopt) == md.wstring());
  }
  else
  {
    // 拡張子を隠している: どちらも「twin」なので、種類で決める
    REQUIRE(shown == L"twin");
    REQUIRE(ShellTypeName(md.wstring()) != ShellTypeName(txt.wstring()));
    CHECK(PickCandidate(twins, L"twin", ShellTypeName(txt.wstring())) == txt.wstring());
    CHECK_FALSE(PickCandidate(twins, L"twin", std::nullopt).has_value());
  }
}

TEST_CASE("ParseViewIndex reads the item number of the Explorer file list", "[hover_surface]")
{
  CHECK(ParseViewIndex(L"0") == 0);
  CHECK(ParseViewIndex(L"6") == 6);
  CHECK(ParseViewIndex(L"123456789") == 123456789);
  CHECK_FALSE(ParseViewIndex(L"").has_value());
  CHECK_FALSE(ParseViewIndex(L"-1").has_value());
  CHECK_FALSE(ParseViewIndex(L"ListViewItem-3").has_value());
  CHECK_FALSE(ParseViewIndex(L"System.ItemNameDisplay").has_value());
  // int に収まらない桁数
  CHECK_FALSE(ParseViewIndex(L"9999999999").has_value());
}

TEST_CASE("ParseItemStatusIndex reads the position regardless of the UI language", "[hover_surface]")
{
  // 実機 (日本語版) の値。グループ表示でも通し番号
  CHECK(ParseItemStatusIndex(L"項目 8 / 12", 12) == 7);
  CHECK(ParseItemStatusIndex(L"項目 1 / 12", 12) == 0);
  CHECK(ParseItemStatusIndex(L"項目 12 / 12", 12) == 11);
  // 英語版などの書式 (総数が先に来ても、総数と一致しない方を位置とする)
  CHECK(ParseItemStatusIndex(L"Item 8 of 12", 12) == 7);
  CHECK(ParseItemStatusIndex(L"12 of 8", 12) == 7);
  // 数字の数が合わない・総数と一致しない・範囲外
  CHECK_FALSE(ParseItemStatusIndex(L"項目 8", 12).has_value());
  CHECK_FALSE(ParseItemStatusIndex(L"項目 8 / 12 (3)", 12).has_value());
  CHECK_FALSE(ParseItemStatusIndex(L"項目 8 / 13", 12).has_value());
  CHECK_FALSE(ParseItemStatusIndex(L"項目 0 / 12", 12).has_value());
  CHECK_FALSE(ParseItemStatusIndex(L"", 12).has_value());
  CHECK_FALSE(ParseItemStatusIndex(L"項目 8 / 12", 0).has_value());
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
