#include "render/win_render_private.hpp"

#include "render/win_board.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace dr::win {

namespace {

bool show_pause_menu(const FrameState& frame) {
    return frame.menu.screen == ScreenState::Pause ||
        (frame.menu.screen == ScreenState::Confirm &&
         frame.menu.return_screen == ScreenState::Pause);
}

void paint_board_notice(HDC hdc, SoftwareSurface& canvas, const FrameState& frame,
    const RECT& board, const std::wstring& message, int center_x, int anchor_y,
    GameTextStyle style = GameTextStyle::Normal) {
    const int max_text_width = board.right - board.left - 10;
    const auto size = measure_game_text(hdc, frame, message, max_text_width, 1, DT_SINGLELINE, style);
    if (size.cx <= 0 || size.cy <= 0) {
        return;
    }

    // Checkpoint notices are bottom anchored; entry titles use board coordinates.
    const int text_width = std::min(static_cast<int>(size.cx), max_text_width);
    const int panel_left = center_x - (text_width >> 1) - 5;
    const int panel_top = anchor_y < 0 ? board.bottom - size.cy - 15 : board.top + anchor_y - 5;
    // MIDP draws the right and bottom edges inclusively; GDI excludes them.
    const int width = text_width + 11;
    const int height = size.cy + 11;

    // Paint into a small bitmap so the HUD, story and pause menu can layer over it.
    const HDC notice_dc = CreateCompatibleDC(hdc);
    if (notice_dc == nullptr) {
        return;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    const HBITMAP bitmap = CreateDIBSection(notice_dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap != nullptr && bits != nullptr) {
        if (const auto old_bitmap = SelectObject(notice_dc, bitmap)) {
            constexpr std::uint32_t transparent = 0x00FF00FFu;
            auto* pixels = static_cast<std::uint32_t*>(bits);
            const auto pixel_count = static_cast<std::size_t>(width) * height;
            std::fill_n(pixels, pixel_count, transparent);
            SelectObject(notice_dc, GetStockObject(DC_BRUSH));
            SelectObject(notice_dc, GetStockObject(DC_PEN));
            SetDCBrushColor(notice_dc, RGB(0x0C, 0x2F, 0x39));
            SetDCPenColor(notice_dc, RGB(0xCE, 0x9B, 0x00));
            RoundRect(notice_dc, 0, 0, width, height, 10, 10);
            draw_game_text(notice_dc, frame, RECT{5, 3, width - 5, height - 5},
                message, RGB(255, 255, 255), 1, DT_CENTER | DT_SINGLELINE, style);
            GdiFlush();

            DecodedImage notice{static_cast<std::uint16_t>(width),
                static_cast<std::uint16_t>(height), std::vector<std::uint32_t>(pixel_count)};
            std::transform(pixels, pixels + pixel_count, notice.argb.begin(),
                [transparent](std::uint32_t pixel) {
                    return (pixel & 0x00FFFFFFu) == transparent ? 0u : pixel | 0xFF000000u;
                });
            SelectObject(notice_dc, old_bitmap);
            canvas.blit_clipped(notice, panel_left, panel_top, board.left, board.top,
                board.right - board.left, board.bottom - board.top);
        }
    }
    if (bitmap != nullptr) {
        DeleteObject(bitmap);
    }
    DeleteDC(notice_dc);
}

std::size_t compass_heading(int dx, int dy) {
    if (dy == 0) {
        return dx < 0 ? 12u : 4u;
    }
    const auto horizontal = std::abs(dx);
    const auto vertical = std::abs(dy);
    // Preserve the side of the target even when its minor offset is only one tile.
    int from_vertical = 0;
    if (horizontal != 0) {
        if (horizontal == vertical) {
            from_vertical = 2;
        } else {
            from_vertical = horizontal < vertical ? 1 : 3;
        }
    }
    const auto clockwise = dy > 0 ? 8 - from_vertical : from_vertical;
    return static_cast<std::size_t>((dx < 0 ? 16 - clockwise : clockwise) % 16);
}

struct PauseMenuLayout final {
    static constexpr int width = render::CanvasViewport::kWidth;
    int row_step = 15;

    PauseMenuLayout(HDC hdc, const FrameState& frame) {
        if (frame.menu.screen == ScreenState::Confirm) {
            rows = {localized(frame, 24), localized(frame, 25)};
            prompt = frame.menu.confirmation_action == ConfirmationAction::ExitGame
                ? localized(frame, 23)
                : localized(frame, 2);
        } else {
            rows = {localized(frame, 50), localized(frame, 49),
                localized(frame, 18), localized(frame, 28),
                localized(frame, 36), localized(frame, 22)};
        }
        if (uses_chinese_font(frame)) {
            row_step = static_cast<int>(measure_game_text(hdc, frame, rows.front(), width,
                1, DT_SINGLELINE, GameTextStyle::MenuMedium).cy) + 1;
        }
        band_height = static_cast<int>(rows.size()) * row_step + 5;
        top = render::CanvasViewport::kHeight / 2 - band_height / 2;
    }

    int row_top(std::size_t row) const {
        return top + static_cast<int>(row) * row_step;
    }

    std::vector<std::wstring> rows;
    std::wstring prompt;
    int top = 0;
    int band_height = 0;
};

void paint_pause_menu(HDC hdc, SoftwareSurface& surface, const FrameState& frame,
                      const PauseMenuLayout& menu, bool show_back = true) {
    constexpr int width = PauseMenuLayout::width;
    constexpr int center = width / 2;
    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    const auto bottom = menu.top + menu.band_height;

    // Original in-game menus mask only the middle of the paused map.
    surface.fill(0, menu.top - 3, width, menu.band_height + 3, 0xFF000000u);
    surface.fill(0, menu.top - 2, width, 1, 0xFFFFFFFFu);

    for (std::size_t row = 0; row < menu.rows.size(); ++row) {
        const bool selected = row == frame.menu.selected_item;
        const bool disabled = frame.menu.screen == ScreenState::Pause &&
            frame.menu.story_prologue && row == 3;
        const auto y = menu.row_top(row);
        if (selected || disabled) {
            surface.fill(0, y + (selected ? 0 : 1), width,
                menu.row_step + (selected ? 1 : -1),
                disabled ? (selected ? 0xFF666666u : 0xFFCCCCCCu) : 0xFFCE9B00u);
        }
        if (selected) {
            const auto label_width = std::min(210L, measure_game_text(
                hdc, frame, menu.rows[row], width, 1, DT_SINGLELINE, GameTextStyle::MenuMedium).cx);
            const auto offset = static_cast<int>(label_width / 2) + 8;
            const auto* diamond = cached_composition(controls, 2, 0);
            const auto center_y = y + menu.row_step / 2;
            blit_anchored(surface, diamond, center - offset, center_y);
            blit_anchored(surface, diamond, center + offset, center_y);
        }
    }

    surface.fill(0, bottom - 2, width, 1, 0xFF000000u);
    surface.fill(0, bottom - 1, width, 1, 0xFFFFFFFFu);
    if (!menu.prompt.empty()) {
        const auto y = menu.top - 22;
        const auto* stipple = cached_composition(controls, 4, 0);
        for (int line = y - 9; line < y + 13; ++line) {
            blit_anchored(surface, stipple, line % 2, line);
        }
        surface.fill(0, y - 11, width, 1, 0xFF000000u);
        surface.fill(0, y - 10, width, 1, 0xFFFFFFFFu);
        surface.fill(0, y + 13, width, 1, 0xFF000000u);
        surface.fill(0, y + 14, width, 1, 0xFFFFFFFFu);
    }
    if (show_back) {
        blit_anchored(surface, cached_composition(controls, 3, 0), 2, 308);
    }
}

void paint_pause_menu_text(HDC hdc, const FrameState& frame, const PauseMenuLayout& menu,
                          POINT origin = {}) {
    const bool chinese = uses_chinese_font(frame);
    const auto format = DT_CENTER | DT_SINGLELINE | (chinese ? 0 : DT_VCENTER);
    const auto left = origin.x;
    const auto right = left + PauseMenuLayout::width;
    for (std::size_t row = 0; row < menu.rows.size(); ++row) {
        const auto y = origin.y + menu.row_top(row);
        draw_game_text(hdc, frame, RECT{left + 15, chinese ? y + menu.row_step / 2 - 11 : y + 1,
            right - 15, y + menu.row_step}, menu.rows[row], RGB(255, 255, 255), 1, format,
            GameTextStyle::MenuMedium);
    }
    if (!menu.prompt.empty()) {
        const auto y = origin.y + menu.top - 20;
        draw_game_text(hdc, frame, RECT{left + 5, y - 11, right - 5, y + 11},
            menu.prompt, RGB(255, 255, 255), 1, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    }
}

void draw_wide_pause_menu(HDC hdc, const RECT& client, const FrameState& frame,
                          const RECT& game_area) {
    PauseMenuLayout menu(hdc, frame);
    constexpr auto width = PauseMenuLayout::width;
    // Include the separate confirmation prompt above the choice rows.
    menu.top = menu.prompt.empty() ? 3 : 33;
    const int height = menu.top + menu.band_height;
    const POINT origin{
        std::clamp((client.left + client.right - width) / 2, client.left,
            std::max(client.left, game_area.right - width)),
        (client.top + client.bottom - height) / 2};
    SoftwareSurface popup(width, height, 0xFF000000u);
    paint_pause_menu(hdc, popup, frame, menu, false);
    popup.draw(hdc, origin.x, origin.y);
    paint_pause_menu_text(hdc, frame, menu, origin);
}

bool has_gameplay_hud(const SpriteBlob* ui) {
    return ui != nullptr && ui->compositions.size() > 20 &&
        !ui->modules_by_palette.empty() && ui->modules_by_palette.front().size() > 18;
}

void paint_game_hud(SoftwareSurface& inventory, SoftwareSurface& status,
                    const MenuFrame& menu, const SpriteBlob* ui, int bottom) {
    const auto& modules = ui->modules_by_palette.front();
    blit_anchored(inventory, cached_composition(ui, 20, 0), 120, 0);
    blit_ui_number_right(inventory, 91, 18, menu.player_lives, modules);
    blit_ui_number_right(inventory, 167, 18, menu.gold_keys, modules);
    blit_ui_number_right(inventory, 207, 18, menu.silver_keys, modules);

    blit_anchored(status, cached_composition(ui, 0, 0), 120, bottom);
    blit_anchored(status, cached_composition(ui, 1, 0), 120, bottom);
    if (menu.has_compass) {
        blit_anchored(status, cached_composition(ui, 2, 0), 122, bottom);
        // Every heading composition also supplies the top of the dial.
        const auto direction = compass_heading(menu.compass_dx, menu.compass_dy);
        blit_anchored(status, cached_composition(ui, 3u + direction, 0), 122, bottom);
    }

    const auto palette = menu.player_health <= 1 ? 1u : 0u;
    const auto start_module = 11u + palette;
    const auto empty_module = 13u + palette;
    const auto filled_module = 15u + palette;
    const auto end_module = 17u + palette;
    int health_x = 87 - (static_cast<int>(menu.player_max_health) - 4) *
        modules[start_module].width / 2;
    const int health_y = bottom - 29;
    status.blit(modules[start_module], health_x, health_y);
    health_x += modules[start_module].width;
    for (std::uint8_t unit = 0; unit < menu.player_max_health; ++unit) {
        status.blit(modules[unit < menu.player_health ? filled_module : empty_module],
            health_x, health_y);
        health_x += modules[filled_module].width;
    }
    status.blit(modules[end_module], health_x, health_y);
    blit_ui_number_right(status, 190, bottom - 12, menu.collected, modules);
    blit_ui_number_right(status, 227, bottom - 12, menu.special_collected, modules);
}

void draw_game_overlays(HDC hdc, SoftwareSurface& canvas, const FrameState& frame,
                        const RECT& board, const SpriteBlob* gameplay_ui,
                        bool raised_reward, bool wide_view) {
    const int left = board.left;
    const int top = board.top;
    const int board_width = board.right - left;
    const int board_center = left + board_width / 2;
    constexpr std::array<std::size_t, 3> worlds{1, 4, 64};
    if (!raised_reward && frame.menu.world_index < worlds.size() &&
        !frame.menu.story_prologue && frame.menu.gameplay_tick < 60 &&
        !frame.story.active && !frame.menu.player_exiting) {
        const int remaining = 60 - static_cast<int>(frame.menu.gameplay_tick);
        const int x = remaining < 20 ? (remaining - 10) * 12 :
            remaining >= 50 ? (60 - remaining) * 16 : 120;
        paint_board_notice(hdc, canvas, frame, board, localized(frame, worlds[frame.menu.world_index]),
            board_center - 120 + x, 15, GameTextStyle::MenuMedium);
        paint_board_notice(hdc, canvas, frame, board, level_label(frame),
            board_center + 120 - x, 50, GameTextStyle::MenuMedium);
    } else if (!raised_reward && frame.menu.checkpoint_notice_active) {
        paint_board_notice(hdc, canvas, frame, board, localized(frame, 13), board_center, -1);
    }
    // method_153/184 draw boss health over level notices, before the story
    // and player HUD, and skip the raised chest reward scene entirely.
    if (!raised_reward) {
        const auto draw_boss_bar = [&](int capacity, int health) {
            if (health <= 0) return;
            const int width = capacity * 14 + 2;
            const int x = left + (board_width - width) / 2;
            canvas.fill(x, top + 5, width, 12, 0xFF000000u);
            for (int i = 0; i < std::min(capacity, health); ++i) {
                canvas.fill(x + 2 + i * 14, top + 7, 12, 8, 0xFF3BB78Fu);
            }
        };
        const auto& angkor = frame.menu.angkor_boss;
        const auto& bavaria = frame.menu.bavaria_boss;
        const auto& tibet = frame.menu.tibet_boss;
        if (angkor.active && angkor.phase != 0 && angkor.phase != 7 && angkor.phase != 8) {
            draw_boss_bar(3, angkor.health);
        } else if (bavaria.active && bavaria.phase != -1 && bavaria.phase != 15 &&
                   bavaria.phase != 13 && bavaria.phase != 12) {
            draw_boss_bar(4, bavaria.health);
        } else if (tibet.active && tibet.phase != -1 && tibet.phase != 15) {
            draw_boss_bar(5, tibet.health);
        }
    }
    if (!wide_view && (raised_reward || !frame.story.has_black_bars()) &&
        has_gameplay_hud(gameplay_ui)) {
        paint_game_hud(canvas, canvas, frame.menu, gameplay_ui, render::CanvasViewport::kHeight);
    }
    std::optional<StoryTextLayout> story_text;
    if (!raised_reward && frame.story.active) {
        story_text.emplace(hdc, frame);
        draw_story_surface(canvas, frame, *story_text);
    }
    if (!wide_view && show_pause_menu(frame)) {
        const PauseMenuLayout menu(hdc, frame);
        paint_pause_menu(hdc, canvas, frame, menu);
        canvas.draw(hdc, 0, 0);
        paint_pause_menu_text(hdc, frame, menu);
        return;
    }
    canvas.draw(hdc, 0, 0);
    if (raised_reward) {
        return;
    }
    if (frame.menu.combat_gate_message_ticks > 0) {
        draw_combat_gate_message(hdc, frame,
            board,
            localized(frame, frame.menu.combat_gate_message_text));
    }
    if (story_text) {
        draw_story_text(hdc, *story_text);
    }
}

}  // namespace

std::optional<render::GameBoardView> render::game_board_view(
    const RECT& client, const dr::FrameState& frame, bool wide_view) {
    if (!frame.active_level || frame.active_level->width == 0 ||
        frame.active_level->height == 0) {
        return std::nullopt;
    }
    const auto& level = *frame.active_level;
    constexpr int tile_size = GameBoardView::kTileSize;
    RECT area{0, 40, 240, 280};
    if (wide_view) {
        area = wide_view_game_area(client);
    } else {
        (void)client;
    }
    const int area_width = area.right - area.left;
    const int area_height = area.bottom - area.top;
    const int visible_columns = wide_view ? std::clamp(area_width / tile_size, 1,
        static_cast<int>(level.width)) : 10;
    const int visible_rows = wide_view ? std::clamp(area_height / tile_size, 1,
        static_cast<int>(level.height)) : 10;
    const int board_width = visible_columns * tile_size;
    const int board_height = visible_rows * tile_size;
    const int left = area.left + (area_width - board_width) / 2;
    const int top = area.top + (area_height - board_height) / 2;
    // Turning changes facing only. A turn is not a one-tile movement, so its
    // input lock must never be reused as a world-pixel interpolation offset.
    const auto player_offset = static_cast<int>(frame.menu.player_motion_ticks);
    int player_offset_x = 0;
    int player_offset_y = 0;
    switch (frame.menu.player_motion_direction) {
    case dr::MoveDirection::Left: player_offset_x = player_offset; break;
    case dr::MoveDirection::Right: player_offset_x = -player_offset; break;
    case dr::MoveDirection::Up: player_offset_y = player_offset; break;
    case dr::MoveDirection::Down: player_offset_y = -player_offset; break;
    }

    const int player_world_x = static_cast<int>(frame.menu.player_x) * tile_size + player_offset_x;
    const int player_world_y = static_cast<int>(frame.menu.player_y) * tile_size + player_offset_y;
    const int maximum_camera_x = std::max(
        0,
        static_cast<int>(level.width) * tile_size - board_width);
    const int maximum_camera_y = std::max(
        0,
        static_cast<int>(level.height) * tile_size - board_height);
    const int focus_x = frame.menu.combat_gate_cutscene_active
        ? frame.menu.combat_camera_focus_x : player_world_x;
    const int focus_y = frame.menu.combat_gate_cutscene_active
        ? frame.menu.combat_camera_focus_y : player_world_y;
    const int center_x = wide_view ? (visible_columns / 2) * tile_size : 108;
    const int center_y = wide_view ? (visible_rows / 2) * tile_size : 108;
    const int camera_pixel_x = frame.story.active && frame.story.camera_x
        ? *frame.story.camera_x
        : std::clamp(focus_x - center_x, 0, maximum_camera_x);
    int camera_pixel_y = frame.story.active && frame.story.camera_y
        ? *frame.story.camera_y
        : std::clamp(focus_y - center_y, 0, maximum_camera_y);
    if (frame.menu.bavaria_boss.active && frame.menu.bavaria_boss.shake_ticks > 0) {
        // cGame.method_153(): shake the world camera, leaving the HUD fixed.
        const auto shake_ticks = static_cast<std::uint64_t>(
            frame.menu.bavaria_boss.shake_ticks);
        const auto shake_y = static_cast<int>(
            (shake_ticks * (frame.menu.gameplay_tick + 1u)) % ((shake_ticks >> 1u) + 1u) % 12u);
        camera_pixel_y -= std::min(std::max(camera_pixel_y, 0), shake_y);
    }
    if (frame.menu.tibet_boss.shake_ticks > 0) {
        const auto shake_ticks = static_cast<std::uint64_t>(
            frame.menu.tibet_boss.shake_ticks);
        const auto shake_y = static_cast<int>(
            (shake_ticks * (frame.menu.gameplay_tick + 1u)) % ((shake_ticks >> 1u) + 1u) % 12u);
        camera_pixel_y -= std::min(std::max(camera_pixel_y, 0), shake_y);
    }
    return GameBoardView{
        RECT{left, top, left + board_width, top + board_height},
        visible_columns, visible_rows, player_world_x, player_world_y,
        camera_pixel_x, camera_pixel_y};
}

bool render::wide_view_active(const FrameState& frame, bool enabled) {
    return enabled && (frame.menu.screen == ScreenState::Game || show_pause_menu(frame)) &&
        frame.active_level && !frame.story.active;
}

void draw_game_screen(HDC hdc, const RECT& client, const dr::FrameState& frame, bool wide_view) {
    const auto view = render::game_board_view(client, frame, wide_view);
    if (!view) {
        return;
    }

    BoardPainter board(frame, *view);
    board.draw_terrain();
    board.draw_bosses();
    board.draw_objects();
    board.draw_angkor_boss_side_flames();
    board.draw_angkor_traps(wide_view);
    board.draw_lit_seal();
    board.draw_player();
    board.draw_water();
    board.draw_ice_beams();
    board.draw_foreground();
    board.draw_tool_hint();

    const auto* gameplay_ui = find_sprite_blob(frame, "ui.f", 2);
    board.draw_effects_and_reward(gameplay_ui);
    board.draw_prologue_crossing();

    SoftwareSurface canvas(wide_view ? view->board.right : client.right,
        wide_view ? view->board.bottom : client.bottom, wide_view ? frame.clear_color : 0u);
    canvas.blit(board.image(), view->board.left, view->board.top);
    draw_game_overlays(hdc, canvas, frame, view->board, gameplay_ui, board.has_raised_reward(),
        wide_view);
#ifndef _DEBUG
    if (wide_view && has_gameplay_hud(gameplay_ui)) {
        constexpr int hud_width = render::CanvasViewport::kWidth;
        SoftwareSurface inventory(hud_width, 40, 0xFF131F2Bu);
        SoftwareSurface status(hud_width, 55, 0xFF131F2Bu);
        paint_game_hud(inventory, status, frame.menu, gameplay_ui, 49);
        const auto sidebar = render::wide_view_sidebar_bounds(client);
        fill_rect(hdc, sidebar, kPanelColor);
        stroke_rect(hdc, sidebar, kPanelEdgeColor);
        const int output_width = std::min(static_cast<LONG>(hud_width),
            sidebar.right - sidebar.left - 4);
        const int output_left = sidebar.left + (sidebar.right - sidebar.left - output_width) / 2;
        const auto draw_strip = [&](const SoftwareSurface& strip, int top) {
            strip.draw(hdc, output_left, sidebar.top + top, output_width,
                MulDiv(strip.height(), output_width, hud_width));
        };
        const int old_mode = SetStretchBltMode(hdc, COLORONCOLOR);
        draw_strip(inventory, 62);
        draw_strip(status, 130);
        SetStretchBltMode(hdc, old_mode);
    }
#endif
#ifdef _DEBUG
    if (wide_view) {
        const auto area = render::wide_view_game_area(client);
        if (area.top - client.top >= 96 && area.left - client.left >= 36) {
            text_at(hdc, area.left, client.top + 28, L"DIAMOND RUSH");
            text_at(hdc, area.left + 2, client.top + 55, L"GAMEPLAY", kAccentColor);
            fill_rect(hdc, RECT{area.left, client.top + 78,
                client.right - 36, client.top + 79}, RGB(70, 89, 101));
        }
        const auto& rect = view->board;
        stroke_rect(hdc, RECT{rect.left - 1, rect.top - 1, rect.right + 1, rect.bottom + 1},
            kPanelEdgeColor);
    }
#endif
    if (wide_view && show_pause_menu(frame)) {
#ifdef _DEBUG
        draw_wide_pause_menu(hdc, client, frame, render::wide_view_game_area(client));
#else
        draw_wide_pause_menu(hdc, client, frame, render::wide_view_game_area(client));
#endif
    }
}

#ifdef _DEBUG
void draw_game_debug_panel(HDC hdc, const RECT& client, const dr::FrameState& frame,
                           bool debug_wide_view) {
    const auto panel = render::debug_panel_bounds(client);
    fill_rect(hdc, panel, kPanelColor);
    stroke_rect(hdc, panel, kPanelEdgeColor);
    draw_game_text(hdc, frame,
        RECT{panel.left + 22, panel.top + 24, panel.right - 22, panel.top + 48},
        L"LEVEL STATUS", kAccentColor, 1, DT_LEFT | DT_SINGLELINE);
    if (render::wide_view_active(frame, debug_wide_view)) {
        if (const auto* ui = find_sprite_blob(frame, "ui.f", 2); has_gameplay_hud(ui)) {
            constexpr int width = render::CanvasViewport::kWidth;
            SoftwareSurface inventory(width, 40, 0xFF131F2Bu);
            SoftwareSurface status(width, 55, 0xFF131F2Bu);
            paint_game_hud(inventory, status, frame.menu, ui, 49);
            const int output_width = std::min(static_cast<LONG>(width), panel.right - panel.left - 4);
            const int output_left = panel.left + (panel.right - panel.left - output_width) / 2;
            const auto draw_strip = [&](const SoftwareSurface& strip, int top) {
                strip.draw(hdc, output_left, panel.top + top, output_width,
                    MulDiv(strip.height(), output_width, width));
            };
            const int old_mode = SetStretchBltMode(hdc, COLORONCOLOR);
            draw_strip(inventory, 62);
            draw_strip(status, 130);
            SetStretchBltMode(hdc, old_mode);
        }
    }
    draw_game_text(hdc, frame,
        RECT{panel.left + 22, panel.top + 204, panel.right - 22, panel.top + 226},
        L"DEBUG  W=" + std::to_wstring(frame.menu.world_index) +
            L"  L=" + std::to_wstring(frame.menu.archive_level_index),
        kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_game_text(hdc, frame,
        RECT{panel.left + 22, panel.top + 236, panel.right - 22, panel.top + 258},
        L"X=" + std::to_wstring(frame.menu.player_x) +
            L"  Y=" + std::to_wstring(frame.menu.player_y),
        kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
    const auto draw_toggle = [&](const RECT& bounds, bool enabled, const wchar_t* label) {
        fill_rect(hdc, bounds, enabled ? RGB(38, 89, 68) : RGB(34, 47, 59));
        stroke_rect(hdc, bounds, enabled ? RGB(104, 208, 155) : kPanelEdgeColor);
        draw_game_text(hdc, frame, bounds, label, kTextColor, 1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    };
    draw_toggle(render::debug_teleport_toggle_bounds(client), frame.menu.debug_teleport_enabled,
        frame.menu.debug_teleport_enabled ? L"Teleport ON" : L"Teleport OFF");
    draw_toggle(render::debug_wide_view_toggle_bounds(client), debug_wide_view,
        debug_wide_view ? L"Wide View ON" : L"Wide View OFF");
}
#endif

}  // namespace dr::win
