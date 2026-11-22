#include "render/win_board.hpp"

#include "world/chest_rules.hpp"
#include "player/animation_rules.hpp"
#include "render/animation_timing.hpp"

#include <string>
#include <string_view>

namespace dr::win {

namespace {

const DecodedImage* key_item_image(const FrameState& frame, std::uint8_t item) {
    const auto* keys = find_sprite_blob(frame, "gen0.f", 2);
    const auto palette = item == 4 ? 0u : 1u;
    if (keys != nullptr && palette < keys->modules_by_palette.size() &&
        !keys->modules_by_palette[palette].empty()) {
        return &keys->modules_by_palette[palette].front();
    }
    return nullptr;
}

} // namespace

BoardPainter::BoardPainter(const FrameState& next_frame, const render::GameBoardView& view)
    : frame(next_frame),
      level(*frame.active_level),
      board_width(view.board.right - view.board.left),
      board_height(view.board.bottom - view.board.top),
      visible_columns(view.visible_columns),
      visible_rows(view.visible_rows),
      player_world_x(view.player_world_x),
      player_world_y(view.player_world_y),
      camera_pixel_x(view.camera_pixel_x),
      camera_pixel_y(view.camera_pixel_y),
      camera_x(camera_tile(camera_pixel_x)),
      camera_y(camera_tile(camera_pixel_y)),
      camera_shift_x(camera_x * tile_size - camera_pixel_x),
      camera_shift_y(camera_y * tile_size - camera_pixel_y),
      surface(board_width, board_height, 0xFF101820u),
      world_pack(std::to_string(frame.menu.world_index) + ".f"),
      diggable_terrain(find_sprite_blob(frame, world_pack, 1)),
      static_terrain(find_sprite_blob(frame, world_pack, 2)),
      common_diamonds(find_sprite_blob(frame, "cm.f", 2)),
      checkpoint_marker(find_sprite_blob(frame, "cm.f", 6)),
      ice_spikes(find_sprite_blob(frame, "gen3.f", 4)),
      ice_web(find_sprite_blob(frame, "gen2.f", 3)),
      color_barrier(find_sprite_blob(frame, "gen2.f", 4)),
      breakable_object(find_sprite_blob(frame, "gen0.f", 7)),
      breakable_palette(frame.menu.world_index == 2 ? 1u : 0u),
      mine(find_sprite_blob(frame, "gen0.f", 3)),
      ice_beam_effect(find_sprite_blob(frame, "gen4.f", 0)),
      player_blob(find_sprite_blob(frame, "o.f", 0)),
      exit_arrows(find_sprite_blob(frame, "cm.f", 0)),
      door_segments(find_sprite_blob(frame, "cm.f", 1)),
      red_chest(find_sprite_blob(frame, "gen2.f", 2)),
      blue_chest(find_sprite_blob(frame, "gen3.f", 3)),
      key_locks(find_sprite_blob(frame, "gen2.f", 8)),
      gen3_objects(find_sprite_blob(frame, "gen3.f", 0)),
      pressure_switch(find_sprite_blob(frame, "gen2.f", 9)),
      player_palette(player_blob == nullptr || player_blob->modules_by_palette.empty()
          ? 0u : std::min<std::size_t>(player_palette_for_max_health(frame.menu.player_max_health),
              player_blob->modules_by_palette.size() - 1)) {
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
}

const RenderedSprite* BoardPainter::animation_frame(
    const SpriteBlob* blob, std::size_t animation, std::size_t palette) const {
    if (blob == nullptr || animation >= blob->animations.size() ||
        blob->animations[animation].frames.empty()) {
        return nullptr;
    }
    const auto frame_index = timed_animation_frame(
        blob->animations[animation], frame.menu.visual_tick);
    return cached_animation_frame(blob, animation, frame_index, palette);
}

void BoardPainter::draw_terrain() {
    const auto* climb_floor_modules = find_sprite_blob(frame, world_pack, 3);
    const auto* water_marker = find_sprite_blob(frame, "gen0.f", 6);
    const dr::DecodedImage* floor = nullptr;
    if (climb_floor_modules != nullptr &&
        !climb_floor_modules->modules_by_palette.empty() &&
        !climb_floor_modules->modules_by_palette.front().empty()) {
        floor = &climb_floor_modules->modules_by_palette.front().front();
    }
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
    each_tile([&](const VisibleTile& tile) {
        const auto index = tile.index;
        const auto tile_x = tile.tile_x;
        const auto tile_y = tile.tile_y;
        const auto base = level.base_tiles[index];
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
        } else if (floor != nullptr) {
            surface.blit(*floor, tile_x, tile_y);
        } else {
            surface.fill(tile_x, tile_y, tile_size, tile_size, 0xFF16212Au);
        }
        draw_checkpoint_base(index, tile_x, tile_y);
        draw_color_barrier_base(index, tile_x, tile_y);
        draw_water_marker(index, tile_x, tile_y);
    });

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
}

void BoardPainter::draw_lit_seal() {
    // The seal's lit overlay belongs under the hero and the disappearance effect.
    if (frame.menu.story_prologue && frame.menu.player_y == 3 &&
        (frame.menu.player_x == 60 || frame.menu.player_x == 61)) {
        blit_anchored(surface,
            cached_composition(find_sprite_blob(frame, "mmv.f", 0), 1, 0),
            1440 - camera_pixel_x, 48 - camera_pixel_y);
    }
}

