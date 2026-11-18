#pragma once

#include <string_view>

#include "render/win_renderer.hpp"

namespace dr::win {

// ui.f[1] uses its original three palettes. The color chooses the nearest
// UI role (light, gold, green) and is also used for missing-glyph fallback.
SIZE measure_game_text(
    HDC hdc, const FrameState& frame, std::wstring_view text,
    int max_width, int scale = 1, UINT format = DT_SINGLELINE);
void draw_game_text(
    HDC hdc, const FrameState& frame, const RECT& rect, std::wstring_view text,
    COLORREF color, int scale = 1,
    UINT format = DT_CENTER | DT_VCENTER | DT_SINGLELINE);

}  // namespace dr::win
