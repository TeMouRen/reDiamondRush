#pragma once

#include "render/board_layers.hpp"
#include "render/win_render_private.hpp"

namespace dr::win {

class BoardPainter {
public:
    BoardPainter(const FrameState& frame, const render::GameBoardView& view);

    void draw_terrain();
    void draw_bosses();
    void draw_objects();
    void draw_angkor_boss_side_flames();
    void draw_angkor_traps(bool wide_view);
    void draw_lit_seal();
    void draw_player();
    void draw_water();
    void draw_ice_beams();
    void draw_foreground();
    void draw_effects_and_reward(const SpriteBlob* gameplay_ui);
    void draw_tool_hint();
    void draw_prologue_crossing();
    [[nodiscard]] const SoftwareSurface& image() const {
        return raised_reward_scene ? *raised_reward_scene : surface;
    }
    [[nodiscard]] bool has_raised_reward() const { return raised_reward_scene.has_value(); }

private:
    struct VisibleTile {
        std::size_t index;
        int map_x, map_y;
        int tile_x, tile_y;
        bool below_view;
    };

    template<class Draw>
    void each_tile(Draw draw, int extra_rows = 0) const {
        for (int y = 0; y <= visible_rows + extra_rows; ++y) {
            const int map_y = camera_y + y;
            if (map_y < 0 || map_y >= static_cast<int>(level.height)) continue;
            for (int x = 0; x <= visible_columns; ++x) {
                const int map_x = camera_x + x;
                if (map_x < 0 || map_x >= static_cast<int>(level.width)) continue;
                draw(VisibleTile{
                    static_cast<std::size_t>(map_x) + static_cast<std::size_t>(map_y) * level.width,
                    map_x, map_y, x * tile_size + camera_shift_x, y * tile_size + camera_shift_y,
                    y > visible_rows});
            }
        }
    }

    static constexpr int tile_size = render::GameBoardView::kTileSize;
    static int camera_tile(int pixel) {
        return pixel >= 0 ? pixel / tile_size : (pixel - tile_size + 1) / tile_size;
    }

    void draw_effects(SoftwareSurface& target, bool common_only);
    void draw_mine_explosions();
    void draw_trigger(GameplayTriggerLayer wanted_layer, const VisibleTile& tile);
    void draw_angkor_boss();
    void draw_tibet_boss();
    void draw_bavaria_boss();
    void draw_angkor_boss_openings();
    void draw_angkor_death_effect();
    [[nodiscard]] const RenderedSprite* animation_frame(
        const SpriteBlob* blob, std::size_t animation, std::size_t palette = 0) const;

    const FrameState& frame;
    const WorldLevel& level;
    const int board_width, board_height;
    const int visible_columns, visible_rows;
    const int player_world_x, player_world_y;
    const int camera_pixel_x, camera_pixel_y;
    const int camera_x, camera_y;
    const int camera_shift_x, camera_shift_y;
    SoftwareSurface surface;
    std::optional<SoftwareSurface> raised_reward_scene;
    const std::string world_pack;
    const SpriteBlob* const diggable_terrain;
    const SpriteBlob* const static_terrain;
    const SpriteBlob* const common_diamonds;
    const SpriteBlob* const checkpoint_marker;
    const SpriteBlob* const ice_spikes;
    const SpriteBlob* const ice_web;
    const SpriteBlob* const color_barrier;
    const SpriteBlob* const breakable_object;
    const unsigned breakable_palette;
    const SpriteBlob* const mine;
    const SpriteBlob* const ice_beam_effect;
    const SpriteBlob* const player_blob;
    const SpriteBlob* const exit_arrows;
    const SpriteBlob* const door_segments;
    const SpriteBlob* const red_chest;
    const SpriteBlob* const blue_chest;
    const SpriteBlob* const key_locks;
    const SpriteBlob* const gen3_objects;
    const SpriteBlob* const pressure_switch;
    const std::size_t player_palette;
    int player_water_bob_y = 0;
};

} // namespace dr::win
