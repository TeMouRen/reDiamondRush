#include "render/win_render_private.hpp"

#include "core/chest_rules.hpp"
#include "core/player_animation_rules.hpp"
#include "render/animation_timing.hpp"
#include "render/gameplay_layers.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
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
    const auto& level = *frame.active_level;
    constexpr int tile_size = render::GameBoardView::kTileSize;
    const int left = view->board.left;
    const int top = view->board.top;
    const int board_width = view->board.right - left;
    const int board_height = view->board.bottom - top;
    const int visible_columns = view->visible_columns;
    const int visible_rows = view->visible_rows;
    const int player_world_x = view->player_world_x;
    const int player_world_y = view->player_world_y;
    const int camera_pixel_x = view->camera_pixel_x;
    const int camera_pixel_y = view->camera_pixel_y;
    int player_water_bob_y = 0;
    const auto player_below_y = static_cast<std::size_t>(frame.menu.player_y) + 1u;
    if (frame.menu.player_x < level.width && player_below_y < level.height &&
        level.environment_tiles.size() == level.tile_count()) {
        const auto below = static_cast<std::size_t>(frame.menu.player_x) +
            player_below_y * level.width;
        const bool moving_vertically = frame.menu.player_motion_ticks > 0 &&
            (frame.menu.player_motion_direction == dr::MoveDirection::Up ||
             frame.menu.player_motion_direction == dr::MoveDirection::Down);
        player_water_bob_y = dr::player_water_bob_offset(
            frame.menu.player_x,
            frame.menu.visual_tick,
            moving_vertically,
            level.environment_tiles[below] != 0,
            level.base_tiles[below]);
    }
    const int camera_x = camera_pixel_x >= 0
        ? camera_pixel_x / tile_size : (camera_pixel_x - tile_size + 1) / tile_size;
    const int camera_y = camera_pixel_y >= 0
        ? camera_pixel_y / tile_size : (camera_pixel_y - tile_size + 1) / tile_size;
    const int camera_shift_x = camera_x * tile_size - camera_pixel_x;
    const int camera_shift_y = camera_y * tile_size - camera_pixel_y;

    SoftwareSurface surface(board_width, board_height, 0xFF101820u);
    const auto world_pack = std::to_string(frame.menu.world_index) + ".f";
    const auto* world_objects = find_sprite_blob(frame, world_pack, 0);
    const auto* diggable_terrain = find_sprite_blob(frame, world_pack, 1);
    const auto* static_terrain = find_sprite_blob(frame, world_pack, 2);
    const auto* climb_floor_modules = find_sprite_blob(frame, world_pack, 3);
    const auto* common_diamonds = find_sprite_blob(frame, "cm.f", 2);
    const auto* enemy_death_effect = find_sprite_blob(frame, "cm.f", 3);
    const auto* common_effects = find_sprite_blob(frame, "cm.f", 7);
    const auto* checkpoint_marker = find_sprite_blob(frame, "cm.f", 6);
    const auto* exit_arrows = find_sprite_blob(frame, "cm.f", 0);
    const auto* door_segments = find_sprite_blob(frame, "cm.f", 1);
    const auto* red_chest = find_sprite_blob(frame, "gen2.f", 2);
    const auto* blue_chest = find_sprite_blob(frame, "gen3.f", 3);
    const auto* key_locks = find_sprite_blob(frame, "gen2.f", 8);
    const auto* tibet_ice_trap = find_sprite_blob(frame, "gen0.f", 8);
    const auto* angkor_boss_auxiliary = find_sprite_blob(frame, "gen1.f", 0);
    const auto* gen3_objects = find_sprite_blob(frame, "gen3.f", 0);
    const auto* ice_spikes = find_sprite_blob(frame, "gen3.f", 4);
    const auto* ice_web = find_sprite_blob(frame, "gen2.f", 3);
    const auto* flame_device = find_sprite_blob(frame, "gen0.f", 9);
    const auto* flame_jet = find_sprite_blob(frame, "gen1.f", 0);
    const auto* base14_object = find_sprite_blob(frame, "gen1.f", 2);
    const auto* retractable_spikes = find_sprite_blob(frame, "gen1.f", 1);
    const auto* big_sword_knight = find_sprite_blob(frame, "gen1.f", 3);
    const auto* wall_crawler = find_sprite_blob(frame, "gen1.f", 4);
    const auto* pressure_switch = find_sprite_blob(frame, "gen2.f", 9);
    const auto* color_barrier = find_sprite_blob(frame, "gen2.f", 4);
    const auto* color_switch = find_sprite_blob(frame, "gen3.f", 9);
    const auto* breakable_object = find_sprite_blob(frame, "gen0.f", 7);
    const auto* mine = find_sprite_blob(frame, "gen0.f", 3);
    // cGame.loadGenSprite(5) stores gen0.f entry 5 in field_320[58].
    // method_192() selects its two static compositions for base 8.
    const auto* static_bomb = find_sprite_blob(frame, "gen0.f", 5);
    const auto* water_marker = find_sprite_blob(frame, "gen0.f", 6);
    const auto* water_blob = find_sprite_blob(frame, "gen2.f", 6);
    // base 37 is a composite: gen2.f entry 5 is the state overlay loaded as
    // field_318[17] by loadGenSprite(25).
    const auto* base37_overlay = find_sprite_blob(frame, "gen2.f", 5);
    const auto* monkey = find_sprite_blob(frame, "gen3.f", 5);
    const auto* wasp = find_sprite_blob(frame, "gen3.f", 7);
    const auto* turtle = find_sprite_blob(frame, "gen4.f", 1);
    const auto* ice_laser_body = find_sprite_blob(frame, "gen3.f", 2);
    const auto* ice_beam_effect = find_sprite_blob(frame, "gen4.f", 0);
    const auto* frozen_player = find_sprite_blob(frame, "gen0.f", 0);
    const auto* frozen_diamond = find_sprite_blob(frame, "gen0.f", 1);
    const auto* frozen_monkey = find_sprite_blob(frame, "gen3.f", 6);
    const auto* frozen_wasp = find_sprite_blob(frame, "gen3.f", 8);
    const auto* frozen_creature = find_sprite_blob(
        frame,
        "gen1.f",
        frame.menu.world_index == 1 ? 8 : 6);
    const auto* frozen_turtle = find_sprite_blob(frame, "gen4.f", 2);
    const auto* creature = find_sprite_blob(
        frame,
        "gen1.f",
        frame.menu.world_index == 1 ? 7 : 5);
    const auto creature_palette = frame.menu.world_index == 2 ? 2u : 0u;
    const auto* gameplay_ui = find_sprite_blob(frame, "ui.f", 2);
    const auto* key_items = find_sprite_blob(frame, "gen0.f", 2);
    const auto* common_items = find_sprite_blob(frame, "cm.f", 4);
    const auto* tool_items = find_sprite_blob(frame, "gen1.f", 9);
    const auto* water_potion = find_sprite_blob(frame, "gen2.f", 7);
    const auto* compass_item = find_sprite_blob(frame, "gen3.f", 1);
    const auto* angkor_level5_flame = find_sprite_blob(frame, "mm0.f", 0);
    const auto* angkor_level5_pillar = find_sprite_blob(frame, "mm0.f", 1);
    const auto* angkor_level5_flash = find_sprite_blob(frame, "mm0.f", 2);
    const auto* angkor_boss = find_sprite_blob(frame, "b0.f", 0);
    const auto* angkor_boss_background = find_sprite_blob(frame, "b0.f", 1);
    const auto* bavaria_boss = find_sprite_blob(frame, "b1.f", 0);
    const auto* tibet_boss = find_sprite_blob(frame, "mm1.f", 0);
    const auto* secret_item_51 = find_sprite_blob(frame, "mmv.f", 2);
    const auto* secret_item_52 = find_sprite_blob(frame, "mmv.f", 1);
    const auto* secret_item_53 = find_sprite_blob(frame, "mmv.f", 3);
    const auto* player_blob = find_sprite_blob(frame, "o.f", 0);
    const auto* burnt_player_blob = find_sprite_blob(frame, "o.f", 1);
    const auto player_palette_for_blob = [&frame](
        const dr::SpriteBlob* blob) noexcept {
        if (blob == nullptr || blob->modules_by_palette.empty()) {
            return std::size_t{0};
        }
        const auto requested = static_cast<std::size_t>(
            dr::player_palette_for_max_health(frame.menu.player_max_health));
        return std::min(requested, blob->modules_by_palette.size() - 1);
    };
    const auto player_palette = player_palette_for_blob(player_blob);

    const dr::DecodedImage* floor = nullptr;
    if (climb_floor_modules != nullptr &&
        !climb_floor_modules->modules_by_palette.empty() &&
        !climb_floor_modules->modules_by_palette.front().empty()) {
        floor = &climb_floor_modules->modules_by_palette.front().front();
    }

    const auto animation_frame = [&frame](
        const dr::SpriteBlob* blob,
        std::size_t animation,
        std::size_t palette = 0u) {
        if (blob == nullptr || animation >= blob->animations.size() ||
            blob->animations[animation].frames.empty()) {
            return static_cast<const dr::RenderedSprite*>(nullptr);
        }
        const auto frame_index = timed_animation_frame(
            blob->animations[animation], frame.menu.visual_tick);
        return cached_animation_frame(blob, animation, frame_index, palette);
    };

    const auto draw_trigger_at = [&](dr::GameplayTriggerLayer wanted_layer,
                                     std::size_t index,
                                     int map_x,
                                     int map_y,
                                     int tile_x,
                                     int tile_y) {
        if (index >= level.trigger_tiles.size()) {
            return;
        }
        const auto trigger = level.trigger_tiles[index];
        const auto trigger_code = static_cast<std::uint8_t>(trigger & 0xff);
        if (dr::gameplay_trigger_layer(trigger) != wanted_layer) {
            return;
        }
                if (trigger_code == 4 && checkpoint_marker != nullptr &&
                    checkpoint_marker->compositions.size() >= 8) {
                    const auto checkpoint_order = static_cast<std::uint16_t>(
                        std::max(0, trigger >> 8));
                    if (checkpoint_order >= frame.menu.next_checkpoint_order) {
                        blit_anchored(
                            surface,
                            cached_composition(
                                checkpoint_marker,
                                static_cast<std::size_t>((frame.menu.visual_tick >> 1u) % 7u),
                                0),
                            tile_x,
                            tile_y);
                    }
                } else if (trigger_code == 6 && pressure_switch != nullptr &&
                           !pressure_switch->modules_by_palette.empty() &&
                           !pressure_switch->modules_by_palette.front().empty()) {
                    const auto& switch_image =
                        pressure_switch->modules_by_palette.front().front();
                    const auto object_progress = static_cast<std::uint8_t>(
                        index < frame.object_motions.size()
                            ? frame.object_motions[index].progress
                            : 0);
                    const auto base = level.base_tiles[index];
                    const bool supported_object =
                        base == 0 || base == 1 || base == 8 || base == 9 ||
                        base == 47 || base == 48;
                    int switch_bottom = tile_size;
                    if (supported_object) {
                        switch_bottom += dr::pressure_switch_press_offset(
                            object_progress);
                    } else if (frame.menu.player_x == map_x &&
                               frame.menu.player_y == map_y) {
                        switch_bottom += dr::pressure_switch_press_offset(
                            frame.menu.player_motion_ticks);
                    } else if (frame.menu.player_y == map_y &&
                               frame.menu.player_motion_ticks > 12 &&
                               ((frame.menu.player_x + 1 == map_x &&
                                 frame.menu.player_motion_direction == dr::MoveDirection::Left) ||
                                (frame.menu.player_x == map_x + 1 &&
                                 frame.menu.player_motion_direction == dr::MoveDirection::Right))) {
                        switch_bottom += dr::pressure_switch_release_offset(
                            frame.menu.player_motion_ticks);
                    }
                    surface.blit_clipped(
                        switch_image,
                        tile_x,
                        tile_y + switch_bottom - switch_image.height,
                        tile_x,
                        tile_y,
                        tile_size,
                        tile_size);
                } else if ((trigger_code == 8 || trigger_code == 9) &&
                    key_locks != nullptr && key_locks->compositions.size() >= 7) {
                    const auto state = trigger >> 8;
                    const auto composition = (state & 0x200) != 0
                        ? 1u + static_cast<std::size_t>((frame.menu.visual_tick >> 2u) % 6u)
                        : (state & 0x100) != 0 ? 1u : 0u;
                    const auto palette = trigger_code == 9 ? 0u : 1u;
                    blit_anchored(
                        surface,
                        cached_composition(key_locks, composition, palette),
                        tile_x,
                        tile_y);
                } else if (trigger_code == 7 && door_segments != nullptr) {
                    auto door_frame = static_cast<int>((trigger >> 8) & 0xf0) / 16 - 1;
                    door_frame = std::clamp(door_frame, 0, 2);
                    const auto palette = static_cast<std::size_t>(frame.menu.world_index);
                    if (door_frame < static_cast<int>(door_segments->compositions.size())) {
                        const auto above = index >= level.width
                            ? static_cast<std::uint8_t>(
                                level.trigger_tiles[index - level.width] & 0xff)
                            : 0xffu;
                        if (above != 8 && above != 9) {
                            blit_anchored(
                                surface,
                                cached_composition(
                                    door_segments,
                                    static_cast<std::size_t>(door_frame),
                                    palette),
                                tile_x,
                                tile_y);
                        }
                    }
                    const auto body_frame = door_frame + 3;
                    if (body_frame < static_cast<int>(door_segments->compositions.size())) {
                        blit_anchored(
                            surface,
                            cached_composition(
                                door_segments,
                                static_cast<std::size_t>(body_frame),
                                palette),
                            tile_x,
                            tile_y);
                    }
                } else if ((trigger_code == 15 || trigger_code == 16) &&
                           color_barrier != nullptr &&
                           color_barrier->compositions.size() >= 5) {
                    const auto barrier = dr::color_barrier_dynamic_frame(
                        0xffu,
                        trigger,
                        frame.menu.color_switch_progress);
                    if (barrier.composition >= 0) {
                        blit_anchored(
                            surface,
                            cached_composition(
                                color_barrier,
                                static_cast<std::size_t>(barrier.composition),
                                barrier.palette),
                            tile_x,
                            tile_y);
                    }
                } else if (trigger_code == 14 || trigger_code == 33) {
                    const auto* chest = trigger_code == 14 ? red_chest : blue_chest;
                    if (chest == nullptr || chest->animations.empty() ||
                        chest->animations.front().frames.empty()) {
                        return;
                    }
                    const auto& animation = chest->animations.front();
                    const auto encoded_frame = dr::chest_is_locked(trigger)
                        ? std::size_t{0}
                        : static_cast<std::size_t>(std::max(0, trigger >> 8));
                    const auto frame_index = std::min(
                        encoded_frame,
                        animation.frames.size() - 1);
                    blit_anchored(
                        surface,
                        cached_animation_frame(chest, 0, frame_index, 0),
                        tile_x,
                        tile_y);
                } else if ((trigger_code == 5 || trigger_code == 28) &&
                           exit_arrows != nullptr &&
                           !exit_arrows->modules_by_palette.empty() &&
                           exit_arrows->modules_by_palette.front().size() >= 2) {
                    surface.blit(
                        exit_arrows->modules_by_palette.front()[0],
                        tile_x,
                        tile_y);
                } else if (trigger_code == 34 || trigger_code == 37) {
                    blit_anchored(
                        surface,
                        animation_frame(ice_spikes, 2),
                        tile_x,
                        tile_y);
                    if (trigger_code == 37) {
                        blit_anchored(
                            surface,
                            animation_frame(ice_web, 1),
                            tile_x,
                            tile_y);
                    }
                } else if (trigger_code == 35) {
                    blit_anchored(
                        surface,
                        animation_frame(ice_web, 1),
                        tile_x,
                        tile_y);
                } else if (trigger_code >= 20 && trigger_code <= 25) {
                    const auto* trigger_animations = frame.menu.world_index == 0
                        ? find_sprite_blob(frame, "gen0.f", 4)
                        : frame.menu.world_index == 1
                            ? find_sprite_blob(frame, "gen2.f", 1)
                            : nullptr;
                    const auto animation_index = static_cast<std::size_t>(
                        trigger_code - 20u);
                    if (trigger_animations == nullptr ||
                        animation_index >= trigger_animations->animations.size() ||
                        trigger_animations->animations[animation_index].frames.empty()) {
                        return;
                    }
                    const auto& animation = trigger_animations->animations[animation_index];
                    const auto frame_index = static_cast<std::size_t>(
                        frame.menu.visual_tick / 4u) % animation.frames.size();
                    blit_anchored(
                        surface,
                        cached_animation_frame(
                            trigger_animations,
                            animation_index,
                            frame_index,
                            0),
                        tile_x,
                        tile_y);
                } else if (trigger_code == 31 && gen3_objects != nullptr) {
                    const auto animation_index = static_cast<std::size_t>(
                        std::max(0, trigger >> 8));
                    const auto* foreground = animation_frame(gen3_objects, animation_index);
                    blit_anchored(surface, foreground, tile_x, tile_y);
                } else if (trigger_code == 32 && diggable_terrain != nullptr &&
                           !diggable_terrain->animations.empty() &&
                           !diggable_terrain->animations.front().frames.empty()) {
                    const auto& animation = diggable_terrain->animations.front();
                    const auto frame_index = std::min<std::size_t>(
                        static_cast<std::size_t>(std::max(0, trigger >> 8) & 0xff),
                        animation.frames.size() - 1);
                    blit_anchored(
                        surface,
                        cached_animation_frame(diggable_terrain, 0, frame_index, 0),
                        tile_x,
                        tile_y);
                } else if (trigger_code == 36 && breakable_object != nullptr &&
                           !breakable_object->animations.empty() &&
                           !breakable_object->animations.front().frames.empty()) {
                    const auto& animation = breakable_object->animations.front();
                    const auto break_state = std::max(1, trigger >> 8);
                    const auto frame_index = std::min<std::size_t>(
                        static_cast<std::size_t>((break_state - 1) * 7 / 16),
                        animation.frames.size() - 1);
                    blit_anchored(
                        surface,
                        cached_animation_frame(breakable_object, 0, frame_index, 0),
                        tile_x,
                        tile_y);
                } else if (trigger_code >= 80) {
                    blit_anchored(
                        surface,
                        cached_composition(static_terrain, trigger_code - 80u, 0),
                        tile_x,
                        tile_y);
                }
    };

    const auto draw_trigger_layer = [&](dr::GameplayTriggerLayer wanted_layer) {
        for (int view_y = 0; view_y <= visible_rows; ++view_y) {
            for (int view_x = 0; view_x <= visible_columns; ++view_x) {
                const int map_x = camera_x + view_x;
                const int map_y = camera_y + view_y;
                if (map_x < 0 || map_y < 0 ||
                    map_x >= static_cast<int>(level.width) ||
                    map_y >= static_cast<int>(level.height)) {
                    continue;
                }
                const auto index = static_cast<std::size_t>(map_x) +
                    static_cast<std::size_t>(map_y) * level.width;
                draw_trigger_at(
                    wanted_layer,
                    index,
                    map_x,
                    map_y,
                    view_x * tile_size + camera_shift_x,
                    view_y * tile_size + camera_shift_y);
            }
        }
    };

    const auto draw_angkor_boss_openings = [&] {
        if (frame.menu.world_index != 0 ||
            frame.menu.archive_level_index != 8 ||
            angkor_boss_background == nullptr ||
            angkor_boss_background->compositions.size() <= 1) {
            return;
        }
        for (int lane = 0; lane < 3; ++lane) {
            const auto background_x =
                (10 + lane * (lane > 0 ? 3 : 2)) * tile_size - camera_pixel_x;
            if (background_x < board_width && background_x > -48 && camera_y > -80) {
                blit_anchored(
                    surface,
                    cached_composition(angkor_boss_background, 1, 0),
                    background_x,
                    216 - camera_pixel_y);
            }
        }
    };

    const auto draw_angkor_boss = [&] {
        if (!frame.menu.angkor_boss.active &&
            !frame.menu.angkor_boss.auxiliary_active) {
            return;
        }
        if (frame.menu.angkor_boss.active &&
            !frame.menu.angkor_boss.defeated &&
            angkor_boss != nullptr &&
            frame.menu.angkor_boss.animation < angkor_boss->animations.size()) {
            const auto animation_index = static_cast<std::size_t>(
                frame.menu.angkor_boss.animation);
            const auto& animation = angkor_boss->animations[animation_index];
            if (!animation.frames.empty()) {
                const auto frame_index = source_timed_animation_frame(
                    animation,
                    frame.menu.angkor_boss.animation_tick);
                const auto anchor_x = static_cast<int>(
                    frame.menu.angkor_boss.anchor_x) - camera_pixel_x;
                const auto anchor_y = static_cast<int>(
                    frame.menu.angkor_boss.anchor_y) - camera_pixel_y;
                // cGame.method_186() paints b0.f before the map tile pass.
                // PaintAFrame(..., flags=0) does not consume the animation
                // frame's x/y metadata. Those values are used by the Boss
                // state machine, not as a renderer offset.
                blit_anchored(
                    surface,
                    cached_animation_frame(
                        angkor_boss,
                        animation_index,
                        frame_index,
                        0),
                    anchor_x,
                    anchor_y);
            }
        }

        // cGame.field_323[4] is gen1.f entry 0. It is loaded by the same
        // special-resource bit as b0.f and is only painted during field_141.
        if (frame.menu.angkor_boss.auxiliary_active &&
            angkor_boss_auxiliary != nullptr &&
            frame.menu.angkor_boss.auxiliary_animation <
                angkor_boss_auxiliary->animations.size()) {
            const auto auxiliary_animation = static_cast<std::size_t>(
                frame.menu.angkor_boss.auxiliary_animation);
            const auto& auxiliary_anim =
                angkor_boss_auxiliary->animations[auxiliary_animation];
            if (!auxiliary_anim.frames.empty()) {
                const auto auxiliary_frame = source_timed_animation_frame(
                    auxiliary_anim,
                    frame.menu.angkor_boss.auxiliary_animation_tick);
                const auto lane_x = 10 + static_cast<int>(
                    frame.menu.angkor_boss.lane) *
                    (frame.menu.angkor_boss.lane > 0 ? 3 : 2);
                // The original PaintSprite path also passes flags=0, so the
                // animation frame metadata is not an extra screen offset.
                blit_anchored(
                    surface,
                    cached_animation_frame(
                        angkor_boss_auxiliary,
                        auxiliary_animation,
                        auxiliary_frame,
                        0),
                    (lane_x + 1) * tile_size - camera_pixel_x,
                    96 - camera_pixel_y);
            }
        }
    };
    const auto draw_tibet_boss = [&] {
        const auto& boss = frame.menu.tibet_boss;
        if (!boss.active || boss.phase == 15 || tibet_boss == nullptr ||
            boss.animation >= tibet_boss->animations.size()) {
            return;
        }
        const auto& animation = tibet_boss->animations[boss.animation];
        if (boss.animation_frame >= animation.frames.size()) {
            return;
        }
        const auto& mapping = animation.frames[boss.animation_frame];
        const int boss_x = static_cast<int>(boss.anchor_x) - camera_pixel_x;
        const int boss_y = 504 - camera_pixel_y;
        // cGame.method_183() paints the Snowman before the tile-object pass;
        // ApplyAnimOff() contributes the current frame's sprite offset.
        blit_anchored(
            surface,
            cached_animation_frame(
                tibet_boss,
                boss.animation,
                boss.animation_frame,
                0),
            boss_x + mapping.x,
            boss_y + mapping.y);
        if (boss.phase == 12 && mine != nullptr && !mine->animations.empty() &&
            !mine->animations[0].frames.empty()) {
            // cGame.method_183() layers gen0.f[3] animation 0 over the
            // Snowman, using frameCounter for both its frame and sweep.
            const auto& explosion = mine->animations[0];
            const auto explosion_frame = static_cast<std::size_t>(
                (frame.menu.gameplay_tick + 1) % explosion.frames.size());
            const auto sweep = static_cast<int>(
                ((frame.menu.gameplay_tick + 1) % 48u) *
                (static_cast<std::uint64_t>(std::max<std::int16_t>(
                    0, boss.phase_ticks)) % 48u) % 48u);
            blit_anchored(
                surface,
                cached_animation_frame(mine, 0, explosion_frame, 0),
                boss_x + sweep,
                boss_y + mapping.y + 24);
        }
    };
    const auto draw_bavaria_boss = [&] {
        // i.LVoid() case 5 / cGame.method_182(), including the phase-15 corpse.
        const auto& bavaria = frame.menu.bavaria_boss;
        if (bavaria.active && bavaria.phase != -1 && bavaria_boss != nullptr &&
            bavaria.animation < bavaria_boss->animations.size()) {
            const auto& animation = bavaria_boss->animations[bavaria.animation];
            if (bavaria.animation_frame < animation.frames.size()) {
                const auto& mapping = animation.frames[bavaria.animation_frame];
                const int boss_x = bavaria.anchor_x - camera_pixel_x;
                const int boss_y = 504 - camera_pixel_y + mapping.y;
                // ASpriteInstance.ApplyAnimOff() explicitly consumes these offsets.
                blit_anchored(
                    surface,
                    cached_animation_frame(
                        bavaria_boss, bavaria.animation, bavaria.animation_frame, 0),
                    boss_x + mapping.x,
                    boss_y);
                if (bavaria.phase == 12 && mine != nullptr && mine->animations.size() > 1 &&
                    !mine->animations[1].frames.empty()) {
                    // The source paints animation 0 but takes its index modulo
                    // animation 1's frame count. PaintAFrame adds no x/y offset.
                    const auto explosion_frame = static_cast<std::size_t>(
                        (frame.menu.gameplay_tick + 1u) % mine->animations[1].frames.size());
                    if (explosion_frame < mine->animations[0].frames.size()) {
                        const auto sweep = static_cast<int>(
                            ((frame.menu.gameplay_tick + 1u) % 48u) *
                            (static_cast<std::uint64_t>(std::max<std::int32_t>(
                                0, bavaria.phase_ticks)) % 48u) % 48u);
                        blit_anchored(
                            surface,
                            cached_animation_frame(mine, 0, explosion_frame, 0),
                            boss_x + sweep,
                            boss_y + 24);
                    }
                }
            }
        }
    };
    const auto draw_water_marker = [&](std::size_t tile, int tile_x, int tile_y) {
        if (tile >= level.trigger_tiles.size() || water_marker == nullptr ||
            water_marker->modules_by_palette.empty() ||
            water_marker->modules_by_palette.front().empty()) {
            return;
        }
        if ((level.trigger_tiles[tile] & 0xff) == 27) {
            // cGame.method_150() draws field_318[21][0] directly. The
            // composition has origin (0,6), so anchored composition rendering
            // would move the source marker six pixels above the tile anchor.
            surface.blit(
                water_marker->modules_by_palette.front().front(),
                tile_x,
                tile_y);
        }
    };
    const auto draw_color_barrier_base = [&](std::size_t tile, int tile_x, int tile_y) {
        if (tile >= level.base_tiles.size() || tile >= level.trigger_tiles.size() ||
            color_barrier == nullptr || color_barrier->compositions.size() < 5) {
            return;
        }
        const auto barrier = dr::color_barrier_cached_frame(
            level.base_tiles[tile],
            level.trigger_tiles[tile],
            frame.menu.color_switch_progress);
        if (barrier.composition >= 0) {
            blit_anchored(
                surface,
                cached_composition(
                    color_barrier,
                    static_cast<std::size_t>(barrier.composition),
                    barrier.palette),
                tile_x,
                tile_y);
        }
    };
    const auto draw_checkpoint_base = [&](std::size_t tile, int tile_x, int tile_y) {
        if (tile >= level.trigger_tiles.size() || checkpoint_marker == nullptr ||
            checkpoint_marker->compositions.size() < 8 ||
            !dr::checkpoint_base_drawn_before_objects(level.trigger_tiles[tile])) {
            return;
        }
        blit_anchored(
            surface,
            cached_composition(checkpoint_marker, 7, 0),
            tile_x,
            tile_y);
    };
    for (int view_y = 0; view_y <= visible_rows; ++view_y) {
        for (int view_x = 0; view_x <= visible_columns; ++view_x) {
            const int map_x = camera_x + view_x;
            const int map_y = camera_y + view_y;
            if (map_x < 0 || map_y < 0 ||
                map_x >= static_cast<int>(level.width) ||
                map_y >= static_cast<int>(level.height)) {
                continue;
            }
            const auto tile = static_cast<std::size_t>(map_x) +
                static_cast<std::size_t>(map_y) * level.width;
            const auto base = level.base_tiles[tile];
            const int tile_x = view_x * tile_size + camera_shift_x;
            const int tile_y = view_y * tile_size + camera_shift_y;
            const auto static_composition =
                dr::background_static_terrain_composition(base);
            if (static_composition >= 0) {
                blit_anchored(
                    surface,
                    cached_composition(
                        static_terrain,
                        static_cast<std::size_t>(static_composition),
                        0),
                    tile_x,
                    tile_y);
                draw_checkpoint_base(tile, tile_x, tile_y);
                draw_color_barrier_base(tile, tile_x, tile_y);
                draw_water_marker(tile, tile_x, tile_y);
                continue;
            }
            if (floor != nullptr) {
                surface.blit(*floor, tile_x, tile_y);
            } else {
                surface.fill(tile_x, tile_y, tile_size, tile_size, 0xFF16212Au);
            }
            draw_checkpoint_base(tile, tile_x, tile_y);
            draw_color_barrier_base(tile, tile_x, tile_y);
            draw_water_marker(tile, tile_x, tile_y);
        }
    }

    // i.aVoid(): the prologue seal occupies a 5x5 mosaic over the ordinary
    // terrain at world tiles (60..64, 2..6).
    if (frame.menu.story_prologue) {
        const auto* mosaic = find_sprite_blob(frame, "mmv.f", 0);
        for (int tile_y = 2; tile_y < 7; ++tile_y) {
            for (int tile_x = 60; tile_x < 65; ++tile_x) {
                blit_anchored(surface,
                    cached_composition(mosaic,
                        static_cast<std::size_t>(4 + (tile_y - 2) * 5 + tile_x - 60), 0),
                    tile_x * tile_size - camera_pixel_x,
                    tile_y * tile_size - camera_pixel_y);
            }
        }
    }

    // Composite Boss bodies and their death effects after the opaque floor,
    // before tile objects and the player. Angkor's openings follow its body.
    draw_angkor_boss();
    draw_tibet_boss();
    draw_bavaria_boss();
    draw_angkor_boss_openings();

    const auto draw_ice_beams = [&]() {
        const auto beam_endpoint_frame = [&]() -> std::size_t {
        if (ice_beam_effect == nullptr || ice_beam_effect->animations.size() <= 1 ||
            ice_beam_effect->animations[1].frames.empty()) {
            return 0;
        }
        return static_cast<std::size_t>((frame.menu.visual_tick >> 1u) %
            ice_beam_effect->animations[1].frames.size());
        }();
        for (const auto& beam : frame.ice_beams) {
        if (!beam.active() || beam.row_y >= static_cast<std::int16_t>(level.height)) {
            continue;
        }
        int start_x = static_cast<int>(beam.left_x) * tile_size - camera_pixel_x;
        int end_x = (static_cast<int>(beam.right_x) + 1) * tile_size - camera_pixel_x;
        int beam_offset_y = 0;
        bool left_has_emitter = false;
        bool right_has_emitter = false;
        const auto inspect_emitter = [&](int emitter_x, bool left_side) {
            if (emitter_x < 0 || emitter_x >= static_cast<int>(level.width)) {
                return;
            }
            const auto upper = static_cast<std::size_t>(emitter_x) +
                static_cast<std::size_t>(beam.row_y) * level.width;
            if (level.base_tiles[upper] != 48 ||
                (level.state_tiles[upper] & 8) == 0) {
                return;
            }
            if (left_side) {
                left_has_emitter = true;
                start_x -= tile_size / 2;
            } else {
                right_has_emitter = true;
                end_x += tile_size / 2;
            }
            if (beam.row_y + 1 >= static_cast<std::int16_t>(level.height)) {
                return;
            }
            const auto lower = upper + level.width;
            if (lower < frame.object_motions.size()) {
                const auto progress = static_cast<int>(
                    frame.object_motions[lower].progress);
                if ((level.state_tiles[lower] & 7) == 3) {
                    beam_offset_y = -progress;
                } else if (left_side) {
                    start_x += progress;
                } else {
                    end_x -= progress;
                }
            }
        };
        inspect_emitter(static_cast<int>(beam.left_x) - 1, true);
        inspect_emitter(static_cast<int>(beam.right_x) + 1, false);

        const int beam_y = static_cast<int>(beam.row_y) * tile_size -
            camera_pixel_y + 10 + beam_offset_y;
        surface.fill(start_x, beam_y, end_x - start_x + 1, 1, 0xFF1BC5FFu);
        surface.fill(start_x, beam_y + 2, end_x - start_x + 1, 1, 0xFF1BC5FFu);
        surface.fill(start_x, beam_y + 1, end_x - start_x + 1, 1, 0xFFD7F5FFu);
        if (!left_has_emitter) {
            blit_anchored(
                surface,
                cached_animation_frame(
                    ice_beam_effect, 1, beam_endpoint_frame, 0, 1),
                start_x,
                beam_y + 1);
        } else if (!right_has_emitter) {
            blit_anchored(
                surface,
                cached_animation_frame(
                    ice_beam_effect, 1, beam_endpoint_frame, 0),
                end_x,
                beam_y + 1);
        }
        }
    };

    // A two-cell ice emitter can still overlap the bottom edge while its
    // lower cell is below the ordinary pass, including its falling offset.
    for (int view_y = 0; view_y <= visible_rows + 2; ++view_y) {
        for (int view_x = 0; view_x <= visible_columns; ++view_x) {
            const int map_x = camera_x + view_x;
            const int map_y = camera_y + view_y;
            if (map_x < 0 || map_y < 0 ||
                map_x >= static_cast<int>(level.width) ||
                map_y >= static_cast<int>(level.height)) {
                continue;
            }
            const auto index = static_cast<std::size_t>(map_x) +
                static_cast<std::size_t>(map_y) * level.width;
            const auto base = level.base_tiles[index];
            const bool below_object_pass = view_y > visible_rows;
            if (below_object_pass && base != 48) {
                continue;
            }
            const int tile_x = view_x * tile_size + camera_shift_x;
            const int tile_y = view_y * tile_size + camera_shift_y;
            if (!below_object_pass) {
                draw_trigger_at(
                    dr::GameplayTriggerLayer::BeforeObjects,
                    index,
                    map_x,
                    map_y,
                    tile_x,
                    tile_y);
            }
            int object_offset_x = 0;
            int object_offset_y = 0;
            int sprite_anchor_offset_x = 0;
            int sprite_anchor_offset_y = 0;
            if (index < frame.object_motions.size()) {
                const auto& motion = frame.object_motions[index];
                const auto offset = dr::falling_object_motion_offset(
                    base,
                    index < level.state_tiles.size()
                        ? level.state_tiles[index]
                        : 0,
                    motion.phase,
                    motion.progress,
                    frame.menu.visual_tick);
                object_offset_x = offset.x;
                object_offset_y = offset.y;
                // cGame selects the boulder animation from the movement
                // state; it does not rotate the static composition every
                // frame. Keep the tile angle stable during vertical falls.
            }
            if (level.environment_tiles.size() == level.tile_count()) {
                const bool has_below = map_y + 1 < static_cast<int>(level.height);
                const auto below = has_below
                    ? index + level.width
                    : index;
                object_offset_y += dr::object_water_bob_offset(
                    base,
                    static_cast<std::uint16_t>(map_x),
                    frame.menu.visual_tick,
                    level.environment_tiles[index] != 0,
                    has_below && level.environment_tiles[below] != 0,
                    has_below ? level.base_tiles[below] : 0xffu);
            }

            const dr::RenderedSprite* sprite = nullptr;
            const auto trigger = index < level.trigger_tiles.size()
                ? level.trigger_tiles[index]
                : -1;
            if (dr::chest_hides_special_reward(base, trigger)) {
                // cGame.method_196() hides only base 2 while this chest is
                // still opening. Other chest contents remain on the object pass.
            } else if (base == 0) {
                // Static f120a terrain was already drawn by the cached
                // background pass, before dynamic objects reach this pass.
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto composition = static_cast<std::size_t>((state & 0x38) >> 3);
                sprite = cached_composition(world_objects, composition, 0);
            } else if (base == 1 || base == 2) {
                const auto frame_index = static_cast<std::size_t>((frame.menu.visual_tick & 63u) >> 1);
                const auto composition = frame_index < 4 ? frame_index : 0;
                sprite = cached_composition(common_diamonds, composition, base == 1 ? 0 : 1);
            } else if (base == 8 && static_bomb != nullptr &&
                       static_bomb->compositions.size() >= 2) {
                // cGame.method_192(): field_217=(frameCounter >> 1) & 1;
                // gen0.f[5] has no AFrame table, only the two PaintFrame
                // compositions selected by that counter.
                sprite = cached_composition(
                    static_bomb,
                    static_cast<std::size_t>((frame.menu.visual_tick >> 1u) & 1u),
                    0);
            } else if (base == 14 && base14_object != nullptr &&
                       !base14_object->modules_by_palette.empty()) {
                const auto& modules = base14_object->modules_by_palette.front();
                if (modules.size() >= 13 && index < frame.object_motions.size()) {
                    const auto state = index < level.state_tiles.size()
                        ? level.state_tiles[index]
                        : 0;
                    const auto direction = static_cast<std::uint8_t>(state & 7);
                    const auto progress = std::min<int>(
                        24,
                        static_cast<int>(frame.object_motions[index].progress));
                    constexpr int direction_x[5]{0, 0, -1, 0, 1};
                    constexpr int direction_y[5]{0, 1, 0, -1, 0};
                    const auto safe_direction = direction <= 4 ? direction : 0u;
                    const auto offset_x = progress * direction_x[safe_direction];
                    const auto offset_y = progress * direction_y[safe_direction];
                    const auto animation_tick = frame.menu.visual_tick >> 1u;

                    // i.ah()/cGame.method_201() draws the selected 24x24
                    // module at the tile origin, then adds the centered
                    // trailing blade module for the non-vertical poses.
                    const auto primary = (state & 8) == 0
                        ? static_cast<std::size_t>(animation_tick % 3u)
                        : static_cast<std::size_t>(2u - animation_tick % 3u);
                    surface.blit(
                        modules[primary],
                        tile_x + offset_x,
                        tile_y + offset_y);
                    if (safe_direction != 3) {
                        const auto blade_tick = static_cast<int>(animation_tick % 5u);
                        const auto blade = (state & 8) == 0
                            ? static_cast<std::size_t>(blade_tick + 3)
                            : static_cast<std::size_t>(blade_tick + 8);
                        const auto blade_x = (state & 8) == 0
                            ? tile_x + offset_x - (blade_tick << 2)
                            : tile_x + 12 + offset_x + blade_tick * 3;
                        const auto blade_y = tile_y + offset_y + 24;
                        const auto& image = modules[blade];
                        surface.blit(
                            image,
                            blade_x - image.width / 2,
                            blade_y - image.height / 2);
                    }
                }
            } else if (base == 10) {
                sprite = cached_composition(diggable_terrain, 0, 0);
            } else if (base == 11 && wall_crawler != nullptr &&
                       !wall_crawler->modules_by_palette.empty() &&
                       index < level.state_tiles.size() &&
                       index < frame.object_motions.size()) {
                const auto state = level.state_tiles[index];
                const auto destruction_frame = static_cast<std::size_t>(
                    (state & 0xf00) >> 8);
                const auto module_index = destruction_frame == 0
                    ? static_cast<std::size_t>((frame.menu.visual_tick >> 1u) % 3u)
                    : destruction_frame + 2u;
                const auto& modules = wall_crawler->modules_by_palette.front();
                if (destruction_frame < 4 && module_index < modules.size()) {
                    const auto direction = static_cast<std::uint8_t>(state & 7);
                    const auto progress = static_cast<int>(
                        frame.object_motions[index].progress);
                    switch (direction) {
                    case 1: object_offset_y += progress; break;
                    case 2: object_offset_x -= progress; break;
                    case 3: object_offset_y -= progress; break;
                    case 4: object_offset_x += progress; break;
                    default: break;
                    }
                    object_offset_x += 2;
                    object_offset_y += 2;
                    const bool reversed = (state & 16) != 0;
                    switch (direction) {
                    case 1: object_offset_x += reversed ? -4 : 4; break;
                    case 2: object_offset_y += reversed ? -4 : 4; break;
                    case 3: object_offset_x += reversed ? 4 : -4; break;
                    case 4: object_offset_y += reversed ? 4 : -4; break;
                    default: break;
                    }
                    surface.blit(
                        modules[module_index],
                        tile_x + object_offset_x,
                        tile_y + object_offset_y);
                }
            } else if (base == 16) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto below_is_knight_part = map_y + 1 < static_cast<int>(level.height) &&
                    level.base_tiles[
                        static_cast<std::size_t>(map_x) +
                        static_cast<std::size_t>(map_y + 1) * level.width] == 16;
                if (!below_is_knight_part && big_sword_knight != nullptr &&
                    !big_sword_knight->animations.empty()) {
                    auto animation_index = (state & 7) == 4 ? 1u : 0u;
                    if (animation_index >= big_sword_knight->animations.size()) {
                        animation_index = 0;
                    }
                    const auto& animation = big_sword_knight->animations[animation_index];
                    if (animation.frames.empty()) {
                        continue;
                    }
                    const auto progress = index < frame.object_motions.size()
                        ? frame.object_motions[index].progress
                        : 0u;
                    const auto animation_tick = static_cast<std::uint64_t>(
                        progress == 0
                            ? 0u
                            : std::min<unsigned int>(36u, 36u - progress));
                    const auto frame_index = source_timed_animation_frame(
                        animation, animation_tick);
                    const auto& mapping = animation.frames[frame_index];
                    sprite_anchor_offset_x = mapping.x;
                    sprite_anchor_offset_y = mapping.y;
                    sprite = cached_animation_frame(
                        big_sword_knight, animation_index, frame_index, 0);
                }
            } else if (base == 18 && color_switch != nullptr &&
                       !color_switch->animations.empty() &&
                       color_switch->animations.front().frames.size() >= 4) {
                const auto switch_frame = frame.menu.color_switch_progress == 0 ? 0u :
                    frame.menu.color_switch_progress == 9 ? 2u :
                    frame.menu.color_switch_direction < 0 ? 1u : 3u;
                sprite = cached_animation_frame(color_switch, 0, switch_frame, 0);
            } else if (base == 37) {
                // cGame.method_151(): base 37 paints field_320[27] animation
                // 2 frame 0, then method_157() paints field_320[30]
                // animation 1, and finally the state-dependent field_318[17]
                // module. Keep each layer explicit because one tile owns all
                // three images.
                if (ice_spikes != nullptr && ice_spikes->animations.size() > 2 &&
                    !ice_spikes->animations[2].frames.empty()) {
                    blit_anchored(
                        surface,
                        cached_animation_frame(ice_spikes, 2, 0, 0),
                        tile_x,
                        tile_y);
                }
                if (ice_web != nullptr && ice_web->animations.size() > 1 &&
                    !ice_web->animations[1].frames.empty()) {
                    const auto& animation = ice_web->animations[1];
                    const auto frame_index = source_timed_animation_frame(
                        animation,
                        frame.menu.visual_tick);
                    blit_anchored(
                        surface,
                        cached_animation_frame(ice_web, 1, frame_index, 0),
                        tile_x,
                        tile_y);
                }
                if (base37_overlay != nullptr &&
                    !base37_overlay->modules_by_palette.empty()) {
                    const auto& modules = base37_overlay->modules_by_palette.front();
                    if (!modules.empty()) {
                        const auto state = index < level.state_tiles.size()
                            ? level.state_tiles[index]
                            : 0;
                        const auto encoded_frame = std::max(0, state - 1) * 3 / 8;
                        const auto module_index = std::min<std::size_t>(
                            static_cast<std::size_t>(encoded_frame),
                            modules.size() - 1);
                        surface.blit(modules[module_index], tile_x, tile_y);
                    }
                }
            } else if ((base == 34 || base == 35) && color_barrier != nullptr &&
                       color_barrier->compositions.size() >= 5) {
                const auto barrier = dr::color_barrier_dynamic_frame(
                    base,
                    -1,
                    frame.menu.color_switch_progress);
                if (barrier.composition >= 0) {
                    sprite = cached_composition(
                        color_barrier,
                        static_cast<std::size_t>(barrier.composition),
                        barrier.palette);
                }
            } else if (base == 28 && retractable_spikes != nullptr &&
                       retractable_spikes->compositions.size() >= 4) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto spike = dr::retractable_spike_state(
                    frame.menu.gameplay_tick, state);
                const int extension = spike.extension_pixels;
                const int direction = spike.direction_y;
                const int first_composition = direction > 0 ? 0 : 3;
                const int segment_count = spike.occupied_tiles;
                for (int segment = 0; segment < segment_count; ++segment) {
                    const auto composition = first_composition + segment * direction;
                    if (composition < 0 ||
                        composition >= static_cast<int>(retractable_spikes->compositions.size())) {
                        continue;
                    }
                    blit_anchored(
                        surface,
                        cached_composition(
                            retractable_spikes,
                            static_cast<std::size_t>(composition),
                            0),
                        tile_x + 3,
                        tile_y + direction * (extension - segment * tile_size));
                }
                const int terrain_y = map_y + (direction > 0 ? -1 : 1);
                if (static_terrain != nullptr && terrain_y >= 0 &&
                    terrain_y < static_cast<int>(level.height)) {
                    const auto terrain_tile = static_cast<std::size_t>(map_x) +
                        static_cast<std::size_t>(terrain_y) * level.width;
                    const auto terrain_composition =
                        dr::background_static_terrain_composition(
                            level.base_tiles[terrain_tile]);
                    if (terrain_composition >= 0) {
                        blit_anchored(
                            surface,
                            cached_composition(
                                static_terrain,
                                static_cast<std::size_t>(terrain_composition),
                                0),
                            tile_x,
                            tile_y + (direction > 0 ? -tile_size : tile_size));
                    }
                }
            } else if (base == 21 && wasp != nullptr &&
                       index < level.state_tiles.size() &&
                       index < frame.object_motions.size()) {
                const auto state = level.state_tiles[index];
                const auto direction = static_cast<std::uint8_t>(state & 7);
                const auto progress = frame.object_motions[index].progress;
                if ((state & 8) != 0) {
                    const auto animation_index = direction == 2 ? 13u :
                        direction == 4 ? 12u : 14u;
                    if (animation_index < wasp->animations.size() &&
                        !wasp->animations[animation_index].frames.empty()) {
                        const auto& animation = wasp->animations[animation_index];
                        const auto frame_index = source_timed_animation_frame(
                            animation, progress);
                        const auto& mapping = animation.frames[frame_index];
                        sprite_anchor_offset_x = mapping.x;
                        sprite_anchor_offset_y = mapping.y;
                        sprite = cached_animation_frame(
                            wasp, animation_index, frame_index, 0);
                    }
                } else {
                    const auto composition = direction == 1 ? 2u :
                        direction == 2 ? 1u : 0u;
                    sprite = cached_composition(wasp, composition, 0);
                    switch (direction) {
                    case 1: object_offset_y = progress; break;
                    case 2: object_offset_x = -progress; break;
                    case 3: object_offset_y = -progress; break;
                    case 4: object_offset_x = progress; break;
                    default: break;
                    }
                }
            } else if (base == 30 && breakable_object != nullptr &&
                       !breakable_object->animations.empty() &&
                       index < level.state_tiles.size()) {
                const auto& animation = breakable_object->animations.front();
                const auto break_state = std::max(0, level.state_tiles[index]);
                const auto frame_index = std::min<std::size_t>(
                    static_cast<std::size_t>(std::max(0, break_state - 1) * 7 / 16),
                    animation.frames.size() - 1);
                sprite = cached_animation_frame(breakable_object, 0, frame_index, 0);
            } else if (base == 47 && ice_web != nullptr &&
                       !ice_web->animations.empty() &&
                       !ice_web->animations.front().frames.empty()) {
                // cGame draws field_320[30] animation 0 for the dynamic
                // base-47 object; animation 1 belongs to trigger 35.
                const auto& animation = ice_web->animations.front();
                const auto frame_index = source_timed_animation_frame(
                    animation, frame.menu.visual_tick);
                const auto& mapping = animation.frames[frame_index];
                sprite_anchor_offset_x = mapping.x;
                sprite_anchor_offset_y = mapping.y;
                sprite = cached_animation_frame(ice_web, 0, frame_index, 0);
            } else if (base == 46 && wasp != nullptr &&
                       index < level.state_tiles.size()) {
                const auto state = level.state_tiles[index];
                auto animation_index = static_cast<std::size_t>(state & 0x1f);
                if (animation_index >= wasp->animations.size()) {
                    animation_index = 0;
                }
                if (!wasp->animations[animation_index].frames.empty()) {
                    const auto animation_tick = static_cast<std::uint64_t>(
                        (state & 8160) >> 5);
                    const auto& animation = wasp->animations[animation_index];
                    const auto frame_index = animation_index == 8 || animation_index == 9
                        ? 0u
                        : source_timed_animation_frame(animation, animation_tick);
                    const auto& mapping = animation.frames[frame_index];
                    sprite_anchor_offset_x = mapping.x;
                    sprite_anchor_offset_y = animation_index == 8 || animation_index == 9
                        ? -static_cast<int>(frame.object_motions[index].progress)
                        : mapping.y;
                    sprite = cached_animation_frame(
                        wasp, animation_index, frame_index, 0);
                }
            } else if (base == 48 && ice_laser_body != nullptr &&
                       index < level.state_tiles.size()) {
                const auto state = level.state_tiles[index];
                if ((state & 8) == 0) {
                    const auto direction = state & 7;
                    const bool faces_right = (state & 16) == 0;
                    const auto turning = (faces_right && direction == 2) ||
                        (!faces_right && direction == 4);
                    const auto composition = turning ? 2u : faces_right ? 1u : 0u;
                    sprite = cached_composition(ice_laser_body, composition, 0);
                }
            } else if (base == 9 && index < level.state_tiles.size()) {
                const auto appearance = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(level.state_tiles[index]) >> 22u) &
                    0x3fu);
                const dr::SpriteBlob* frozen_blob = nullptr;
                switch (appearance) {
                case 33: frozen_blob = frozen_player; break;
                case 34: frozen_blob = frozen_diamond; break;
                case 35: frozen_blob = frozen_monkey; break;
                case 36: frozen_blob = frozen_wasp; break;
                case 37: frozen_blob = frozen_creature; break;
                case 39: frozen_blob = frozen_turtle; break;
                default: break;
                }
                sprite = cached_composition(frozen_blob, 0, 0);
                if (appearance == 33) {
                    object_offset_x += frame.menu.freeze_offset_x;
                    object_offset_y += frame.menu.freeze_offset_y;
                }
            } else if (base == 45 && monkey != nullptr &&
                       index < level.state_tiles.size()) {
                const auto state = level.state_tiles[index];
                auto animation_index = static_cast<std::size_t>(state & 0xf);
                if (animation_index >= monkey->animations.size()) {
                    animation_index = 0;
                }
                if (!monkey->animations[animation_index].frames.empty()) {
                    const auto& animation = monkey->animations[animation_index];
                    const auto animation_tick = static_cast<std::uint64_t>(
                        (state & 0x1fe000) >> 13);
                    const auto frame_index = source_timed_animation_frame(
                        animation, animation_tick);
                    const auto& mapping = animation.frames[frame_index];
                    const auto motion_progress = index < frame.object_motions.size()
                        ? static_cast<std::uint8_t>(frame.object_motions[index].progress)
                        : static_cast<std::uint8_t>(0);
                    const auto offset = dr::monkey_sprite_offset(
                        state,
                        trigger,
                        motion_progress,
                        mapping.x,
                        mapping.y);
                    // method_203() owns the complete base-45 offset. Do not
                    // retain the generic WindUp offset calculated above.
                    object_offset_x = 0;
                    object_offset_y = 0;
                    sprite_anchor_offset_x = offset.x;
                    sprite_anchor_offset_y = offset.y;
                    sprite = cached_animation_frame(
                        monkey, animation_index, frame_index, 0);
                }
            } else if (base == 49 && turtle != nullptr &&
                       index < level.state_tiles.size() &&
                       index < frame.object_motions.size()) {
                const auto state = level.state_tiles[index];
                const auto direction = static_cast<std::uint8_t>(state & 7);
                const auto stored_direction = static_cast<std::uint8_t>(
                    (state & 0x7000) >> 12);
                const auto empty_at = [&](int x, int y) {
                    return x >= 0 && y >= 0 && x < level.width && y < level.height &&
                        level.base_tiles[static_cast<std::size_t>(x) +
                            static_cast<std::size_t>(y) * level.width] == 0xff;
                };
                const bool horizontal_clear =
                    (stored_direction != 2 && stored_direction != 4 &&
                     direction != 2 && direction != 4) ||
                    empty_at(map_x - 1, map_y) || empty_at(map_x + 1, map_y);
                const bool vertical_clear =
                    (stored_direction != 1 && stored_direction != 3 &&
                     direction != 1 && direction != 3) ||
                    empty_at(map_x, map_y - 1) || empty_at(map_x, map_y + 1);
                auto animation_index = static_cast<std::size_t>(0);
                auto frame_index = static_cast<std::size_t>(0);
                if (horizontal_clear && vertical_clear) {
                    animation_index = direction == 1 || direction == 3
                        ? static_cast<std::size_t>(direction - 1)
                        : 0u;
                    if (animation_index >= turtle->animations.size()) {
                        animation_index = 0;
                    }
                    if (!turtle->animations[animation_index].frames.empty()) {
                        frame_index = static_cast<std::size_t>(
                            (frame.menu.visual_tick >> 1u) %
                            turtle->animations[animation_index].frames.size());
                    }
                } else {
                    animation_index = turtle->animations.size() > 1 ? 1u : 0u;
                }
                if (animation_index < turtle->animations.size() &&
                    !turtle->animations[animation_index].frames.empty()) {
                    const auto& mapping =
                        turtle->animations[animation_index].frames[frame_index];
                    sprite_anchor_offset_x = mapping.x;
                    sprite_anchor_offset_y = mapping.y;
                    sprite = cached_animation_frame(
                        turtle, animation_index, frame_index, 0);
                    const auto progress = static_cast<int>(
                        frame.object_motions[index].progress);
                    switch (direction) {
                    case 1: object_offset_y += progress; break;
                    case 2: object_offset_x -= progress; break;
                    case 3: object_offset_y -= progress; break;
                    case 4: object_offset_x += progress; break;
                    default: break;
                    }
                }
            } else if ((base == 19 || base == 43) && creature != nullptr) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto direction = static_cast<int>(state & 7);
                int animation_index = 0;
                if (frame.menu.world_index == 1) {
                    // Bavaria's 19/43 creatures only use idle and walking cycles 0/2.
                    animation_index = (state & 0xF8) != 0 ? 2 : 0;
                } else {
                    animation_index = (state & 0xF8) != 0 ? 4 : direction - 1;
                    if (animation_index < 0) {
                        animation_index = static_cast<int>((state & 0x7000) >> 12) - 1;
                    }
                }
                if (animation_index < 0) {
                    animation_index = 0;
                }
                auto animation = static_cast<std::size_t>(animation_index);
                if (animation >= creature->animations.size()) {
                    animation = 0;
                }
                if (!creature->animations[animation].frames.empty()) {
                    const auto frame_divisor = frame.menu.world_index == 1 ? 1u : 2u;
                    const auto frame_index = static_cast<std::size_t>(
                        (frame.menu.visual_tick / frame_divisor) %
                        creature->animations[animation].frames.size());
                    const auto& mapping = creature->animations[animation].frames[frame_index];
                    sprite_anchor_offset_x = mapping.x;
                    sprite_anchor_offset_y = mapping.y;
                    sprite = cached_animation_frame(
                        creature,
                        animation,
                        frame_index,
                        base == 43 ? 1u : creature_palette);
                    if (index < frame.object_motions.size()) {
                        const auto& motion = frame.object_motions[index];
                        // Hook pulls already use the generic motion offset.
                        if (motion.phase != dr::ObjectMotionPhase::PulledLeft &&
                            motion.phase != dr::ObjectMotionPhase::PulledRight) {
                            const auto progress = static_cast<int>(motion.progress);
                            switch (direction) {
                            case 1: object_offset_y += progress; break;
                            case 2: object_offset_x -= progress; break;
                            case 3: object_offset_y -= progress; break;
                            case 4: object_offset_x += progress; break;
                            default: break;
                            }
                        }
                    }
                }
            } else if (base == 22 || base == 23) {
                if (flame_jet != nullptr && !flame_jet->animations.empty() &&
                    !flame_jet->animations.front().frames.empty()) {
                    const auto& animation = flame_jet->animations.front();
                    const auto flame = dr::angkor_flame_state(frame.menu.gameplay_tick);
                    const auto frame_index = std::min<std::size_t>(
                        flame.animation_frame,
                        animation.frames.size() - 1);
                    const auto& mapping = animation.frames[frame_index];
                    const auto transform = static_cast<std::uint8_t>(base == 23 ? 1 : 0);
                    sprite = cached_animation_frame(flame_jet, 0, frame_index, 0, transform);
                    const int mapping_x = (transform & 1u) != 0 ? -mapping.x : mapping.x;
                    const int mapping_y = (transform & 2u) != 0 ? -mapping.y : mapping.y;
                    blit_anchored(
                        surface,
                        sprite,
                        tile_x + (base == 22 ? tile_size : 0) + mapping_x,
                        tile_y + mapping_y);
                    sprite = cached_composition(
                        flame_device,
                        base == 23 ? 0u : 1u,
                        0);
                }
            } else if (frame.menu.world_index == 0 &&
                       frame.menu.archive_level_index == 8 &&
                       base == 50) {
                // base 50 is the port's transient Boss shaft marker. It has
                // no corresponding ordinary cGame tile sprite.
            } else if (base == 32) {
                const auto state = index < level.state_tiles.size()
                    ? level.state_tiles[index]
                    : 0;
                const bool faces_right = (state & 1) != 0;
                const auto progress = index < frame.object_motions.size()
                    ? static_cast<float>(frame.object_motions[index].progress)
                    : 0.0f;
                const int progress_pixels = static_cast<int>(std::lround(progress));
                const int line_start = faces_right ? tile_x : tile_x + tile_size;
                const int line_end = faces_right
                    ? tile_x + tile_size - progress_pixels
                    : tile_x + progress_pixels;
                surface.fill(
                    std::min(line_start, line_end),
                    tile_y + 12,
                    std::abs(line_end - line_start) + 1,
                    1,
                    0xFFD3D7E7u);
                if (progress_pixels > 0 && player_blob != nullptr &&
                    !player_blob->modules_by_palette.empty()) {
                    const auto module = faces_right ? 0u : 1u;
                    const auto& modules =
                        player_blob->modules_by_palette[player_palette];
                    if (module < modules.size()) {
                        surface.blit(modules[module], line_end, tile_y + 10);
                    }
                }
            } else if (base == 36 && tibet_ice_trap != nullptr &&
                       !tibet_ice_trap->animations.empty()) {
                const auto state = index < level.state_tiles.size()
                    ? level.state_tiles[index]
                    : 0;
                const auto animation_index = state == 1 ? 1u : 0u;
                if (animation_index < tibet_ice_trap->animations.size() &&
                    !tibet_ice_trap->animations[animation_index].frames.empty()) {
                    const auto frame_index = static_cast<std::size_t>(
                        (frame.menu.gameplay_tick >> 1u) %
                        tibet_ice_trap->animations[animation_index].frames.size());
                    sprite = cached_animation_frame(
                        tibet_ice_trap, animation_index, frame_index, 0);
                }
            } else if (base == 44 && ice_spikes != nullptr &&
                       index < level.state_tiles.size() &&
                       index < frame.object_motions.size()) {
                const auto phase = static_cast<std::size_t>(
                    (level.state_tiles[index] & 0x38) >> 3);
                if (phase < ice_spikes->animations.size() &&
                    !ice_spikes->animations[phase].frames.empty()) {
                    const auto& animation = ice_spikes->animations[phase];
                    const auto progress = frame.object_motions[index].progress;
                    const auto frame_index = phase == 1
                        ? static_cast<std::size_t>(progress >> 1u) % animation.frames.size()
                        : phase == 3
                            ? 0u
                            : std::min<std::size_t>(progress, animation.frames.size() - 1);
                    sprite = cached_animation_frame(
                        ice_spikes, phase, frame_index, 0);
                }
            }

            if (sprite != nullptr) {
                blit_anchored(
                    surface,
                    sprite,
                    tile_x + object_offset_x + sprite_anchor_offset_x,
                    tile_y + object_offset_y + sprite_anchor_offset_y);
            }

        }
    }

    if (frame.menu.angkor_level5_active && angkor_level5_flame != nullptr &&
        angkor_level5_pillar != nullptr) {
        const auto& level5 = frame.menu;
        const auto draw_pillar = [&](int world_x, std::uint8_t transform) {
            const auto animation = std::min<std::size_t>(
                level5.angkor_level5_pillar_animation, 2u);
            if (animation >= angkor_level5_pillar->animations.size() ||
                angkor_level5_pillar->animations[animation].frames.empty()) {
                return;
            }
            const auto& source_animation = angkor_level5_pillar->animations[animation];
            const auto frame_index = animation == 1
                ? source_timed_animation_frame(
                      source_animation,
                      level5.angkor_level5_pillar_animation_tick)
                : timed_animation_frame(source_animation, frame.menu.visual_tick);
            const auto& mapping = source_animation.frames[frame_index];
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_pillar,
                    animation,
                    frame_index,
                    0,
                    transform),
                world_x - camera_pixel_x + mapping.x,
                42 * tile_size - camera_pixel_y + mapping.y);
        };

        // cGame.method_187() draws the two mirrored pillars at world x=10 and
        // x=14, anchored to y=42, only while the camera is in their corridor.
        if (camera_pixel_y + 0 < 1008 && camera_pixel_y + 0 > 592) {
            draw_pillar(10 * tile_size, 0);
            draw_pillar(14 * tile_size, 1);
        }

        if (level5.angkor_level5_flash_ticks > 10 &&
            angkor_level5_flash != nullptr &&
            !angkor_level5_flash->modules_by_palette.empty() &&
            angkor_level5_flash->modules_by_palette.front().size() >= 2) {
            const auto& flash_modules = angkor_level5_flash->modules_by_palette.front();
            for (int source_index = 3; source_index < 13; source_index += 2) {
                const auto divisor = 10 * (2 * source_index / 5 + 1);
                const auto particle_x =
                    ((divisor + static_cast<int>(frame.menu.visual_tick / divisor)) *
                     source_index) % std::max(1, board_width);
                const auto particle_y =
                    (board_height / divisor * static_cast<int>(frame.menu.visual_tick)) %
                    std::max(1, board_height);
                surface.blit(
                    flash_modules[static_cast<std::size_t>(source_index & 1)],
                    particle_x,
                    particle_y);
            }
        }

        const auto line_world_y = static_cast<int>(level.height) * tile_size -
            static_cast<int>(level5.angkor_level5_fire_line);
        if (level5.angkor_level5_fire_animation == 0 &&
            level5.angkor_level5_fire_line > 816 &&
            angkor_level5_flame->animations.size() > 1 &&
            !angkor_level5_flame->animations[1].frames.empty()) {
            const auto wall_y = line_world_y - camera_pixel_y + 20;
            for (int y = wall_y; y < board_height; y += tile_size) {
                for (int x = -tile_size; x < board_width; x += tile_size) {
                    const auto frame_index = static_cast<std::size_t>(
                        ((frame.menu.visual_tick >> 1u) +
                         static_cast<std::uint64_t>(x / tile_size) +
                         static_cast<std::uint64_t>(y / tile_size)) & 1u);
                    blit_anchored(
                        surface,
                        cached_animation_frame(
                            angkor_level5_flame, 1, frame_index, 0),
                        x,
                        y);
                }
            }
        }

        if (level5.angkor_level5_pillar_animation == 2 &&
            angkor_level5_flame->animations.size() > 2 &&
            !angkor_level5_flame->animations[2].frames.empty()) {
            const auto& center_animation = angkor_level5_flame->animations[2];
            const auto frame_index = timed_animation_frame(
                center_animation,
                frame.menu.visual_tick);
            const auto& mapping = center_animation.frames[frame_index];
            const auto center_x = 12 * tile_size - camera_pixel_x;
            const auto center_y = line_world_y - camera_pixel_y;
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_flame,
                    2,
                    frame_index,
                    0),
                center_x + mapping.x,
                center_y + mapping.y);
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_flame,
                    2,
                    frame_index,
                    0,
                    1),
                center_x + mapping.x,
                center_y + mapping.y);

            const auto pulse = static_cast<int>((frame.menu.visual_tick << 3u) % 160u);
            const auto red_amount = (frame.menu.visual_tick / 160u) % 2u == 0
                ? 160 - pulse
                : pulse;
            surface.blend_fill(
                0,
                0,
                board_width,
                board_height,
                0xFFFF0000u,
                static_cast<std::uint8_t>(std::clamp(red_amount / 3, 0, 80)));
        }
    }

    const auto draw_gameplay_effects = [&](SoftwareSurface& target, bool common_only) {
        for (const auto& effect : frame.gameplay_effects) {
        if (common_only && effect.kind != dr::GameplayEffectKind::Common) {
            continue;
        }
        const auto effect_x = static_cast<int>(effect.x) * tile_size - camera_pixel_x;
        const auto effect_y = static_cast<int>(effect.y) * tile_size - camera_pixel_y;
        const dr::SpriteBlob* blob = nullptr;
        std::size_t animation_index = 0;
        switch (effect.kind) {
        case dr::GameplayEffectKind::Common:
            blob = common_effects;
            animation_index = effect.animation;
            break;
        case dr::GameplayEffectKind::TerrainBreak:
            blob = diggable_terrain;
            break;
        case dr::GameplayEffectKind::EnemyDeath:
            blob = enemy_death_effect;
            break;
        case dr::GameplayEffectKind::ToolImpact:
            blob = ice_beam_effect;
            break;
        }
        if (blob == nullptr || animation_index >= blob->animations.size() ||
            blob->animations[animation_index].frames.empty()) {
            continue;
        }
        const auto& animation = blob->animations[animation_index];
        const auto source_tick = effect.kind == dr::GameplayEffectKind::EnemyDeath
            ? static_cast<std::size_t>(effect.age >> 1u)
            : static_cast<std::size_t>(effect.age);
        const auto effect_frame = effect.kind == dr::GameplayEffectKind::ToolImpact
            ? timed_animation_frame(animation, source_tick)
            : std::min<std::size_t>(source_tick, animation.frames.size() - 1);
        const auto& mapping = animation.frames[effect_frame];
        blit_anchored(
            target,
            cached_animation_frame(blob, animation_index, effect_frame, 0),
            effect_x + mapping.x,
            effect_y + mapping.y);
        }
    };

    // The seal's lit overlay belongs under the hero and the disappearance effect.
    if (frame.menu.story_prologue && frame.menu.player_y == 3 &&
        (frame.menu.player_x == 60 || frame.menu.player_x == 61)) {
        blit_anchored(surface,
            cached_composition(find_sprite_blob(frame, "mmv.f", 0), 1, 0),
            1440 - camera_pixel_x, 48 - camera_pixel_y);
    }

    std::optional<SoftwareSurface> raised_reward_scene;
    const bool player_visible = !frame.menu.prologue_player_hidden &&
        (frame.menu.player_invulnerability_ticks == 0 ||
         ((frame.menu.visual_tick >> 1u) & 1u) == 0);
    const bool player_burning = frame.menu.player_burn_ticks > 0 &&
        burnt_player_blob != nullptr && !burnt_player_blob->animations.empty();
    const auto* active_player_blob = player_burning ? burnt_player_blob : player_blob;
    if (!frame.menu.player_frozen && player_visible && active_player_blob != nullptr &&
        !active_player_blob->animations.empty()) {
        const auto requested_animation = frame.menu.player_animation;
        const auto animation_index = player_burning ? 0u : std::min<std::size_t>(
            requested_animation,
            active_player_blob->animations.size() - 1);
        const auto& animation = active_player_blob->animations[animation_index];
        if (!animation.frames.empty()) {
            const auto elapsed_animation_ticks = frame.menu.visual_tick >=
                    frame.menu.player_animation_started_at
                ? frame.menu.visual_tick - frame.menu.player_animation_started_at
                : 0;
            const auto frame_index = player_animation_frame(
                animation,
                requested_animation,
                elapsed_animation_ticks,
                frame.menu.player_action_ticks,
                frame.menu.chest_action_ticks,
                player_burning);
            // i.NVoid()/DVoid(): frame 0 of animation 47 redraws the hero,
            // reward and common effects on a black board, with the HUD intact.
            if (frame.menu.player_displaying_chest_reward && !player_burning &&
                requested_animation == 47 && frame_index == 0) {
                raised_reward_scene.emplace(board_width, board_height, 0xFF000000u);
            }
            const auto& mapping = animation.frames[frame_index];
            const auto palette = player_burning
                ? std::size_t{0}
                : player_palette;
            const auto* player = cached_animation_frame(
                active_player_blob, animation_index, frame_index, palette);
            const int player_tile_x = player_world_x - camera_pixel_x;
            const int player_tile_y = player_world_y - camera_pixel_y;
            blit_anchored(
                raised_reward_scene ? *raised_reward_scene : surface,
                player,
                player_tile_x + mapping.x,
                player_tile_y + mapping.y + player_water_bob_y);
        }
    }

    const auto draw_water = [&]() {
        if (water_blob == nullptr || water_blob->compositions.size() < 34 ||
            level.environment_tiles.size() != level.tile_count()) {
            return;
        }
        // cGame.field_393 advances only when a state-15 splash is painted;
        // ordinary visual ticks do not change this three-frame cursor.
        static std::uint8_t water_splash_phase = 0;
        auto splash_phase = water_splash_phase;
        for (int view_y = 0; view_y <= visible_rows; ++view_y) {
            for (int view_x = 0; view_x <= visible_columns; ++view_x) {
                const int map_x = camera_x + view_x;
                const int map_y = camera_y + view_y;
                if (map_x < 0 || map_y < 0 ||
                    map_x >= static_cast<int>(level.width) ||
                    map_y >= static_cast<int>(level.height)) {
                    continue;
                }
                const auto tile = static_cast<std::size_t>(map_x) +
                    static_cast<std::size_t>(map_y) * level.width;
                const int tile_x = view_x * tile_size + camera_shift_x;
                const int tile_y = view_y * tile_size + camera_shift_y;
                for (std::size_t segment = 0; segment < 3; ++segment) {
                    const auto state = dr::water_segment_state(
                        level.environment_tiles[tile],
                        static_cast<std::uint8_t>(segment));
                    if (state.flow_id == 0) {
                        continue;
                    }
                    const bool water_above = segment == 0 && map_y > 0 &&
                        level.environment_tiles[
                            static_cast<std::size_t>(map_x) +
                            static_cast<std::size_t>(map_y - 1) * level.width] > 0;
                    const auto direction = state.flow_id < frame.water_flow_directions.size()
                        ? frame.water_flow_directions[state.flow_id]
                        : std::int8_t{0};
                    const bool flow_slot_matches_segment =
                        state.flow_id < frame.water_flows.size() &&
                        frame.water_flows[state.flow_id].active &&
                        frame.water_flows[state.flow_id].x == map_x &&
                        frame.water_flows[state.flow_id].y == map_y &&
                        frame.water_flows[state.flow_id].segment == segment;
                    const bool current_mode7_cleanup_segment =
                        flow_slot_matches_segment &&
                        frame.water_flows[state.flow_id].mode == 7;
                    const auto plan = dr::water_segment_draw_plan(
                        level.environment_tiles[tile],
                        static_cast<std::uint8_t>(segment),
                        direction,
                        flow_slot_matches_segment,
                        current_mode7_cleanup_segment,
                        frame.menu.visual_tick,
                        water_above,
                        splash_phase);
                    if (plan.composition < 0 ||
                        static_cast<std::size_t>(plan.composition) >=
                            water_blob->compositions.size()) {
                        continue;
                    }
                    const auto* water_sprite = cached_composition(
                        water_blob,
                        static_cast<std::size_t>(plan.composition),
                        0);
                    if (water_sprite == nullptr) {
                        continue;
                    }
                    if (plan.clip_to_segment) {
                        surface.blit_clipped(
                            water_sprite->image,
                            tile_x + plan.x_offset - water_sprite->origin_x,
                            tile_y + plan.y_offset - water_sprite->origin_y,
                            tile_x,
                            tile_y + static_cast<int>(segment) * 8,
                            tile_size,
                            8);
                    } else {
                        blit_anchored(
                            surface,
                            water_sprite,
                            tile_x + plan.x_offset,
                            tile_y + plan.y_offset);
                    }
                    if (plan.advance_splash_phase) {
                        splash_phase = static_cast<std::uint8_t>(
                            (splash_phase + 1u) % 3u);
                        water_splash_phase = splash_phase;
                    }
                    if (plan.skip_remaining_segments) {
                        break;
                    }
                }
            }
        }
    };

    // cGame.method_153(): player, water, ice beams, then foreground.
    draw_water();
    draw_ice_beams();

    draw_trigger_layer(dr::GameplayTriggerLayer::AbovePlayer);

    // cGame.method_153() paints base-54 mine explosions in the second object
    // pass, after foreground objects. Keep them out of the ordinary object
    // pass above so they cannot be hidden by the player.
    if (mine != nullptr && !mine->animations.empty() &&
        !mine->animations.front().frames.empty()) {
        for (int view_y = 0; view_y <= visible_rows; ++view_y) {
            for (int view_x = 0; view_x <= visible_columns; ++view_x) {
                const int map_x = camera_x + view_x;
                const int map_y = camera_y + view_y;
                if (map_x < 0 || map_y < 0 ||
                    map_x >= static_cast<int>(level.width) ||
                    map_y >= static_cast<int>(level.height)) {
                    continue;
                }
                const auto index = static_cast<std::size_t>(map_x) +
                    static_cast<std::size_t>(map_y) * level.width;
                const auto base = level.base_tiles[index];
                if (dr::gameplay_object_layer(base) !=
                        dr::GameplayObjectLayer::AbovePlayer ||
                    index >= level.state_tiles.size()) {
                    continue;
                }
                const auto& animation = mine->animations.front();
                const auto elapsed = static_cast<std::uint64_t>(
                    std::max(0, level.state_tiles[index]));
                const auto frame_index = source_timed_animation_frame(
                    animation, elapsed);
                const auto& mapping = animation.frames[frame_index];
                blit_anchored(
                    surface,
                    cached_animation_frame(mine, 0, frame_index, 0),
                    view_x * tile_size + camera_shift_x + mapping.x,
                    view_y * tile_size + camera_shift_y + mapping.y);
            }
        }
    }

    // cGame.method_184(): the Angkor Boss death uses gen0.f entry 3,
    // animation 1. It advances by AFrame index (not frame duration) and
    // sweeps horizontally by frameCounter * field_181 modulo 48.
    if (frame.menu.angkor_boss.active &&
        frame.menu.angkor_boss.phase == 7 &&
        mine != nullptr && mine->animations.size() > 1 &&
        !mine->animations[1].frames.empty()) {
        const auto& explosion = mine->animations[1];
        const auto explosion_frame = static_cast<std::size_t>(
            (frame.menu.gameplay_tick + 1) % explosion.frames.size());
        const auto sweep = static_cast<int>(
            ((frame.menu.gameplay_tick + 1) % 48u) *
            (static_cast<std::uint64_t>(std::max<std::int16_t>(
                0, frame.menu.angkor_boss.phase_ticks)) % 48u) % 48u);
        const auto strike_offset = frame.menu.angkor_boss.damage_phase == 10
            ? 144
            : 0;
        blit_anchored(
            surface,
            cached_animation_frame(mine, 1, explosion_frame, 0),
            static_cast<int>(frame.menu.angkor_boss.anchor_x) -
                camera_pixel_x + sweep,
            static_cast<int>(frame.menu.angkor_boss.anchor_y) -
                camera_pixel_y - strike_offset);
    }

    // cGame.method_153() emits transient gameplay effects after the second
    // foreground/object pass, so they must also stay above the player.
    if (!raised_reward_scene) {
        draw_gameplay_effects(surface, false);
    }

    if (dr::chest_reward_visible(
            frame.menu.player_searching_chest,
            frame.menu.player_displaying_chest_reward,
            frame.menu.chest_reward_base.has_value())) {
        auto& reward_surface = raised_reward_scene ? *raised_reward_scene : surface;
        const int reward_x = player_world_x - camera_pixel_x;
        const int reward_y = player_world_y - camera_pixel_y - tile_size +
            player_water_bob_y;
        const auto reward = *frame.menu.chest_reward_base;
        const dr::DecodedImage* reward_module = nullptr;
        const dr::RenderedSprite* reward_sprite = nullptr;
        if (reward == 1 || reward == 2 || reward == 41) {
            reward_sprite = cached_composition(
                common_diamonds, 0, reward == 2 ? 1u : 0u);
        } else if ((reward == 4 || reward == 5) && key_items != nullptr) {
            const auto palette = reward == 4 ? 0u : 1u;
            if (palette < key_items->modules_by_palette.size() &&
                !key_items->modules_by_palette[palette].empty()) {
                reward_module = &key_items->modules_by_palette[palette].front();
            }
        } else if ((reward == 6 || reward == 7) && common_items != nullptr &&
                   !common_items->modules_by_palette.empty()) {
            const auto module = reward == 6 ? 0u : 1u;
            if (module < common_items->modules_by_palette.front().size()) {
                reward_module = &common_items->modules_by_palette.front()[module];
            }
        } else if ((reward == 24 || reward == 26 || reward == 27) &&
                   tool_items != nullptr && !tool_items->modules_by_palette.empty()) {
            const auto module = reward == 24 ? 0u : reward == 27 ? 1u : 2u;
            if (module < tool_items->modules_by_palette.front().size()) {
                reward_module = &tool_items->modules_by_palette.front()[module];
            }
        } else if (reward == 40 && water_potion != nullptr &&
                   !water_potion->modules_by_palette.empty() &&
                   !water_potion->modules_by_palette.front().empty()) {
            reward_module = &water_potion->modules_by_palette.front().front();
        } else if (reward == 42 && compass_item != nullptr &&
                   !compass_item->modules_by_palette.empty() &&
                   !compass_item->modules_by_palette.front().empty()) {
            reward_module = &compass_item->modules_by_palette.front().front();
        } else if (reward == 51) {
            reward_sprite = cached_composition(secret_item_51, 0, 0);
        } else if (reward == 52) {
            reward_sprite = cached_composition(secret_item_52, 0, 0);
        } else if (reward == 53) {
            reward_sprite = cached_composition(secret_item_53, 0, 0);
        }
        if (reward_module != nullptr) {
            reward_surface.blit(
                *reward_module,
                reward_x + (tile_size - reward_module->width) / 2,
                reward_y);
        } else if (reward_sprite != nullptr) {
            blit_anchored(reward_surface, reward_sprite, reward_x, reward_y);
        }
        if (reward == 41 && frame.menu.chest_reward_amount > 0 &&
            gameplay_ui != nullptr &&
            !gameplay_ui->modules_by_palette.empty() &&
            gameplay_ui->modules_by_palette.front().size() >= 10) {
            blit_ui_number_right(
                reward_surface,
                reward_x + tile_size,
                player_world_y - camera_pixel_y - 10 + player_water_bob_y,
                frame.menu.chest_reward_amount,
                gameplay_ui->modules_by_palette.front());
        }
    }
    if (raised_reward_scene) {
        draw_gameplay_effects(*raised_reward_scene, true);
    }

    // cGame's boss counter is field_182. Keep the original compact bar shape:
    // two-pixel border, twelve-pixel segments, and one segment per remaining
    // hit. It belongs to the gameplay surface, not the player HUD panel.
    if (frame.menu.angkor_boss.active &&
        frame.menu.angkor_boss.health > 0) {
        const auto boss_health = std::min<std::uint8_t>(
            frame.menu.angkor_boss.health,
            3);
        const auto boss_bar_width = static_cast<int>(boss_health) * 14 + 2;
        const auto boss_bar_left = (board_width - boss_bar_width) / 2;
        surface.fill(
            boss_bar_left,
            5,
            boss_bar_width,
            12,
            0xFF000000u);
        for (std::uint8_t segment = 0; segment < boss_health; ++segment) {
            surface.fill(
                boss_bar_left + 2 + static_cast<int>(segment) * 14,
                7,
                12,
                8,
                0xFF3BB78Fu);
        }
    }

    const auto& tibet = frame.menu.tibet_boss;
    if (tibet.active && tibet.phase != -1 && tibet.phase != 15 &&
        tibet.health > 0) {
        const auto boss_health = std::min<std::uint8_t>(tibet.health, 5);
        constexpr int boss_bar_width = 5 * 14 + 2;
        const auto boss_bar_left = (board_width - boss_bar_width) / 2;
        surface.fill(boss_bar_left, 5, boss_bar_width, 12, 0xFF000000u);
        for (std::uint8_t segment = 0; segment < boss_health; ++segment) {
            surface.fill(
                boss_bar_left + 2 + static_cast<int>(segment) * 14,
                7,
                12,
                8,
                0xFF3BB78Fu);
        }
    }

    const auto& bavaria = frame.menu.bavaria_boss;
    if (bavaria.active && bavaria.health > 0 && bavaria.phase != -1 &&
        bavaria.phase != 15 && bavaria.phase != 13 && bavaria.phase != 12) {
        // method_185(..., 4) keeps the bar's capacity fixed as health falls.
        constexpr int boss_bar_width = 4 * 14 + 2;
        const int boss_bar_left = (board_width - boss_bar_width) / 2;
        surface.fill(boss_bar_left, 5, boss_bar_width, 12, 0xFF000000u);
        for (int segment = 0; segment < std::min<int>(bavaria.health, 4); ++segment) {
            surface.fill(boss_bar_left + 2 + segment * 14, 7, 12, 8, 0xFF3BB78Fu);
        }
    }

    if (frame.menu.story_prologue && frame.menu.prologue_crossing_active &&
        !frame.story.active) {
        blit_anchored(surface,
            cached_animation_frame(find_sprite_blob(frame, "gen3.f", 0),
                0, static_cast<std::size_t>((frame.menu.visual_tick >> 1u) & 3u), 0),
            player_world_x - camera_pixel_x,
            player_world_y - camera_pixel_y - tile_size);
    }

    SoftwareSurface canvas(240, 320, 0xFF000000u);
    canvas.blit(raised_reward_scene ? *raised_reward_scene : surface, 0, 40);
    constexpr std::array<std::size_t, 3> worlds{1, 4, 64};
    if (!raised_reward_scene && frame.menu.world_index < worlds.size() &&
        !frame.menu.story_prologue && frame.menu.gameplay_tick < 60 &&
        !frame.story.active && !frame.menu.player_exiting) {
        const int remaining = 60 - static_cast<int>(frame.menu.gameplay_tick);
        const int x = remaining < 20 ? (remaining - 10) * 12 :
            remaining >= 50 ? (60 - remaining) * 16 : 120;
        paint_board_notice(hdc, canvas, frame, view->board, localized(frame, worlds[frame.menu.world_index]),
            x, 15, GameTextStyle::MenuMedium);
        paint_board_notice(hdc, canvas, frame, view->board, level_label(frame),
            240 - x, 50, GameTextStyle::MenuMedium);
    } else if (!raised_reward_scene && frame.menu.checkpoint_notice_active) {
        paint_board_notice(hdc, canvas, frame, view->board, localized(frame, 13), 120, -1);
    }
    if ((raised_reward_scene || !frame.story.has_black_bars()) &&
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
    if (!raised_reward_scene) {
        draw_story_surface(hdc, canvas, frame);
    }
    if (show_pause_menu(frame)) {
        const PauseMenuLayout menu(hdc, frame);
        paint_pause_menu(hdc, canvas, frame, menu);
        canvas.draw(hdc, 0, 0);
        paint_pause_menu_text(hdc, frame, menu);
        return;
    }
    canvas.draw(hdc, 0, 0);
    if (raised_reward_scene) {
        return;
    }
    if (frame.menu.combat_gate_message_ticks > 0) {
        draw_combat_gate_message(hdc, frame,
            RECT{left, top, left + board_width, top + board_height},
            localized(frame, frame.menu.combat_gate_message_text));
    }
    draw_story_text(hdc, frame, RECT{0, 0, 240, 320});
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
