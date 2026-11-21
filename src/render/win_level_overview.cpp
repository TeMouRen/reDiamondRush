#include "render/win_board.hpp"

namespace dr::win {

void draw_level_overview(HDC hdc, const RECT& client, const FrameState& frame) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0 || !frame.active_level ||
        frame.active_level->width == 0 || frame.active_level->height == 0) {
        return;
    }

    const auto& level = *frame.active_level;
    constexpr int tile = render::GameBoardView::kTileSize;
    const int map_width = level.width * tile;
    const int map_height = level.height * tile;
    const bool fit_width = static_cast<std::int64_t>(width) * map_height <=
        static_cast<std::int64_t>(height) * map_width;
    const int draw_width = fit_width ? width : std::max(1, MulDiv(height, map_width, map_height));
    const int draw_height = fit_width ? std::max(1, MulDiv(width, map_height, map_width)) : height;
    const int left = client.left + (width - draw_width) / 2;
    const int top = client.top + (height - draw_height) / 2;

    const render::GameBoardView view{
        RECT{0, 0, map_width, map_height},
        level.width, level.height,
        frame.menu.player_x * tile, frame.menu.player_y * tile,
        0, 0};
    BoardPainter board(frame, view);
    board.draw_terrain();
    board.draw_bosses();
    board.draw_objects();
    board.draw_lit_seal();
    board.draw_water(false);
    board.draw_ice_beams();
    board.draw_foreground();

    const int old_mode = SetStretchBltMode(hdc, COLORONCOLOR);
    board.image().draw(hdc, left, top, draw_width, draw_height);
    SetStretchBltMode(hdc, old_mode);

    const int x = left + std::clamp(
        MulDiv(view.player_world_x + tile / 2, draw_width, map_width), 0, draw_width - 1);
    const int y = top + std::clamp(
        MulDiv(view.player_world_y + tile / 2, draw_height, map_height), 0, draw_height - 1);
    const auto old_pen = SelectObject(hdc, GetStockObject(NULL_PEN));
    const auto old_brush = SelectObject(hdc, GetStockObject(DC_BRUSH));
    const auto old_color = GetDCBrushColor(hdc);
    const auto diamond = [&](int radius, COLORREF color) {
        const POINT points[]{{x, y - radius}, {x + radius, y}, {x, y + radius}, {x - radius, y}};
        SetDCBrushColor(hdc, color);
        Polygon(hdc, points, 4);
    };
    diamond(8, RGB(0, 0, 0));
    diamond(5, RGB(66, 255, 211));
    SetDCBrushColor(hdc, old_color);
    SelectObject(hdc, old_brush);
    SelectObject(hdc, old_pen);
}

} // namespace dr::win
