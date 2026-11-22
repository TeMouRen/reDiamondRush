#include "world/level_session.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

#include "world/chest_rules.hpp"
#include "world/level_detail.hpp"
#include "player/animation_rules.hpp"

namespace dr {
using namespace detail;

bool GameplaySession::step_wind_foregrounds(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = false;
    if (min_x > max_x || min_y > max_y) {
        return false;
    }

    // cGame.ahVoid() scans the foreground layer from bottom to top. Its
    // trigger-35/37 handler is method_307(): the 18-pixel counter first
    // advances the wind column, then transfers an object into the cell above
    // when that cell already contains the wind foreground.
    for (std::uint16_t y = max_y;; --y) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto tile = index(x, y);
            const auto foreground = static_cast<std::uint8_t>(
                level_.trigger_tiles[tile] & 0xff);
            if (foreground != 35 && foreground != 37) {
                continue;
            }
            if (object_activity_ticks_[tile] == 0 || is_hook_target(tile)) {
                continue;
            }

            auto& activity = object_activity_ticks_[tile];
            activity = activity > kObjectStep
                ? static_cast<std::uint8_t>(activity - kObjectStep)
                : 0;
            // method_307() refreshes the current foreground cell after the
            // dispatch, keeping an active wind column alive for its next
            // six-pixel step.
            activity = kObjectActivityTicks;
            auto& motion = object_motions_[tile];
            if (motion.progress > 0) {
                motion.progress = motion.progress > kObjectStep
                    ? static_cast<std::uint8_t>(motion.progress - kObjectStep)
                    : 0;
                changed = true;
                continue;
            }

            if (y == 0 || y + 1 >= level_.height) {
                continue;
            }
            const auto above = index(x, static_cast<std::uint16_t>(y - 1));
            const auto below = index(x, static_cast<std::uint16_t>(y + 1));
            const auto above_foreground = static_cast<std::uint8_t>(
                level_.trigger_tiles[above] & 0xff);
            if (above_foreground != 34 && above_foreground != 37) {
                if (above_foreground != 35 &&
                    can_special_object_enter(x, static_cast<int>(y) - 1)) {
                    level_.trigger_tiles[above] = 35;
                    object_motions_[above].progress = kRockFallMotionUnits;
                    changed = true;
                }
            } else {
                level_.trigger_tiles[above] = 37;
                changed = true;
            }

            const auto current_base = level_.base_tiles[tile];
            const bool can_lift_object =
                level_.base_tiles[above] == kEmpty &&
                !(player_x_ == x && player_y_ == y - 1) &&
                above_foreground == 35 && current_base != 32 &&
                current_base != 21 && current_base != kEmpty;
            if (can_lift_object) {
                level_.base_tiles[above] = current_base;
                level_.state_tiles[above] =
                    (level_.state_tiles[tile] & ~7) | 1;
                object_motions_[above] = ObjectMotionState{
                    ObjectMotionPhase::WindUp,
                    kRockFallMotionUnits,
                    0,
                    0};
                object_activity_ticks_[above] = kObjectActivityTicks;
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                object_motions_[tile] = {};
                changed = true;
            }

            const auto below_foreground = static_cast<std::uint8_t>(
                level_.trigger_tiles[below] & 0xff);
            if (below_foreground != 35 &&
                level_.base_tiles[below] != 47) {
                level_.trigger_tiles[tile] = foreground == 37 ? 34 : -1;
                changed = true;
            }
            object_activity_ticks_[above] = kObjectActivityTicks;
            if (level_.base_tiles[tile] == kEmpty) {
                // This is field_335[x][y] after method_307() has moved the
                // object or left an empty wind segment behind it.
                object_motions_[tile].progress = kRockFallMotionUnits;
            }
            changed = true;
        }
        if (y == min_y) {
            break;
        }
    }
    return changed;
}

