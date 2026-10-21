#pragma once

#include <cstddef>
#include <string>

#include <windows.h>

#include "render/frame_state.hpp"

namespace dr::win::render {

struct AssetBrowserView final {
    bool active = false;
    bool compositions = false;
    std::size_t pack_index = 0;
    std::size_t entry_index = 0;
    std::size_t palette_index = 0;
    std::size_t item_index = 0;
};

[[nodiscard]] std::wstring asset_browser_title(
    const FrameState& frame,
    const AssetBrowserView& browser);

void paint_frame(
    HDC hdc,
    const RECT& client,
    HFONT ui_font,
    const FrameState& frame,
    const AssetBrowserView& browser);

}  // namespace dr::win::render
