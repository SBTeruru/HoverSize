#pragma once

#include <windows.h>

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

// 表示名に当たる項目の候補を探す。folders を順に見て、候補のある最初のフォルダーの候補をすべて返す。
// 候補は「フォルダー + 表示名」(フォルダーでもファイルでもよい) と、拡張子が隠れている場合の「表示名 + 拡張子 1 つ」のファイル
// (FindFilesByStem)。例: 「MultiMC」には MultiMC (フォルダー) と MultiMC.lnk (.lnk の拡張子は常に隠れる) の両方が当たる
std::vector<std::wstring> FindCandidates(const std::vector<std::wstring>& folders, const std::wstring& display_name);

// 候補から、カーソル下の項目を 1 つに決める。候補が 1 つならそれ。複数なら、
// 1. エクスプローラーでの表示名 (ShellDisplayName) が display_name と一致するものに絞る
// 2. それでも複数なら、type_name (エクスプローラーの「種類」列の値) と種類名 (ShellTypeName) が一致するものに絞る
// 1 つに決まらなければ nullopt (違う項目のサイズを出すよりは何も出さない)
std::optional<std::wstring> PickCandidate(std::span<const std::wstring> candidates, const std::wstring& display_name, const std::optional<std::wstring>& type_name);

// Windows 標準のホバー判定 (TrackMouseEvent の TME_HOVER) と同じく、pt が anchor を中心とする hover_size の矩形の中にあるか。
// 中にあるあいだの動きは「止まっている」とみなす (手ぶれやゆっくりした動きで待機をやり直さない)。
// hover_size は SPI_GETMOUSEHOVERWIDTH / HEIGHT (既定 4×4 ピクセル)。0 なら anchor と同じ位置のときだけ true
bool IsWithinHoverArea(POINT anchor, POINT pt, SIZE hover_size) noexcept;

// UIA の ItemStatus (例: 「項目 8 / 12」「Item 8 of 12」) から、ビュー内の通し番号 (0 から) を取り出す。
// グループで表示していても通し番号 (AutomationId はグループ内の番号になるので使わない)。
// 表示言語によって書式が違うので、整数がちょうど 2 つあるときだけ、小さいほう (位置。常に 位置 ≤ 総数) − 1 を返す
std::optional<int> ParseItemStatusIndex(std::wstring_view item_status);

// デスクトップに表示される項目の実体があるフォルダー (自分のデスクトップ、パブリックのデスクトップ)
std::vector<std::wstring> DesktopFolders();

} // namespace hoversize::core