bool GameplaySession::retractable_spike_occupies(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return true;
    }
    for (std::uint16_t source_y = 0; source_y < level_.height; ++source_y) {
        for (std::uint16_t source_x = 0; source_x < level_.width; ++source_x) {
            const auto tile = index(source_x, source_y);
            if (level_.base_tiles[tile] != 28) {
                continue;
            }
            const auto spike = retractable_spike_state(
                world_ticks_, level_.state_tiles[tile]);
            for (int segment = 0; segment < spike.occupied_tiles; ++segment) {
                if (static_cast<int>(source_x) == x &&
                    static_cast<int>(source_y) +
                            segment * static_cast<int>(spike.direction_y) == y) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool GameplaySession::retractable_spike_blocks_player_entry(
    int x,
    int y) const noexcept {
    if (!in_bounds(x, y)) {
        return true;
    }

    // move() runs before step() advances the world tick, but Java computes
    // the spike timers for the current frame before its movement dispatch.
    const auto evaluation_tick = world_ticks_;
    const auto slow_extension =
        retractable_spike_state(evaluation_tick, 0).extension_pixels;
    const auto fast_extension =
        retractable_spike_state(evaluation_tick, 8).extension_pixels;
    if (slow_extension < 24 && fast_extension < 24) {
        return false;
    }

    for (const auto adjacent_y : {y - 1, y + 1}) {
        if (!in_bounds(x, adjacent_y)) {
            continue;
        }
        const auto tile = index(
            static_cast<std::uint16_t>(x),
            static_cast<std::uint16_t>(adjacent_y));
        if (level_.base_tiles[tile] != 28) {
            continue;
        }
        const auto state = level_.state_tiles[tile];
        if (fast_extension >= 24 ||
            (slow_extension >= 24 && (state & 8) == 0)) {
            return true;
        }
    }
    return false;
}

bool GameplaySession::step_breakable_objects(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    constexpr std::array<std::pair<int, int>, 4> kAdjacent{{
        {1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    bool changed = false;
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto tile = index(x, y);
            auto& trigger = level_.trigger_tiles[tile];
            if (trigger == kHammerHintMarker && object_activity_ticks_[tile] > 0) {
                const bool has_adjacent_wall = std::any_of(
                    kAdjacent.begin(), kAdjacent.end(), [this, x, y](const auto& offset) {
                        const auto [dx, dy] = offset;
                        return in_bounds(x + dx, y + dy) && level_.base_tiles[index(
                            static_cast<std::uint16_t>(x + dx),
                            static_cast<std::uint16_t>(y + dy))] == 30;
                    });
                if (!has_adjacent_wall) {
                    tool_hint_ = ToolHint::None;
                    clear_connected_trigger_group(tile, kToolHintTrigger);
                    changed = true;
                }
            }
            if ((trigger & 0xff) == 32 && object_activity_ticks_[tile] > 0) {
                // cGame.method_304() dispatches trigger 32 to method_315()
                // before it dispatches the base object in the same tile. The
                // eight breakup frames advance every other 20 Hz world tick.
                auto frame = static_cast<std::uint8_t>((trigger >> 8) & 0xff);
                if ((world_ticks_ & 1u) == 0) {
                    ++frame;
                }
                trigger = frame >= diggable_terrain_frames(level_.world_index)
                    ? -1
                    : static_cast<std::int32_t>(frame) << 8 | 32;
                object_activity_ticks_[tile] = kObjectActivityTicks;
                changed = true;
            }

            const auto base = level_.base_tiles[tile];
            if (level_.state_tiles[tile] <= 0) {
                continue;
            }
            if (base == 10) {
                // cGame.method_332(): clear the terrain, write trigger 32,
                // wake the full method_345() neighborhood, then leave the
                // cleared cell itself at field_336=24.
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                level_.trigger_tiles[tile] = 32;
                object_motions_[tile] = {};
                wake_object_physics_near(x, y);
                begin_water_reflow_at(x, y);
                object_activity_ticks_[tile] = kObjectActivityTicks;
                changed = true;
                continue;
            }
            if (base != 30 && base != 37) {
                continue;
            }
            const auto state = level_.state_tiles[tile];
            if (state == 4) {
                for (const auto [dx, dy] : kAdjacent) {
                    const auto neighbor_x = static_cast<int>(x) + dx;
                    const auto neighbor_y = static_cast<int>(y) + dy;
                    if (!in_bounds(neighbor_x, neighbor_y)) {
                        continue;
                    }
                    const auto neighbor = index(
                        static_cast<std::uint16_t>(neighbor_x),
                        static_cast<std::uint16_t>(neighbor_y));
                    if (level_.base_tiles[neighbor] == 30 &&
                        level_.state_tiles[neighbor] == 0) {
                        level_.state_tiles[neighbor] = 1;
                        object_activity_ticks_[neighbor] = kObjectActivityTicks;
                    }
                }
            }
            const auto removal_frame = base == 37 ? 8 : 16;
            if (state >= removal_frame) {
                if (base == 37) {
                    // bU_void()/method_330() checks adjacent water on the
                    // exact frame this water-blocking obstacle disappears.
                    begin_water_reflow_at(x, y);
                }
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = state + 1;
                object_motions_[tile] = {};
                // cGame.method_329()/method_330() call method_345() on the
                // exact frame the obstacle disappears. Without this wake,
                // a supported rock or diamond stays dormant until the hero
                // later enters its 3x3 neighborhood.
                wake_object_physics_near(x, y);
                object_activity_ticks_[tile] = kObjectActivityTicks;
            } else {
                ++level_.state_tiles[tile];
                object_activity_ticks_[tile] = kObjectActivityTicks;
            }
            changed = true;
        }
    }
    return changed;
}

bool GameplaySession::step_retractable_spikes() {
    bool changed = false;
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 28) {
                continue;
            }

            const auto spike = retractable_spike_state(
                world_ticks_, level_.state_tiles[tile]);
            const auto tip_y = static_cast<int>(y) +
                (static_cast<int>(spike.occupied_tiles) - 1) * spike.direction_y;
            if (!in_bounds(x, tip_y)) {
                continue;
            }
            const auto tip = index(x, static_cast<std::uint16_t>(tip_y));
            if (player_x_ == x && player_y_ == tip_y) {
                static_cast<void>(apply_damage(2));
                if (dead_) {
                    return true;
                }
            }

            const auto target = level_.base_tiles[tip];
            if (tip != tile && target != kEmpty && target != 28 && target != 32) {
                if (is_contact_enemy(target)) {
                    remove_enemy_with_effect(tip);
                } else {
                    level_.base_tiles[tip] = kEmpty;
                    level_.state_tiles[tip] = -1;
                    object_motions_[tip] = {};
                    spawn_effect(
                        GameplayEffectKind::TerrainBreak,
                        x,
                        static_cast<std::uint16_t>(tip_y),
                        0,
                        kTerrainEffectSteps);
                    // cGame's retractable-spike case only clears the target
                    // and starts its visual effect; it does not play snd[11].
                }
            }
            changed = true;
        }
    }
    return changed;
}

void GameplaySession::remove_ice_laser_pair(std::size_t tile) {
    if (tile >= level_.tile_count() || level_.base_tiles[tile] != 48) {
        return;
    }
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    std::size_t upper = tile;
    std::size_t lower = tile;
    if ((level_.state_tiles[tile] & 8) != 0) {
        if (y + 1 < level_.height) {
            lower = index(x, static_cast<std::uint16_t>(y + 1));
        }
    } else if (y > 0) {
        upper = index(x, static_cast<std::uint16_t>(y - 1));
    }
    if (level_.base_tiles[upper] == 48 &&
        (level_.state_tiles[upper] & 8) != 0) {
        const auto emitter = static_cast<std::size_t>(
            static_cast<std::uint32_t>(level_.state_tiles[upper]) >> 24u);
        if (emitter < ice_beams_.size()) {
            ice_beams_[emitter] = {};
        }
    }
    for (const auto part : {upper, lower}) {
        if (part < level_.tile_count() && level_.base_tiles[part] == 48) {
            level_.base_tiles[part] = kEmpty;
            level_.state_tiles[part] = -1;
            object_motions_[part] = {};
        }
    }
    spawn_effect(GameplayEffectKind::EnemyDeath, x, y, 0, kEnemyDeathEffectSteps);
}

void GameplaySession::clear_color_switch_target(std::size_t tile) {
    const auto base = level_.base_tiles[tile];
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    if (base == 0) {
        pending_events_.push_back(GameplayEvent::Break);
        spawn_effect(GameplayEffectKind::TerrainBreak, x, y, 0, kTerrainEffectSteps);
    } else if (base == 19 || base == 43 || base == 45 || base == 46 || base == 49) {
        remove_enemy_with_effect(tile);
    } else if (base == 48) {
        remove_ice_laser_pair(tile);
    }
    level_.trigger_tiles[tile] = -1;
    object_motions_[tile] = {};
}

bool GameplaySession::step_pressure_switches() {
    bool changed = false;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            const auto tile = index(x, y);
            auto& trigger = level_.trigger_tiles[tile];
            if ((trigger & 0xff) != 6) {
                continue;
            }

            auto state = trigger >> 8;
            if (state < 0) {
                continue;
            }
            const auto base = level_.base_tiles[tile];
            const bool supported_object =
                base == 0 || base == 1 || base == 8 || base == 9 ||
                base == 47 || base == 48;
            const bool object_pressed = supported_object &&
                object_motions_[tile].progress < 12;
            const bool player_pressed = player_x_ == x && player_y_ == y &&
                player_motion_ticks_ < 12;
            const bool pressed = object_pressed || player_pressed;
            const bool was_pressed = (state & 0x100) != 0;
            if (pressed == was_pressed) {
                continue;
            }

            const auto lock_id = static_cast<std::uint8_t>(state & 0xff);
            if (pressed) {
                state |= 0x100;
            } else {
                state &= ~0x100;
            }
            trigger = (state << 8) | 6;
            refresh_linked_doors(lock_id);
            changed = true;
        }
    }
    return changed;
}

