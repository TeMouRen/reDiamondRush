#include "render/win_board.hpp"

#include "world/chest_rules.hpp"
#include "render/animation_timing.hpp"

#include <array>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace dr::win {

void BoardPainter::draw_objects() {
    const auto* world_objects = find_sprite_blob(frame, world_pack, 0);
    const auto* tibet_ice_trap = find_sprite_blob(frame, "gen0.f", 8);
    const auto* flame_device = find_sprite_blob(frame, "gen0.f", 9);
    const auto* flame_jet = find_sprite_blob(frame, "gen1.f", 0);
    const auto* base14_object = find_sprite_blob(frame, "gen1.f", 2);
    const auto* retractable_spikes = find_sprite_blob(frame, "gen1.f", 1);
    const auto* big_sword_knight = find_sprite_blob(frame, "gen1.f", 3);
    const auto* wall_crawler = find_sprite_blob(frame, "gen1.f", 4);
    const auto* color_switch = find_sprite_blob(frame, "gen3.f", 9);
    // cGame.loadGenSprite(5) stores gen0.f entry 5 in field_320[58].
    // method_192() selects its two static compositions for base 8.
    const auto* static_bomb = find_sprite_blob(frame, "gen0.f", 5);
    // base 37 is a composite: gen2.f entry 5 is the state overlay loaded as
    // field_318[17] by loadGenSprite(25).
    const auto* base37_overlay = find_sprite_blob(frame, "gen2.f", 5);
    const auto* monkey = find_sprite_blob(frame, "gen3.f", 5);
    const auto* wasp = find_sprite_blob(frame, "gen3.f", 7);
    const auto* turtle = find_sprite_blob(frame, "gen4.f", 1);
    const auto* ice_laser_body = find_sprite_blob(frame, "gen3.f", 2);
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
    // A two-cell ice emitter can still overlap the bottom edge while its
    // lower cell is below the ordinary pass, including its falling offset.
    each_tile([&](const VisibleTile& tile) {
        const auto [index, map_x, map_y, tile_x, tile_y, below_object_pass] = tile;
        const auto base = level.base_tiles[index];
        if (below_object_pass && base != 48) {
            return;
        }
        if (!below_object_pass) {
            draw_trigger(GameplayTriggerLayer::BeforeObjects, tile);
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
                    return;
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
                   !breakable_object->animations.front().frames.empty() &&
                   index < level.state_tiles.size()) {
            const auto& animation = breakable_object->animations.front();
            const auto break_state = std::max(0, level.state_tiles[index]);
            const auto frame_index = std::min<std::size_t>(
                static_cast<std::size_t>(std::max(0, break_state - 1) * 7 / 16),
                animation.frames.size() - 1);
            sprite = cached_animation_frame(breakable_object, 0, frame_index, breakable_palette);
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
    }, 2);
}

void BoardPainter::draw_mine_explosions() {
    // cGame.method_153() paints base-54 mine explosions in the second object
    // pass, after foreground objects. Keep them out of the ordinary object
    // pass above so they cannot be hidden by the player.
    if (mine == nullptr || mine->animations.empty() ||
        mine->animations.front().frames.empty()) {
        return;
    }
    each_tile([&](const VisibleTile& tile) {
        const auto index = tile.index;
        const auto tile_x = tile.tile_x;
        const auto tile_y = tile.tile_y;
        const auto base = level.base_tiles[index];
        if (dr::gameplay_object_layer(base) !=
                dr::GameplayObjectLayer::AbovePlayer ||
            index >= level.state_tiles.size()) {
            return;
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
            tile_x + mapping.x,
            tile_y + mapping.y);
    });
}

} // namespace dr::win
