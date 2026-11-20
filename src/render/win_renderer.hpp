#pragma once

#include <cstddef>
#include <optional>
#include <string>

#include <windows.h>

#include "render/frame_state.hpp"

namespace dr::win::render {

struct CanvasViewport final {
    static constexpr int kWidth = 240;
    static constexpr int kHeight = 320;
    RECT bounds{};
};

[[nodiscard]] CanvasViewport game_canvas_viewport(const RECT& client);
[[nodiscard]] std::optional<POINT> canvas_point(const RECT& client, POINT physical);

struct GameBoardView final {
    static constexpr int kTileSize = 24;
    RECT board{};
    int visible_columns = 0;
    int visible_rows = 0;
    int player_world_x = 0;
    int player_world_y = 0;
    int camera_pixel_x = 0;
    int camera_pixel_y = 0;
};

[[nodiscard]] std::optional<GameBoardView> game_board_view(
    const RECT& client, const FrameState& frame);

#ifdef _DEBUG
[[nodiscard]] RECT debug_teleport_toggle_bounds(const RECT& client);
#endif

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
    const AssetBrowserView& browser,
    bool native_capture = false);

}  // namespace dr::win::render