bool GameplaySession::step_color_switch() {
    // DiamondRushSource advances the switch when ((aSInt >> 1) & 1) == 0.
    // Align the first C++ world tick with that starting phase residue without
    // treating world_ticks_ as a globally equivalent aSInt counter.
    const auto source_tick = world_ticks_ == 0 ? 0u : world_ticks_ - 1u;
    if (color_switch_direction_ == 0 || (source_tick & 2u) != 0 ||
        color_switch_advanced_tick_ == world_ticks_) {
        return false;
    }
    color_switch_advanced_tick_ = world_ticks_;
    color_switch_progress_ = static_cast<std::uint8_t>(
        static_cast<int>(color_switch_progress_) + color_switch_direction_);

    if (color_switch_progress_ == 5) {
        for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
            for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
                const auto tile = index(x, y);
                const auto trigger = level_.trigger_tiles[tile] & 0xff;
                bool transformed = false;
                if (trigger == 15 || trigger == 16) {
                    clear_color_switch_target(tile);
                    level_.base_tiles[tile] = trigger == 15 ? 34 : 35;
                    level_.state_tiles[tile] = 0;
                    transformed = true;
                } else if (level_.base_tiles[tile] == 34 ||
                           level_.base_tiles[tile] == 35) {
                    level_.trigger_tiles[tile] =
                        level_.base_tiles[tile] == 34 ? 15 : 16;
                    level_.base_tiles[tile] = kEmpty;
                    level_.state_tiles[tile] = -1;
                    object_motions_[tile] = {};
                    // cGame.method_397() runs after the barrier base becomes
                    // empty, so neighboring settled water can enter this
                    // newly opened cell in the same dispatcher frame.
                    begin_water_reflow_at(x, y);
                    transformed = true;
                }
                if (transformed) {
                    // i.q_void_int_int()/cGame.method_345() wakes the full
                    // 3x3 neighborhood for every barrier cell converted at
                    // switch progress 5. This lets a supported sleeping rock
                    // begin falling in the same dispatcher frame.
                    wake_object_physics_near(x, y);
                }
            }
        }
    }

    if (color_switch_progress_ == 0 || color_switch_progress_ == 9) {
        color_switch_direction_ = 0;
    }
    return true;
}

