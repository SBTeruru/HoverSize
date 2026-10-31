#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hoversize::core
{

// カーソル下のウィンドウがどの場所か
enum class HoverSurface : uint8_t
{
  kNone, // 対象外
  kExplorerFileList, // エクスプローラーのファイル一覧
  kExplorerNavigationPane, // エクスプローラーのナビゲーションペイン (左側のツリー)
  kDesktop, // デスクトップのアイコン
  kFileDialog, // ファイルを開く / 保存ダイアログのファイル一覧
};

// window_classes: WindowFromPoint のウィンドウから GetParent で辿ったウィンドウクラス名。
// 先頭がカーソル下のウィンドウ、末尾がトップレベルウィンドウ (GA_ROOT)
HoverSurface ClassifySurface(std::span<const std::wstring> window_classes);

// ダイアログのアドレスバーのテキスト (例: 「アドレス: C:\Users」「Address: C:\Users」) からパスを取り出す。
// ラベルは表示言語によって違うので、最初の「: 」より後をパスとして扱う。区切りが無い・パスが空なら nullopt
std::optional<std::wstring> ParseAddressBarText(std::wstring_view text);

// 表示名から実際のパスを探す。folders を順に見て、「フォルダー + 表示名」が存在すればそれを返す。
// どこにも無ければ、拡張子を非表示にしている場合として「表示名 + 拡張子 1 つ」を探す (FindFileByStem)
std::optional<std::wstring> ResolveInFolders(const std::vector<std::wstring>& folders, const std::wstring& display_name);

// デスクトップに表示される項目の実体があるフォルダー (自分のデスクトップ、パブリックのデスクトップ)
std::vector<std::wstring> DesktopFolders();

} // namespace hoversize::core
