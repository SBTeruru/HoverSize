#pragma once

#include "core/scanner.hpp"

#include <windows.h>

#include <string>

namespace hoversize::ui
{

struct OverlayContent
{
  std::wstring title;
  core::ScanResult stats;
  bool scanning = false;
};

// クリックを透過する枠なしツールチップ (Phase 1: GDI + UpdateLayeredWindow)。
// 内容が変わったときだけ描画する。
class OverlayWindow
{
public:
  OverlayWindow() = default;
  ~OverlayWindow();

  OverlayWindow(const OverlayWindow&) = delete;
  OverlayWindow& operator=(const OverlayWindow&) = delete;

  bool Create(HINSTANCE instance);

  // cursor を基準に表示位置を決めて表示する
  void Show(const OverlayContent& content, POINT cursor);
  // 表示位置の基準を保ったまま内容だけ更新する
  void Update(const OverlayContent& content);
  void Hide();

  bool IsVisible() const noexcept
  {
    return visible_;
  }

private:
  void Render();
  void EnsureFonts(UINT dpi);
  void ReleaseFonts();

  HWND hwnd_ = nullptr;
  POINT anchor_{};
  OverlayContent content_;
  bool visible_ = false;

  // DPI が変わったときだけ作り直す
  UINT font_dpi_ = 0;
  HFONT title_font_ = nullptr;
  HFONT body_font_ = nullptr;
};

} // namespace hoversize::ui