bool GameplaySession::step_ice_combat_objects(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = false;
    // cGame.method_304() dispatches the live map in one pass. In particular,
    // a projectile created at a later x/y coordinate is eligible immediately,
    // while one created behind the current cursor waits for the next frame.
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto tile = index(x, y);
            const auto base = level_.base_tiles[tile];
            if ((base != 46 && base != 21) ||
                object_activity_ticks_[tile] == 0) {
                continue;
            }
            auto& activity = object_activity_ticks_[tile];
            activity = activity > kObjectStep
                ? static_cast<std::uint8_t>(activity - kObjectStep)
                : 0;
            if (base == 46) {
                changed = step_ice_wasp_at(x, y) || changed;
            } else {
                changed = step_ice_projectile_at(x, y) || changed;
            }
        }
    }
    return changed;
}

void GameplaySession::initialize_ice_lasers() {
    struct RawEmitter final {
        std::uint16_t x;
        std::uint16_t y;
        std::int32_t state;
    };
    std::vector<RawEmitter> emitters;
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] == 48) {
                emitters.push_back(RawEmitter{x, y, level_.state_tiles[tile]});
            }
        }
    }

    ice_beams_.assign(emitters.size(), {});
    for (std::size_t emitter = 0; emitter < emitters.size(); ++emitter) {
        const auto [x, y, raw_state] = emitters[emitter];
        const auto lower = index(x, y);
        const auto upper = index(x, static_cast<std::uint16_t>(y - 1));
        level_.state_tiles[lower] = (raw_state & 7) == 4 ? 16 : 0;
        level_.base_tiles[upper] = 48;
        level_.state_tiles[upper] = static_cast<std::int32_t>(
            8u | (static_cast<std::uint32_t>(emitter) << 24u));

        const auto beam_x = static_cast<int>(x) +
            ((level_.state_tiles[lower] & 16) == 0 ? 1 : -1);
        if (!in_bounds(beam_x, static_cast<int>(y) - 1)) {
            continue;
        }
        const auto target = index(
            static_cast<std::uint16_t>(beam_x),
            static_cast<std::uint16_t>(y - 1));
        if (frozen_appearance(level_.base_tiles[target]) >= 0) {
            ice_beams_[emitter] = IceBeamState{
                static_cast<std::int16_t>(beam_x),
                static_cast<std::int16_t>(beam_x),
                static_cast<std::int16_t>(y - 1)};
        }
    }
}

void GameplaySession::reset_ice_beam_from_emitter(
    std::uint16_t x,
    std::uint16_t y) {
    const auto upper = index(x, y);
    if (level_.base_tiles[upper] != 48 ||
        (level_.state_tiles[upper] & 8) == 0 || y + 1 >= level_.height) {
        return;
    }
    const auto emitter = static_cast<std::size_t>(
        static_cast<std::uint32_t>(level_.state_tiles[upper]) >> 24u);
    if (emitter >= ice_beams_.size()) {
        return;
    }
    const auto lower = index(x, static_cast<std::uint16_t>(y + 1));
    if (level_.base_tiles[lower] != 48) {
        ice_beams_[emitter] = {};
        return;
    }

    const auto lower_state = level_.state_tiles[lower];
    int beam_x = x;
    switch (lower_state & 7) {
    // aiVoid()/aP() selects x-1 for low-nibble state 2; the shared source
    // branch applies the decrement after loading the current x.
    case 2: --beam_x; break;
    case 4: ++beam_x; break;
    default: beam_x += (lower_state & 16) == 0 ? 1 : -1; break;
    }
    if (!in_bounds(beam_x, y)) {
        ice_beams_[emitter] = {};
        return;
    }
    const auto target = index(static_cast<std::uint16_t>(beam_x), y);
    if (level_.base_tiles[target] != kEmpty) {
        ice_beams_[emitter] = {};
        return;
    }
    ice_beams_[emitter] = IceBeamState{
        static_cast<std::int16_t>(beam_x),
        static_cast<std::int16_t>(beam_x),
        static_cast<std::int16_t>(y)};
}

