#pragma once

// GDI / DirectComposition の両方の描画で共有する表示内容・配色・配置

#include "ui/overlay.hpp"

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace hoversize::ui
{

// 96 DPI 基準 (= DIP) の寸法
inline constexpr int kPaddingX = 12;
inline constexpr int kPaddingY = 8;
inline constexpr int kLineGap = 2;
inline constexpr int kCornerRadius = 8;
inline constexpr int kCursorOffset = 16; // カーソル位置から右下へのオフセット

struct Palette
{
  COLORREF background;
  COLORREF border;
  COLORREF text;
  COLORREF sub_text;
  COLORREF warning;
};

// Windows のアプリモード (ライト / ダーク) に合わせた配色
const Palette& CurrentPalette();

enum class LineStyle : uint8_t
{
  kTitle,
  kBody,
  kSub,
  kWarning,
};

struct OverlayLine
{
  std::wstring text;
  LineStyle style;
};

COLORREF LineColor(const Palette& palette, LineStyle style) noexcept;

// 表示する行 (タイトル・サイズ・子フォルダー・件数・状態)
std::vector<OverlayLine> BuildOverlayLines(const OverlayContent& content);

// 標準のツールチップと同じくカーソルの右下に置く。下に収まらなければカーソルの上に置き、作業領域からはみ出さないよう調整する。
// offset はカーソルからの距離 (物理ピクセル)。戻り値は左上の座標
POINT PlaceOverlay(POINT cursor, SIZE size, int offset, const RECT& work_area) noexcept;

} // namespace hoversize::ui
