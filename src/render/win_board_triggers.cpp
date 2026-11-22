#include "render/win_board.hpp"

#include "world/chest_rules.hpp"
#include "render/animation_timing.hpp"

namespace dr::win {

void BoardPainter::draw_trigger(GameplayTriggerLayer wanted_layer, const VisibleTile& tile) {
    const auto index = tile.index;
    const auto map_x = tile.map_x;
    const auto map_y = tile.map_y;
    const auto tile_x = tile.tile_x;
    const auto tile_y = tile.tile_y;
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
            ? 1u + static_cast<std::size_t>((frame.menu.gameplay_tick >> 2u) % 6u)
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
        // cGame.method_134 uses the archive level for the sign art, even
        // when the actual exit movement points in a different direction.
        const auto stage = level.archive_level_index;
        const bool left_arrow =
            (level.world_index == 0 && (stage == 4 || stage == 7)) ||
            (level.world_index == 1 && stage == 8) ||
            (level.world_index == 2 && (stage == 1 || stage == 2 || stage == 6 || stage == 7));
        surface.blit(
            exit_arrows->modules_by_palette.front()[left_arrow ? 1 : 0],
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
            cached_animation_frame(breakable_object, 0, frame_index, breakable_palette),
            tile_x,
            tile_y);
    } else if (trigger_code >= 80) {
        blit_anchored(
            surface,
            cached_composition(static_terrain, trigger_code - 80u, 0),
            tile_x,
            tile_y);
    }
}

void BoardPainter::draw_foreground() {
    each_tile([&](const VisibleTile& tile) {
        draw_trigger(GameplayTriggerLayer::AbovePlayer, tile);
    });
    draw_mine_explosions();
    draw_angkor_death_effect();
}

} // namespace dr::win