bool GameplaySession::step_ice_lasers() {
    std::vector<std::pair<std::uint16_t, std::uint16_t>> lowers;
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] == 48 &&
                (level_.state_tiles[tile] & 8) == 0) {
                lowers.emplace_back(x, y);
            }
        }
    }

    bool changed = false;
    for (const auto [x, y] : lowers) {
        const auto lower = index(x, y);
        if (level_.base_tiles[lower] != 48 ||
            (level_.state_tiles[lower] & 8) != 0) {
            continue;
        }
        // The hook advances its target's interpolation before this pass.
        // Leave that motion and the eventual fall to the hook until release.
        if (is_hook_target(lower)) {
            continue;
        }
        auto& state = level_.state_tiles[lower];
        auto& motion = object_motions_[lower];
        if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kObjectStep ? motion.progress - kObjectStep : 0);
            if (motion.progress == 0) {
                motion.phase = ObjectMotionPhase::Idle;
            }
            changed = true;
            continue;
        }

        // dVoid() commits the new facing only after the horizontal motion
        // has finished. The old facing selects the turning pose in transit.
        if ((state & 7) == 2) {
            state |= 16;
        } else if ((state & 7) == 4) {
            state &= ~16;
        }

        if (y + 1 >= level_.height) {
            state &= ~7;
            continue;
        }
        const auto below = index(x, static_cast<std::uint16_t>(y + 1));
        const bool player_below = x == player_x_ && y + 1 == player_y_;
        if (level_.base_tiles[below] == kEmpty && !player_below) {
            const auto upper = index(x, static_cast<std::uint16_t>(y - 1));
            const auto upper_state = level_.state_tiles[upper];
            level_.base_tiles[below] = 48;
            level_.state_tiles[below] = (state & ~7) | 3;
            object_motions_[below] = ObjectMotionState{
                ObjectMotionPhase::FallDown, 18, 0, 0};

            level_.base_tiles[lower] = 48;
            level_.state_tiles[lower] = upper_state | 8;
            object_motions_[lower] = {};
            level_.base_tiles[upper] = kEmpty;
            level_.state_tiles[upper] = -1;
            object_motions_[upper] = {};
            changed = true;
            continue;
        }
        if ((state & 7) == 3 && player_below) {
            static_cast<void>(apply_damage(2));
            changed = true;
        }
        state &= ~7;
    }

    for (std::uint16_t y = 0; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] == 48 &&
                (level_.state_tiles[tile] & 8) != 0) {
                reset_ice_beam_from_emitter(x, y);
            }
        }
    }
    return changed;
}

int GameplaySession::frozen_appearance(std::uint8_t base) noexcept {
    switch (base) {
    case 1: return 34;
    case 19:
    case 43: return 37;
    case 45: return 35;
    case 46: return 36;
    case 49: return 39;
    default: return -1;
    }
}

bool GameplaySession::ice_beam_can_cross(std::size_t tile) const noexcept {
    const auto base = level_.base_tiles[tile];
    return base == kEmpty || base == 31 || frozen_appearance(base) >= 0;
}

bool GameplaySession::freeze_object(std::size_t tile) {
    const auto base = level_.base_tiles[tile];
    const auto appearance = frozen_appearance(base);
    if (appearance < 0) {
        return false;
    }
    const auto original_state = static_cast<std::uint32_t>(level_.state_tiles[tile]);
    const auto preserve_base43 = base == 43 ? kFrozenOriginalBase43 : 0u;
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    wake_object_physics_near(x, y);
    level_.base_tiles[tile] = 9;
    level_.state_tiles[tile] = static_cast<std::int32_t>(
        (original_state & ~kFrozenAppearanceMask) |
        (static_cast<std::uint32_t>(appearance) << 22u) |
        preserve_base43);
    object_motions_[tile] = {};
    spawn_effect(GameplayEffectKind::Common, x, y, 1, kCommonEffectSteps);
    return true;
}

bool GameplaySession::freeze_player() {
    if (player_frozen_ || invulnerability_ticks_ > 0 || chest_tile_ ||
        entering_ || exiting_ || action_active_) {
        return false;
    }
    const auto tile = index(player_x_, player_y_);
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    player_frozen_ = true;
    ++level_hits_;
    freeze_inputs_remaining_ = kFreezeEscapeInputs;
    freeze_offset_x_ = 0;
    freeze_offset_y_ = 0;
    player_motion_ticks_ = 0;
    level_.base_tiles[tile] = 9;
    level_.state_tiles[tile] = static_cast<std::int32_t>(
        static_cast<std::uint32_t>(kFrozenPlayerAppearance) << 22u);
    object_motions_[tile] = {};
    object_activity_ticks_[tile] = kObjectActivityTicks;
    pending_events_.push_back(GameplayEvent::HeroHurt);
    return true;
}