void BoardPainter::draw_player() {
    const auto* burnt_player_blob = find_sprite_blob(frame, "o.f", 1);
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
            const int player_x = player_world_x - camera_pixel_x + mapping.x;
            const int player_y = player_world_y - camera_pixel_y + mapping.y +
                player_water_bob_y;
            blit_anchored(
                raised_reward_scene ? *raised_reward_scene : surface,
                player,
                player_x,
                player_y);
            // cGame.method_160(): the held key uses the hero anchor on pose 0.
            if (!player_burning && (requested_animation == 17 || requested_animation == 18) &&
                frame_index == 0 && frame.menu.held_unlock_key) {
                if (const auto* key = key_item_image(frame, *frame.menu.held_unlock_key)) {
                    surface.blit(*key, player_x, player_y - 12);
                }
            }
        }
    }
}

void BoardPainter::draw_tool_hint() {
    if (raised_reward_scene) {
        return;
    }
    std::string_view icon;
    switch (frame.menu.player_tool_hint) {
    case ToolHint::None:
        return;
    case ToolHint::Question:
        icon = "..###.."
               ".#...#."
               ".....#."
               "...##.."
               "...#..."
               "......."
               "...#...";
        break;
    case ToolHint::Hammer:
        icon = ".###..."
               "#####.."
               "#####.."
               "...##.."
               "....##."
               ".....##"
               "......#";
        break;
    case ToolHint::Hook:
        icon = "......#"
               ".....#."
               "....#.."
               "....#.."
               "#...#.."
               "#...#.."
               ".###...";
        break;
    }

    constexpr auto outline = 0xFF14363Du;
    constexpr auto face = 0xFFE4F1D7u;
    const int x = player_world_x - camera_pixel_x + tile_size / 2 - 7;
    const int y = player_world_y - camera_pixel_y + player_water_bob_y - 23;
    surface.fill(x + 2, y, 11, 13, outline);
    surface.fill(x, y + 2, 15, 9, outline);
    surface.fill(x + 1, y + 2, 13, 9, face);
    surface.fill(x + 3, y + 1, 9, 11, face);
    surface.fill(x + 5, y + 12, 5, 2, outline);
    surface.fill(x + 6, y + 12, 3, 1, face);
    surface.fill(x + 7, y + 14, 1, 1, outline);
    for (std::size_t pixel = 0; pixel < icon.size(); ++pixel) {
        if (icon[pixel] == '#') {
            surface.fill(x + 4 + static_cast<int>(pixel % 7),
                y + 3 + static_cast<int>(pixel / 7), 1, 1, outline);
        }
    }
}

void BoardPainter::draw_water() {
    const auto* water_blob = find_sprite_blob(frame, "gen2.f", 6);
    if (water_blob == nullptr || water_blob->compositions.size() < 34 ||
        level.environment_tiles.size() != level.tile_count()) {
        return;
    }
    // cGame.field_393 advances only when a state-15 splash is painted;
    // ordinary visual ticks do not change this three-frame cursor.
    static std::uint8_t water_splash_phase = 0;
    auto splash_phase = water_splash_phase;
    each_tile([&](const VisibleTile& tile) {
        const auto index = tile.index;
        const auto map_x = tile.map_x;
        const auto map_y = tile.map_y;
        const auto tile_x = tile.tile_x;
        const auto tile_y = tile.tile_y;
        for (std::size_t segment = 0; segment < 3; ++segment) {
            const auto state = dr::water_segment_state(
                level.environment_tiles[index],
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
                level.environment_tiles[index],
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
    });
}

void BoardPainter::draw_ice_beams() {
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
}

void BoardPainter::draw_effects(SoftwareSurface& target, bool common_only) {
    const auto* enemy_death_effect = find_sprite_blob(frame, "cm.f", 3);
    const auto* common_effects = find_sprite_blob(frame, "cm.f", 7);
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
}

void BoardPainter::draw_effects_and_reward(const SpriteBlob* gameplay_ui) {
    const auto* common_items = find_sprite_blob(frame, "cm.f", 4);
    const auto* tool_items = find_sprite_blob(frame, "gen1.f", 9);
    const auto* water_potion = find_sprite_blob(frame, "gen2.f", 7);
    const auto* compass_item = find_sprite_blob(frame, "gen3.f", 1);
    const auto* secret_item_51 = find_sprite_blob(frame, "mmv.f", 2);
    const auto* secret_item_52 = find_sprite_blob(frame, "mmv.f", 1);
    const auto* secret_item_53 = find_sprite_blob(frame, "mmv.f", 3);
    // cGame.method_153() emits transient gameplay effects after the second
    // foreground/object pass, so they must also stay above the player.
    if (!raised_reward_scene) {
        draw_effects(surface, false);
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
        } else if (reward == 4 || reward == 5) {
            reward_module = key_item_image(frame, reward);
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
        draw_effects(*raised_reward_scene, true);
    }
}

void BoardPainter::draw_prologue_crossing() {
    if (frame.menu.story_prologue && frame.menu.prologue_crossing_active &&
        !frame.story.active) {
        blit_anchored(surface,
            cached_animation_frame(gen3_objects,
                0, static_cast<std::size_t>((frame.menu.visual_tick >> 1u) & 3u), 0),
            player_world_x - camera_pixel_x,
            player_world_y - camera_pixel_y - tile_size);
    }
}

} // namespace dr::win
