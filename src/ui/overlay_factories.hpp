#pragma once

// 描画方式ごとの Overlay の生成 (ui 内部専用)

#include "ui/overlay.hpp"

namespace hoversize::ui
{

// 失敗したら nullptr
std::unique_ptr<Overlay> CreateGdiOverlay(HINSTANCE instance);
std::unique_ptr<Overlay> CreateDCompOverlay(HINSTANCE instance);

} // namespace hoversize::ui