void GameplaySession::consume_freeze_input(
    std::optional<MoveDirection> direction) {
    if (!player_frozen_ || freeze_inputs_remaining_ == 0) {
        return;
    }
    if (direction) {
        switch (*direction) {
        case MoveDirection::Left: freeze_offset_x_ = -5; break;
        case MoveDirection::Right: freeze_offset_x_ = 5; break;
        case MoveDirection::Up: freeze_offset_y_ = -5; break;
        case MoveDirection::Down: freeze_offset_y_ = 5; break;
        }
    }
    --freeze_inputs_remaining_;
    if (freeze_inputs_remaining_ != 0) {
        return;
    }

    const auto tile = index(player_x_, player_y_);
    if (static_cast<std::int8_t>(level_.trigger_tiles[tile] & 0xff) < 0) {
        level_.trigger_tiles[tile] = 32;
    }
    const auto appearance = static_cast<std::uint32_t>(level_.state_tiles[tile]) &
        kFrozenAppearanceMask;
    if (level_.base_tiles[tile] == 9 &&
        appearance == (static_cast<std::uint32_t>(kFrozenPlayerAppearance) << 22u)) {
        level_.base_tiles[tile] = kEmpty;
        level_.state_tiles[tile] = -1;
        object_motions_[tile] = {};
    }
    player_frozen_ = false;
    freeze_offset_x_ = 0;
    freeze_offset_y_ = 0;
    player_motion_ticks_ = 0;
    player_motion_started_tick_.reset();
    player_turning_ = false;
    hurt_ticks_ = 0;
    burn_ticks_ = 0;
    if (health_ == 0) {
        death_ticks_ = kDeathTransitionSteps;
        pending_events_.push_back(GameplayEvent::HeroDeath);
    }
    invulnerability_ticks_ = kDamageInvulnerabilitySteps;
}

bool GameplaySession::frozen_object_touches_beam(
    std::uint16_t x,
    std::uint16_t y) const noexcept {
    return std::any_of(
        ice_beams_.begin(),
        ice_beams_.end(),
        [x, y](const IceBeamState& beam) {
            return beam.active() && beam.row_y == static_cast<std::int16_t>(y) &&
                (beam.left_x - 1 == static_cast<std::int16_t>(x) ||
                 beam.right_x + 1 == static_cast<std::int16_t>(x));
        });
}

bool GameplaySession::thaw_frozen_object(std::size_t tile) {
    if (level_.base_tiles[tile] != 9) {
        return false;
    }
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    if (frozen_object_touches_beam(x, y)) {
        return true;
    }

    const auto state = static_cast<std::uint32_t>(level_.state_tiles[tile]);
    const auto appearance = static_cast<int>(
        (state & kFrozenAppearanceMask) >> 22u);
    const auto direction = static_cast<std::int32_t>(
        player_x_ == x && player_y_ + 1 == y ? 2 : 1);
    switch (appearance) {
    case 34:
        level_.base_tiles[tile] = 1;
        level_.state_tiles[tile] = 0;
        break;
    case 35:
        level_.base_tiles[tile] = 45;
        level_.state_tiles[tile] = 10;
        break;
    case 36:
        level_.base_tiles[tile] = 46;
        level_.state_tiles[tile] = 0;
        break;
    case 37:
        level_.base_tiles[tile] = (state & kFrozenOriginalBase43) != 0 ? 43 : 19;
        level_.state_tiles[tile] = direction | 0x78;
        break;
    case 39:
        level_.base_tiles[tile] = 49;
        level_.state_tiles[tile] = direction;
        break;
    default:
        return true;
    }
    object_motions_[tile] = {};
    return true;
}

bool GameplaySession::step_ice_beams() {
    bool changed = false;
    for (auto& beam : ice_beams_) {
        if (!beam.active()) {
            continue;
        }
        const auto old_left = beam.left_x;
        const auto old_right = beam.right_x;
        while (beam.left_x > 0) {
            const auto next = index(
                static_cast<std::uint16_t>(beam.left_x - 1),
                static_cast<std::uint16_t>(beam.row_y));
            if (!ice_beam_can_cross(next)) {
                break;
            }
            --beam.left_x;
        }
        while (beam.right_x + 1 < static_cast<std::int16_t>(level_.width)) {
            const auto next = index(
                static_cast<std::uint16_t>(beam.right_x + 1),
                static_cast<std::uint16_t>(beam.row_y));
            if (!ice_beam_can_cross(next)) {
                break;
            }
            ++beam.right_x;
        }
        changed = changed || beam.left_x != old_left || beam.right_x != old_right;
        for (auto x = beam.left_x; x <= beam.right_x; ++x) {
            const auto tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(beam.row_y));
            changed = freeze_object(tile) || changed;
            if (player_x_ == static_cast<std::uint16_t>(x) &&
                player_y_ == static_cast<std::uint16_t>(beam.row_y)) {
                changed = freeze_player() || changed;
            }
        }
    }
    return changed;
}


