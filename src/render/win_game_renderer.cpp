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
    const auto horizontal = std::abs(dx);
    const auto vertical = std::abs(dy);
    // Preserve the side of the target even when its minor offset is only one tile.
    int from_vertical = 0;
    if (horizontal != 0) {
        if (vertical == 0) {
            from_vertical = 4;
        } else if (horizontal == vertical) {
            from_vertical = 2;
        } else {
            from_vertical = horizontal < vertical ? 1 : 3;
        }
    }
    const auto clockwise = dy > 0 ? 8 - from_vertical : from_vertical;
    return static_cast<std::size_t>((dx < 0 ? 16 - clockwise : clockwise) % 16);
}

struct PauseMenuLayout final {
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
            row_step = static_cast<int>(measure_game_text(hdc, frame, rows.front(), 240,
                1, DT_SINGLELINE, GameTextStyle::MenuMedium).cy) + 1;
        }
        band_height = static_cast<int>(rows.size()) * row_step + 5;
        top = 160 - band_height / 2;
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
                      const PauseMenuLayout& menu) {
    constexpr int width = 240;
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
    blit_anchored(surface, cached_composition(controls, 3, 0), 2, 308);
}

void paint_pause_menu_text(HDC hdc, const FrameState& frame, const PauseMenuLayout& menu) {
    const bool chinese = uses_chinese_font(frame);
    const auto format = DT_CENTER | DT_SINGLELINE | (chinese ? 0 : DT_VCENTER);
    for (std::size_t row = 0; row < menu.rows.size(); ++row) {
        const auto y = menu.row_top(row);
        draw_game_text(hdc, frame, RECT{15, chinese ? y + menu.row_step / 2 - 11 : y + 1,
            225, y + menu.row_step}, menu.rows[row], RGB(255, 255, 255), 1, format,
            GameTextStyle::MenuMedium);
    }
    if (!menu.prompt.empty()) {
        const auto y = menu.top - 20;
        draw_game_text(hdc, frame, RECT{5, y - 11, 235, y + 11},
            menu.prompt, RGB(255, 255, 255), 1, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    }
}

void draw_game_overlays(HDC hdc, SoftwareSurface& canvas, const FrameState& frame,
                        const RECT& board, const SpriteBlob* gameplay_ui, bool raised_reward) {
    const int left = board.left;
    const int top = board.top;
    const int board_width = board.right - left;
    constexpr std::array<std::size_t, 3> worlds{1, 4, 64};
    if (!raised_reward && frame.menu.world_index < worlds.size() &&
        !frame.menu.story_prologue && frame.menu.gameplay_tick < 60 &&
        !frame.story.active && !frame.menu.player_exiting) {
        const int remaining = 60 - static_cast<int>(frame.menu.gameplay_tick);
        const int x = remaining < 20 ? (remaining - 10) * 12 :
            remaining >= 50 ? (60 - remaining) * 16 : 120;
        paint_board_notice(hdc, canvas, frame, board, localized(frame, worlds[frame.menu.world_index]),
            x, 15, GameTextStyle::MenuMedium);
        paint_board_notice(hdc, canvas, frame, board, level_label(frame),
            240 - x, 50, GameTextStyle::MenuMedium);
    } else if (!raised_reward && frame.menu.checkpoint_notice_active) {
        paint_board_notice(hdc, canvas, frame, board, localized(frame, 13), 120, -1);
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
    if ((raised_reward || !frame.story.has_black_bars()) &&
        gameplay_ui != nullptr && gameplay_ui->compositions.size() > 20 &&
        !gameplay_ui->modules_by_palette.empty() &&
        gameplay_ui->modules_by_palette.front().size() > 18) {
        const auto& modules = gameplay_ui->modules_by_palette.front();
        blit_anchored(
            canvas,
            cached_composition(gameplay_ui, 20, 0),
            120,
            0);
        blit_ui_number_right(
            canvas, 91, 18, frame.menu.player_lives, modules);
        blit_ui_number_right(
            canvas, 167, 18, frame.menu.gold_keys, modules);
        blit_ui_number_right(
            canvas, 207, 18, frame.menu.silver_keys, modules);

        blit_anchored(
            canvas,
            cached_composition(gameplay_ui, 0, 0),
            120,
            320);
        blit_anchored(
            canvas,
            cached_composition(gameplay_ui, 1, 0),
            120,
            320);
        if (frame.menu.has_compass) {
            blit_anchored(
                canvas,
                cached_composition(gameplay_ui, 2, 0),
                122,
                320);
            if (frame.menu.compass_dx != 0 || frame.menu.compass_dy != 0) {
                const auto direction = compass_heading(frame.menu.compass_dx, frame.menu.compass_dy);
                blit_anchored(
                    canvas,
                    cached_composition(gameplay_ui, 3u + direction, 0),
                    122,
                    320);
            }
        }

        const auto health_palette_offset = frame.menu.player_health <= 1 ? 1u : 0u;
        const auto start_module = 11u + health_palette_offset;
        const auto empty_module = 13u + health_palette_offset;
        const auto filled_module = 15u + health_palette_offset;
        const auto end_module = 17u + health_palette_offset;
        int health_x = 87 -
            (static_cast<int>(frame.menu.player_max_health) - 4) *
            modules[start_module].width / 2;
        canvas.blit(modules[start_module], health_x, 291);
        health_x += modules[start_module].width;
        for (std::uint8_t unit = 0; unit < frame.menu.player_max_health; ++unit) {
            canvas.blit(
                modules[unit < frame.menu.player_health ? filled_module : empty_module],
                health_x,
                291);
            health_x += modules[filled_module].width;
        }
        canvas.blit(modules[end_module], health_x, 291);
        blit_ui_number_right(
            canvas, 190, 308, frame.menu.collected, modules);
        blit_ui_number_right(
            canvas, 227, 308, frame.menu.special_collected, modules);
    }
    std::optional<StoryTextLayout> story_text;
    if (!raised_reward && frame.story.active) {
        story_text.emplace(hdc, frame);
        draw_story_surface(canvas, frame, *story_text);
    }
    if (show_pause_menu(frame)) {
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
    const RECT&, const dr::FrameState& frame) {
    if (!frame.active_level || frame.active_level->width == 0 ||
        frame.active_level->height == 0) {
        return std::nullopt;
    }
    const auto& level = *frame.active_level;
    constexpr int tile_size = GameBoardView::kTileSize;
    constexpr int board_width = 240;
    constexpr int board_height = 240;
    constexpr int visible_columns = 10;
    constexpr int visible_rows = 10;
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
    const int camera_pixel_x = frame.story.active && frame.story.camera_x
        ? *frame.story.camera_x
        : std::clamp(
            frame.menu.combat_gate_cutscene_active
            ? static_cast<int>(frame.menu.combat_camera_focus_x) -
                108
            : player_world_x - 108,
            0, maximum_camera_x);
    int camera_pixel_y = frame.story.active && frame.story.camera_y
        ? *frame.story.camera_y
        : std::clamp(
            frame.menu.combat_gate_cutscene_active
            ? static_cast<int>(frame.menu.combat_camera_focus_y) -
                108
            : player_world_y - 108,
            0, maximum_camera_y);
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
        RECT{0, 40, board_width, 40 + board_height},
        visible_columns, visible_rows, player_world_x, player_world_y,
        camera_pixel_x, camera_pixel_y};
}

#ifdef _DEBUG
RECT render::debug_teleport_toggle_bounds(const RECT& client) {
    if (client.right - client.left >= 480) {
        return RECT{client.right - 210, client.top + 94,
            client.right - 10, client.top + 128};
    }
    return RECT{std::max(client.left + 8L, client.right - 122), client.bottom - 46,
        client.right - 8, client.bottom - 12};
}
#endif

void draw_game_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    const auto view = render::game_board_view(client, frame);
    if (!view) {
        return;
    }

    BoardPainter board(frame, *view);
    board.draw_terrain();
    board.draw_bosses();
    board.draw_objects();
    board.draw_angkor_traps();
    board.draw_lit_seal();
    board.draw_player();
    board.draw_water();
    board.draw_ice_beams();
    board.draw_foreground();

    const auto* gameplay_ui = find_sprite_blob(frame, "ui.f", 2);
    board.draw_effects_and_reward(gameplay_ui);
    board.draw_prologue_crossing();

    SoftwareSurface canvas(240, 320, 0xFF000000u);
    canvas.blit(board.image(), 0, 40);
    draw_game_overlays(hdc, canvas, frame, view->board, gameplay_ui, board.has_raised_reward());
}

void draw_game_debug_panel(HDC hdc, const RECT& client, const dr::FrameState& frame) {
#ifdef _DEBUG
    const bool sidebar = client.right - client.left >= 480;
    const RECT panel = sidebar
        ? RECT{client.right - 220, client.top, client.right, client.bottom}
        : RECT{client.left, client.bottom - 64, client.right, client.bottom};
    fill_rect(hdc, panel, kPanelColor);
    if (sidebar) {
        draw_game_text(hdc, frame,
            RECT{panel.left + 10, panel.top + 16, panel.right - 8, panel.top + 30},
            L"DEBUG  W=" + std::to_wstring(frame.menu.world_index) +
                L"  L=" + std::to_wstring(frame.menu.archive_level_index),
            kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
        draw_game_text(hdc, frame,
            RECT{panel.left + 10, panel.top + 45, panel.right - 8, panel.top + 59},
            L"X=" + std::to_wstring(frame.menu.player_x) +
                L"  Y=" + std::to_wstring(frame.menu.player_y),
            kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
    } else {
        draw_game_text(hdc, frame,
            RECT{panel.left + 8, panel.top + 8, panel.right - 124, panel.top + 22},
            L"W=" + std::to_wstring(frame.menu.world_index) +
                L" L=" + std::to_wstring(frame.menu.archive_level_index),
            kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
        draw_game_text(hdc, frame,
            RECT{panel.left + 8, panel.top + 32, panel.right - 124, panel.top + 46},
            L"X=" + std::to_wstring(frame.menu.player_x) +
                L" Y=" + std::to_wstring(frame.menu.player_y),
            kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
    }
    const auto teleport_toggle = render::debug_teleport_toggle_bounds(client);
    fill_rect(hdc, teleport_toggle, frame.menu.debug_teleport_enabled
        ? RGB(38, 89, 68) : RGB(34, 47, 59));
    stroke_rect(hdc, teleport_toggle, frame.menu.debug_teleport_enabled
        ? RGB(104, 208, 155) : kPanelEdgeColor);
    draw_game_text(hdc, frame, teleport_toggle,
        frame.menu.debug_teleport_enabled ? L"Teleport ON" : L"Teleport OFF",
        kTextColor, 1, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
#else
    (void)hdc;
    (void)client;
    (void)frame;
#endif
}

}  // namespace dr::win
