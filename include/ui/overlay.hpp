#pragma once

#include "core/scanner.hpp"

#include <windows.h>

#include <memory>
#include <string>

namespace hoversize::ui
{

struct OverlayContent
{
  std::wstring title;
  core::ScanResult stats;
  bool scanning = false;
};

// クリックを透過する枠なしツールチップ。内容が変わったときだけ描画する
class Overlay
{
public:
  virtual ~Overlay() = default;

  // cursor を基準に表示位置を決めて表示する
  virtual void Show(const OverlayContent& content, POINT cursor) = 0;
  // 表示位置の基準を保ったまま内容だけ更新する
  virtual void Update(const OverlayContent& content) = 0;
  virtual void Hide() = 0;
  virtual bool IsVisible() const noexcept = 0;
};

enum class OverlayRenderer
{
  kAuto, // DirectComposition を試し、使えなければ GDI
  kDirectComposition,
  kGdi,
};

// 失敗したら nullptr
std::unique_ptr<Overlay> CreateOverlay(HINSTANCE instance, OverlayRenderer renderer);

} // namespace hoversize::ui