bool GameplaySession::step_falling_icicles() {
    constexpr std::int32_t kPhaseMask = 0x38;
    constexpr std::int32_t kWarningPhase = 1 << 3;
    constexpr std::int32_t kFallingPhase = 3 << 3;
    constexpr std::int32_t kShatterPhase = 4 << 3;
    constexpr std::uint8_t kShatterFrames = 3;

    bool changed = false;
    for (std::uint16_t y = level_.height; y-- > 0;) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 44) {
                continue;
            }

            auto& state = level_.state_tiles[tile];
            auto& motion = object_motions_[tile];
            const auto phase = state & kPhaseMask;
            if (phase == 0) {
                const bool tibet_boss_icicle = is_tibet_boss() &&
                    y == 15 && x >= 14 && x <= 21;
                if (tibet_boss_icicle) {
                    const auto column_delay = static_cast<std::uint64_t>(21 - x);
                    if (tibet_boss_.icicle_impact_tick == 0 ||
                        world_ticks_ < tibet_boss_.icicle_impact_tick + column_delay) {
                        continue;
                    }
                    for (auto scan_y = static_cast<std::uint16_t>(y + 1);
                         scan_y < level_.height;
                         ++scan_y) {
                        const auto obstacle = level_.base_tiles[index(x, scan_y)];
                        if (player_y_ == scan_y || obstacle >= 80 || obstacle == 30 ||
                            obstacle == 34 || obstacle == 35 || obstacle == 0) {
                            state = (state & ~kPhaseMask) | kWarningPhase;
                            motion.progress = 10;
                            changed = true;
                            break;
                        }
                    }
                    continue;
                }
                if (player_x_ != x || y + 1 >= level_.height) {
                    continue;
                }
                bool player_below = false;
                for (auto scan_y = static_cast<std::uint16_t>(y + 1);
                     scan_y < level_.height;
                     ++scan_y) {
                    if (player_y_ == scan_y) {
                        player_below = true;
                        break;
                    }
                    const auto obstacle = level_.base_tiles[index(x, scan_y)];
                    if (obstacle != kEmpty &&
                        (obstacle >= 80 || obstacle == 30 || obstacle == 34 ||
                         obstacle == 35 || obstacle == 0)) {
                        break;
                    }
                }
                if (player_below) {
                    state = (state & ~kPhaseMask) | kWarningPhase;
                    motion.progress = 10;
                    changed = true;
                }
                continue;
            }

            if (phase == kWarningPhase) {
                if (motion.progress > 0) {
                    --motion.progress;
                }
                if (motion.progress == 0) {
                    level_.trigger_tiles[tile] = 34;
                    state = (state & ~0x3f) | kFallingPhase | 3;
                    motion = {};
                }
                changed = true;
                continue;
            }

            if (phase == kFallingPhase) {
                if (motion.progress > 0) {
                    motion.progress = static_cast<std::uint8_t>(
                        motion.progress > 5 ? motion.progress - 5 : 0);
                    changed = true;
                    continue;
                }
                if (y + 1 >= level_.height) {
                    state = (state & ~0x3f) | kShatterPhase;
                    motion = {};
                    changed = true;
                    continue;
                }

                const auto below = index(x, static_cast<std::uint16_t>(y + 1));
                bool shatter = false;
                if (player_x_ == x && player_y_ == y + 1) {
                    static_cast<void>(apply_damage(1));
                    shatter = true;
                } else {
                    const auto target = level_.base_tiles[below];
                    // method_314 treats packed water as a collision even
                    // when the base layer is empty. The icicle shatters at
                    // the surface instead of transferring into the water.
                    if (target != kEmpty ||
                        level_.environment_tiles[below] != 0) {
                        shatter = true;
                        switch (target) {
                        case 10:
                            level_.base_tiles[below] = kEmpty;
                            level_.state_tiles[below] = -1;
                            object_motions_[below] = {};
                            level_.trigger_tiles[below] = 32;
                            wake_object_physics_near(
                                x, static_cast<std::uint16_t>(y + 1));
                            object_activity_ticks_[below] = kObjectActivityTicks;
                            shatter = false;
                            break;
                        case 19:
                        case 43:
                        case 45:
                        case 46:
                        case 49:
                            remove_enemy_with_effect(below);
                            break;
                        case 21:
                            shatter = false;
                            break;
                        case 18: {
                            // i.bVoid() delegates this impact to dBoolean();
                            // the switch is driven by the active water mode,
                            // even though the icicle still shatters below.
                            const auto player_trigger =
                                level_.trigger_tiles[index(player_x_, player_y_)] & 0xff;
                            if (water_controller_.dispatcher_mode == 3 &&
                                color_switch_direction_ == 0 &&
                                player_trigger != 15 && player_trigger != 16) {
                                color_switch_direction_ =
                                    color_switch_progress_ == 0 ? 1 : -1;
                                pending_events_.push_back(GameplayEvent::Switch);
                            }
                            break;
                        }
                        case 30:
                            level_.state_tiles[below] = 1;
                            pending_events_.push_back(GameplayEvent::Break);
                            break;
                        default:
                            pending_events_.push_back(GameplayEvent::Boulder);
                            break;
                        }
                    }
                }

                if (shatter) {
                    state = (state & ~0x3f) | kShatterPhase;
                    motion = {};
                    changed = true;
                    continue;
                }

                const auto moved_state = state;
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                object_motions_[tile] = {};
                level_.base_tiles[below] = 44;
                level_.state_tiles[below] = moved_state;
                object_motions_[below] = ObjectMotionState{
                    ObjectMotionPhase::IceFall, 19, 0, 0};
                changed = true;
                continue;
            }

            if (phase == kShatterPhase && (world_ticks_ & 1u) == 0) {
                ++motion.progress;
                if (motion.progress >= kShatterFrames) {
                    level_.base_tiles[tile] = kEmpty;
                    level_.state_tiles[tile] = -1;
                    motion = {};
                }
                changed = true;
            }
        }
    }
    return changed;
}

