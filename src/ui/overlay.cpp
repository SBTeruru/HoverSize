#include "ui/overlay.hpp"

#include "overlay_factories.hpp"

namespace hoversize::ui
{

std::unique_ptr<Overlay> CreateOverlay(HINSTANCE instance, OverlayRenderer renderer)
{
  switch (renderer)
  {
  case OverlayRenderer::kGdi:
    return CreateGdiOverlay(instance);
  case OverlayRenderer::kDirectComposition:
    return CreateDCompOverlay(instance);
  default:
    // リモートデスクトップ等で D3D デバイスを作れない環境では GDI にフォールバックする
    if (auto overlay = CreateDCompOverlay(instance))
    {
      return overlay;
    }
    return CreateGdiOverlay(instance);
  }
}

} // namespace hoversize::ui