bool GameplaySession::step_mines() {
    bool changed = false;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 54) {
                continue;
            }

            auto& state = level_.state_tiles[tile];
            const auto elapsed = static_cast<std::uint8_t>(
                std::max(0, state) + 1);
            if (elapsed >= kMineAnimationSteps) {
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                object_motions_[tile] = {};
                // i.aV() calls kVoid(x,y) on the end frame before returning;
                // wake the complete 3x3 neighborhood even though the source
                // mine layer has already been cleared.
                wake_object_physics_near(x, y);
                changed = true;
                continue;
            }

            if (elapsed == 1) {
                pending_events_.push_back(GameplayEvent::Mine);
                // The source plays the mine sound and immediately calls
                // kVoid(x,y), which refreshes activity for all nine cells.
                wake_object_physics_near(x, y);
            } else if (elapsed == kMineAnimationSteps / 2) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const auto target_x = static_cast<int>(x) + dx;
                        const auto target_y = static_cast<int>(y) + dy;
                        if (!in_bounds(target_x, target_y)) {
                            continue;
                        }
                        const auto target = index(
                            static_cast<std::uint16_t>(target_x),
                            static_cast<std::uint16_t>(target_y));
                        switch (level_.base_tiles[target]) {
                        case 8:
                            level_.base_tiles[target] = 54;
                            level_.state_tiles[target] = 0;
                            object_motions_[target] = {};
                            wake_object_physics_near(
                                static_cast<std::uint16_t>(target_x),
                                static_cast<std::uint16_t>(target_y));
                            break;
                        case 10:
                            // DiamondRushSource/i.java:13271 only falls
                            // through from player-layer 10 when xByte == 3.
                            // The source water dispatcher maps that idle value
                            // to structured dispatcher mode 3; active flow,
                            // pool, cleanup, and reflow modes leave the cell
                            // state untouched.
                            if (water_controller_.dispatcher_mode != 3) {
                                break;
                            }
                            [[fallthrough]];
                        case 30:
                        case 37:
                            level_.state_tiles[target] = 1;
                            wake_object_physics_near(
                                static_cast<std::uint16_t>(target_x),
                                static_cast<std::uint16_t>(target_y));
                            break;
                        case 16:
                        case 19:
                        case 43:
                        case 49:
                            remove_enemy_with_effect(target);
                            break;
                        default:
                            break;
                        }
                        if (player_x_ == static_cast<std::uint16_t>(target_x) &&
                            player_y_ == static_cast<std::uint16_t>(target_y)) {
                            // cGame.method_317() calls method_61(1,64,0)
                            // for every cell in the mine blast.
                            static_cast<void>(apply_burn_damage(1));
                        }
                    }
                }
            }

            state = elapsed;
            object_motions_[tile].progress = 24;
            // aV() writes cByteArrArr[source] = 24 after every non-end
            // branch, overriding the source cell's 48 written by kVoid.
            object_activity_ticks_[tile] = kObjectActivityTicks;
            changed = true;
        }
    }
    return changed;
}

bool GameplaySession::step_tibet_ice_traps() {
    bool changed = false;
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 36) {
                continue;
            }
            const auto above = index(x, static_cast<std::uint16_t>(y - 1));
            auto& state = level_.state_tiles[tile];
            if (state == 0) {
                if (level_.base_tiles[above] == 11) {
                    state = 1;
                    advance_combat_gate();
                    changed = true;
                }
                continue;
            }
            if (player_x_ == x && player_y_ == y - 1) {
                // cGame.method_318() uses the state64 damage path.
                static_cast<void>(apply_burn_damage(1));
                if (dead_) {
                    return true;
                }
            }
            changed = true;
        }
    }
    return changed;
}

}  // namespace dr
