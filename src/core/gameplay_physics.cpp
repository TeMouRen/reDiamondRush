#include "core/gameplay_session.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

#include "core/chest_rules.hpp"
#include "core/gameplay_session_detail.hpp"
#include "core/player_animation_rules.hpp"

namespace dr {
using namespace detail;

bool GameplaySession::can_accept_object(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    const auto trigger_value = level_.trigger_tiles[tile];
    const auto trigger = static_cast<std::uint8_t>(trigger_value & 0xff);
    // cGame.method_310(): this predicate is used by movable-object
    // interactions, not by the rock dispatcher (method_309()).
    return trigger != 14 && trigger != 33 && trigger != 4 && trigger != 32 &&
        (trigger != 7 || ((trigger_value >> 8) & 0xf0) != 0);
}

bool GameplaySession::can_rock_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    // cGame.method_309() is the rock/diamond destination test. It is
    // deliberately different from method_310(), which is used by the
    // player's movable-object interactions: ordinary rocks may enter a
    // normal empty tile even when its linked door state is still closed.
    const auto trigger_code = static_cast<std::uint8_t>(
        level_.trigger_tiles[tile] & 0xff);
    return trigger_code != 14 && trigger_code != 33 &&
        trigger_code != 5 && trigger_code != 28;
}

bool GameplaySession::can_special_object_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto base = level_.base_tiles[tile];
    const auto signed_base = static_cast<std::int8_t>(base);
    const auto trigger = static_cast<std::uint8_t>(
        level_.trigger_tiles[tile] & 0xff);
    // cGame.method_308(): this is the broad destination predicate used by
    // the base-47 post-dispatch, not the empty-tile predicates 309/310.
    return signed_base < 80 && signed_base != 30 && signed_base != 10 &&
        signed_base != 37 && signed_base != 34 && signed_base != 35 &&
        trigger != 14 && trigger != 33 &&
        trigger != 15 && trigger != 4 && trigger != 16;
}

bool GameplaySession::step_base47_followup_at(
    std::uint16_t x,
    std::uint16_t y) {
    if (x >= level_.width || y == 0 || y + 1 >= level_.height) {
        return false;
    }
    const auto source = index(x, y);
    if (level_.base_tiles[source] != 47) {
        return false;
    }
    const auto state = level_.state_tiles[source];
    const auto above_y = static_cast<int>(y) - 1;
    if ((state & 7) != 0 || !in_bounds(x, above_y)) {
        return false;
    }
    const auto above = index(x, static_cast<std::uint16_t>(above_y));
    const auto trigger = static_cast<std::uint8_t>(
        level_.trigger_tiles[above] & 0xff);
    if (trigger == 35 || !can_special_object_enter(x, above_y)) {
        return false;
    }
    const auto below = index(x, static_cast<std::uint16_t>(y + 1));
    const bool supported_by_water_surface =
        level_.environment_tiles.size() == level_.tile_count() &&
        level_.environment_tiles[source] != 0 &&
        level_.environment_tiles[above] == 0;
    if (level_.base_tiles[below] == kEmpty && !supported_by_water_surface) {
        return false;
    }
    // cGame.method_311() writes field_332/335/336 only. It does not create
    // a base object at the target tile, and it runs in the same map pass as
    // method_351() for the current base-47 cell.
    level_.trigger_tiles[above] = 35;
    object_motions_[above].progress = kRockFallMotionUnits;
    object_activity_ticks_[above] = kObjectActivityTicks;
    return true;
}

bool GameplaySession::settle_world() {
    if (world_settle_tick_ && *world_settle_tick_ == world_ticks_) {
        return false;
    }
    world_settle_tick_ = world_ticks_;
    if (level_.width < 3 || level_.height < 3) {
        return false;
    }
    bool changed = false;
    if (is_tibet_boss()) {
        changed = step_tibet_boss() || changed;
    }
    if (is_angkor_boss() && level_.width == 35 && level_.height == 14) {
        // Keep the special b0.f state machine in the same 20 Hz slot as the
        // source dispatcher. Door/foreground triggers still need the regular
        // scan in this port because the archive gate is represented there.
        changed = step_angkor_boss() || changed;
    }
    bool player_under_pressure = false;
    const auto min_x = static_cast<std::uint16_t>(
        std::max(1, static_cast<int>(player_x_) - 8));
    const auto max_x = static_cast<std::uint16_t>(
        std::min(static_cast<int>(level_.width) - 2, static_cast<int>(player_x_) + 8));
    const auto min_y = static_cast<std::uint16_t>(
        std::max(1, static_cast<int>(player_y_) - 8));
    const auto max_y = static_cast<std::uint16_t>(
        std::min(static_cast<int>(level_.height) - 2, static_cast<int>(player_y_) + 8));
    const auto player_tile = index(player_x_, player_y_);
    if (angkor_boss_.active && level_.base_tiles[player_tile] == 50 &&
        player_motion_ticks_ < 12 && !angkor_boss_.attack_locked) {
        static_cast<void>(apply_damage(1, opposite_direction(direction_code(player_motion_direction_))));
    }
    const auto player_water_visual =
        level_.environment_tiles.size() == level_.tile_count()
        ? water_segment_state(level_.environment_tiles[player_tile], 0).visual_state
        : std::uint8_t{0};
    const bool player_water_blocks_crush = player_water_visual != 0;
    if (player_motion_ticks_ <= 6 &&
        (level_.trigger_tiles[player_tile] & 0xff) == 26) {
        // Target i.aO() dispatches trigger 26 only after the hero overlaps
        // it with at most six movement pixels remaining.
        activate_combat_gate(player_tile);
        changed = true;
    }
    changed = step_actor_phase(
        min_x, max_x, min_y, max_y) || changed;
    if (dead_) {
        return true;
    }
    const auto advance_rock_physics = !rock_physics_tick_ ||
        *rock_physics_tick_ != world_ticks_;
    if (advance_rock_physics) {
        rock_physics_tick_ = world_ticks_;
    const auto is_player_tile = [this](int x, int y) noexcept {
        return in_bounds(x, y) &&
            static_cast<std::uint16_t>(x) == player_x_ &&
            static_cast<std::uint16_t>(y) == player_y_;
    };
    const auto can_falling_object_enter = [this, &is_player_tile](int x, int y) {
        return can_rock_enter(x, y) && !is_player_tile(x, y);
    };
    const auto object_motion_step = [this](
        std::size_t source,
        std::uint8_t progress) noexcept {
        const auto trigger_code = static_cast<std::uint8_t>(
            level_.trigger_tiles[source] & 0xff);
        const auto state = level_.state_tiles[source];
        // cGame.bn() slows a vertically falling object on trigger 6 after
        // the first 6 pixels. The 12 remaining pixels are the visible
        // pressure-plate approach and advance by aS & 1 (0/1 pixel per
        // handset frame), not by the normal six-pixel world step.
        if (trigger_code == 6 && (state & 7) == 3 && progress <= 12) {
            return static_cast<std::uint8_t>(world_ticks_ & 1u);
        }
        return kObjectStep;
    };
    const auto diamond_overlaps_player = [this](
        std::uint16_t object_x,
        std::uint16_t object_y,
        std::int32_t object_state,
        std::uint8_t object_progress) noexcept {
        constexpr int direction_x[5]{0, 0, -1, 0, 1};
        constexpr int direction_y[5]{0, 1, 0, -1, 0};
        const auto object_direction = static_cast<std::uint8_t>(object_state & 7);
        const auto player_direction = player_turning_
            ? 0u
            : direction_code(player_motion_direction_);
        const auto player_progress = static_cast<int>(
            player_turning_ ? 0u : player_motion_ticks_);
        const auto object_pixel_x = static_cast<int>(object_x) * 24 +
            (object_direction <= 4
                 ? direction_x[object_direction] * object_progress
                 : 0);
        const auto object_pixel_y = static_cast<int>(object_y) * 24 +
            (object_direction <= 4
                 ? direction_y[object_direction] * object_progress
                 : 0);
        const auto player_pixel_x = static_cast<int>(player_x_) * 24 +
            direction_x[player_direction] * player_progress;
        const auto player_pixel_y = player_collision_pixel_y();
        return std::abs(static_cast<int>(object_pixel_x - player_pixel_x)) < 24 &&
            std::abs(static_cast<int>(object_pixel_y - player_pixel_y)) < 24;
    };
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto source = index(x, y);
            if (!is_falling(level_.base_tiles[source]) || y + 1 >= level_.height) {
                continue;
            }
            auto& activity_ticks = object_activity_ticks_[source];
            const auto hook_target = is_hook_target(source);
            const bool frozen_player_shell = level_.base_tiles[source] == 9 &&
                (static_cast<std::uint32_t>(level_.state_tiles[source]) &
                 kFrozenAppearanceMask) ==
                    (static_cast<std::uint32_t>(kFrozenPlayerAppearance) << 22u);
            if (frozen_player_shell) {
                // Java's base-9 dispatch keeps the hero's shell awake and
                // then runs the ordinary falling-object handler.
                activity_ticks = kObjectActivityTicks;
                freeze_offset_x_ += freeze_offset_x_ < 0 ? 1 :
                    freeze_offset_x_ > 0 ? -1 : 0;
                freeze_offset_y_ += freeze_offset_y_ < 0 ? 1 :
                    freeze_offset_y_ > 0 ? -1 : 0;
            }
            if (activity_ticks == 0) {
                // The original map pass only visits tiles whose field_336
                // timer was woken by a nearby interaction or object move.
                continue;
            }
            // Java ahVoid() resolves the hook-target branch before its
            // field_336 decrement. A rock being pulled must keep its wake
            // timer until method_263() has finished the transfer; otherwise
            // the final hook frame leaves an unsupported rock dormant.
            if (hook_target) {
                changed = true;
                continue;
            }
            activity_ticks = activity_ticks > kObjectStep
                ? static_cast<std::uint8_t>(activity_ticks - kObjectStep)
                : 0;

            // cGame.bn() runs all five falling-object bases through the same
            // fall/side-roll state machine. They may only start a side roll
            // when another falling object supports them; solid terrain is
            // support, not a reason to slide sideways across the level.
            if (level_.base_tiles[source] == 0 ||
                level_.base_tiles[source] == kDiamond ||
                level_.base_tiles[source] == 8 ||
                level_.base_tiles[source] == 9 ||
                level_.base_tiles[source] == 47) {
                const auto falling_base = level_.base_tiles[source];
                auto& falling_state = level_.state_tiles[source];
                auto& motion = object_motions_[source];
                const auto run_base47_followup =
                    [this, x, y, source, falling_base, &changed]() {
                        if (falling_base == 47 &&
                            level_.base_tiles[source] == 47) {
                            changed = step_base47_followup_at(x, y) || changed;
                        }
                    };
                if (falling_state == -1 && !is_angkor_rock_chute(x, y)) {
                    // Outside the Angkor chutes -1 denotes uninitialized
                    // archive data. In a chute it encodes stone angle 7.
                    falling_state = 0;
                }
                const auto encoded_fall_chain = static_cast<std::uint8_t>(
                    std::min(31, std::max(0, (falling_state & 0x3e0000) >> 17)));
                if (motion.fall_chain < encoded_fall_chain) {
                    motion.fall_chain = encoded_fall_chain;
                }
                // method_304() dispatches trigger-35 foregrounds before the
                // falling-object handler. Leave that object to the wind pass;
                // otherwise the port can move it downward and upward in the
                // same logical frame.
                if ((level_.trigger_tiles[source] & 0xff) == 35) {
                    run_base47_followup();
                    continue;
                }
                // cGame.method_351() can collect a diamond that is moving
                // through the hero's current cell. It must not collect an
                // adjacent diamond merely because the two 24-pixel sprites
                // overlap while the hero is walking away from the lower
                // member of a vertical stack; that is the false pickup seen
                // on the handset layout.
                if (falling_base == kDiamond && x == player_x_ &&
                    y == player_y_ && diamond_overlaps_player(
                        x, y, falling_state, motion.progress)) {
                    collect_falling_diamond(source);
                    changed = true;
                    continue;
                }

                const auto water_cell = level_.environment_tiles[source];
                const bool buoyant =
                    water_cell != 0 && water_cell != 3 && y > 0;

                // During the source-side roll preparation the rock stays in
                // its original tile.  Moving it to the diagonal destination
                // before this counter completes is what caused the old port
                // to skip tiles and overlap stacked rocks.
                if (motion.phase == ObjectMotionPhase::RollPrepLeft ||
                    motion.phase == ObjectMotionPhase::RollPrepRight) {
                    const auto roll_dx = motion.phase ==
                            ObjectMotionPhase::RollPrepLeft
                        ? -1
                        : 1;
                    const auto vertical_delta = buoyant ? -1 : 1;
                    const auto vertical_y =
                        static_cast<int>(y) + vertical_delta;
                    const auto side_x = static_cast<int>(x) + roll_dx;
                    const auto side_free = can_falling_object_enter(side_x, y);
                    const auto diagonal_free = can_falling_object_enter(
                        side_x, vertical_y);
                    const auto vertical_free = can_falling_object_enter(
                        x, vertical_y);
                    const auto support_not_preparing_roll =
                        (level_.state_tiles[index(
                             x,
                             static_cast<std::uint16_t>(vertical_y))] &
                         0x200) == 0;
                    if (vertical_free) {
                        // method_351 keeps the roll marker while its existing
                        // field_335 counter is still positive. It clears the
                        // marker and direction bits only on the zero frame.
                        motion.progress = motion.progress > kObjectStep
                            ? static_cast<std::uint8_t>(
                                  motion.progress - kObjectStep)
                            : 0;
                        if (motion.progress == 0) {
                            falling_state = (falling_state & ~0x200) & ~7;
                            motion.phase = ObjectMotionPhase::Idle;
                        }
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                        run_base47_followup();
                        continue;
                    }
                    if (side_free && diagonal_free && support_not_preparing_roll) {
                        if (motion.progress >= kObjectStep ||
                            (world_ticks_ & 3u) == 0) {
                            motion.progress = static_cast<std::uint8_t>(
                                std::min<unsigned int>(12u, motion.progress + 1u));
                        }
                        if (motion.progress >= 12) {
                            // method_351 clears only the side-roll marker at
                            // the transfer point. The 0x400/0x800 angle bits
                            // survive onto the destination and are advanced
                            // on the progress-12 and progress-0 frames.
                            const auto vertical_direction =
                                buoyant ? 1 : 3;
                            falling_state = (falling_state & ~0x200) |
                                vertical_direction;
                            const auto destination = index(
                                static_cast<std::uint16_t>(side_x),
                                static_cast<std::uint16_t>(vertical_y));
                            move_object(
                                source,
                                destination,
                                roll_dx < 0
                                    ? ObjectMotionPhase::RollDownLeft
                                    : ObjectMotionPhase::RollDownRight,
                                12,
                                0);
                            level_.state_tiles[destination] =
                                (level_.state_tiles[destination] & ~7) |
                                vertical_direction;
                            changed = true;
                            run_base47_followup();
                            continue;
                        }
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                        run_base47_followup();
                        continue;
                    }

                    motion.progress = motion.progress > kObjectStep
                        ? static_cast<std::uint8_t>(motion.progress - kObjectStep)
                        : 0;
                    if (motion.progress == 0) {
                        motion.phase = ObjectMotionPhase::Idle;
                        falling_state = (falling_state & ~0x200) & ~7;
                    }
                    activity_ticks = kObjectActivityTicks;
                    changed = true;
                    run_base47_followup();
                    continue;
                }

                if (motion.progress > 0) {
                    const auto phase = motion.phase;
                    const auto progress_step = object_motion_step(
                        source, motion.progress);
                    motion.progress = static_cast<std::uint8_t>(
                        motion.progress > progress_step
                            ? motion.progress - progress_step
                            : 0);
                    const auto vertical_direction = buoyant ? 1 : 3;
                    const auto vertical_delta = buoyant ? -1 : 1;
                    const bool vertical_motion =
                        phase == ObjectMotionPhase::FallDown ||
                        phase == ObjectMotionPhase::RollDownLeft ||
                        phase == ObjectMotionPhase::RollDownRight ||
                        phase == ObjectMotionPhase::WindUp;
                    const auto vertical_landing =
                        vertical_motion && motion.progress == 0 &&
                        (falling_state & 7) == vertical_direction;
                    const auto downward_landing =
                        vertical_landing && vertical_delta > 0;
                    const auto angle_direction = falling_state & 0xc00;
                    const bool angled_rock_motion =
                        phase == ObjectMotionPhase::FallDown ||
                        phase == ObjectMotionPhase::RollDownLeft ||
                        phase == ObjectMotionPhase::RollDownRight ||
                        phase == ObjectMotionPhase::PushedLeft ||
                        phase == ObjectMotionPhase::PushedRight;
                    if (angled_rock_motion &&
                        (angle_direction == 0x400 || angle_direction == 0x800) &&
                        (motion.progress == 12 || motion.progress == 0)) {
                        // method_351 switches on the state marker, not the
                        // current C++ phase. The complete state word is
                        // advanced before the eight-pixel angle field is
                        // masked, so the low direction bits participate.
                        const auto next_angle = angle_direction == 0x400
                            ? (falling_state + 8) & 0x38
                            : (falling_state - 8) & 0x38;
                        falling_state = (falling_state & ~0x38) | next_angle;
                    }
                    if (motion.progress == 0 &&
                        (level_.trigger_tiles[source] & 0xff) == 6) {
                        // cGame.method_351() clears the pressure-plate
                        // transition bits on the frame a vertical object
                        // finishes its last 12 pixels. They are not the
                        // boulder's persistent roll angle (bits 0x38);
                        // the impact branch below may re-add only 0x40.
                        falling_state &= ~0x1c0;
                    }
                    if (vertical_landing) {
                        const auto landing_y =
                            static_cast<int>(y) + vertical_delta;
                        // method_351 emits the boulder sound when the
                        // method_309 destination test fails. That test is
                        // about the target trigger too, so an empty tile
                        // carrying a forbidden trigger is still an impact.
                        if (downward_landing &&
                            (level_.base_tiles[source] == 0 ||
                             level_.base_tiles[source] == 9) &&
                            !can_rock_enter(x, landing_y)) {
                            const auto landing_tile = index(
                                x, static_cast<std::uint16_t>(landing_y));
                            const auto landing_base =
                                level_.base_tiles[landing_tile];
                            pending_events_.push_back(GameplayEvent::Boulder);
                            if (frozen_player_shell && player_frozen_ &&
                                is_player_tile(x, y) && health_ > 0) {
                                // method_61(1, 0, 0) bypasses the ordinary
                                // damage gates while frozen. The shell stays
                                // intact, including when this hit is fatal.
                                --health_;
                                ++level_hits_;
                                hurt_ticks_ = kHurtAnimationSteps;
                                pending_events_.push_back(GameplayEvent::HeroHurt);
                            }
                            if (!is_rock_support(landing_base)) {
                                falling_state |= 64;
                            }
                        }
                        if (!is_player_tile(x, landing_y)) {
                            falling_state &= ~7;
                        }
                    }
                    if (motion.progress == 0) {
                        motion.phase = ObjectMotionPhase::Idle;
                    }
                    activity_ticks = vertical_landing
                        ? kRockLandingActivityTicks
                        : kObjectActivityTicks;
                    changed = true;
                    run_base47_followup();
                    continue;
                }

                // cGame.method_351() treats a rock occupying a live water
                // cell as buoyant: its candidate direction becomes upward
                // (var6=-1/var7=1) instead of the ordinary falling target.
                // The exact packed value 3 is the reference exception used
                // for a just-created segment, so leave that head to settle.
                const auto above_y = static_cast<int>(y) - 1;
                const auto above = buoyant
                    ? index(x, static_cast<std::uint16_t>(above_y))
                    : source;
                const auto above_is_spear =
                    buoyant && level_.base_tiles[above] == 21;
                const auto above_enterable =
                    can_falling_object_enter(x, above_y) ||
                    (above_is_spear && !is_player_tile(x, above_y));
                if (buoyant && above_enterable) {
                    if (level_.environment_tiles[above] == 0) {
                        // method_351 stops buoyant objects in the highest
                        // water cell. An enterable but dry cell above only
                        // clears the transient direction/fall count; the
                        // object is not transferred out of the surface.
                        falling_state =
                            (falling_state & ~0x3e0000) & ~7;
                        motion = {};
                        if (above_is_spear) {
                            // A dry base-21 target keeps its projectile state;
                            // Java only writes field_335[target] = 0 here.
                            object_motions_[above].progress = 0;
                        } else {
                            object_motions_[above] = {};
                        }
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                        run_base47_followup();
                        continue;
                    }
                    move_object(
                        source,
                        above,
                        ObjectMotionPhase::WindUp,
                        kRockFallMotionUnits,
                        motion.fall_chain,
                        false,
                        above_is_spear);
                    level_.state_tiles[above] =
                        (level_.state_tiles[above] & ~7) | 1;
                    changed = true;
                    run_base47_followup();
                    continue;
                }
                if (buoyant) {
                    const auto support_above = index(
                        x,
                        static_cast<std::uint16_t>(y - 1));
                    if (is_rock_support(level_.base_tiles[support_above])) {
                        const auto below = index(
                            x, static_cast<std::uint16_t>(y + 1));
                        if (level_.environment_tiles[support_above] == 0 &&
                            level_.base_tiles[below] == kEmpty) {
                            // When the upper support has left the water,
                            // method_351 lets the lower object yield downward.
                            // This special transfer preserves the encoded fall
                            // count instead of incrementing it like gravity.
                            move_object(
                                source,
                                below,
                                ObjectMotionPhase::FallDown,
                                kRockFallMotionUnits,
                                encoded_fall_chain,
                                true);
                            changed = true;
                            run_base47_followup();
                            continue;
                        }
                        if (object_motions_[support_above].progress > 0) {
                            run_base47_followup();
                            continue;
                        }
                        const auto fall_chain = std::max(
                            motion.fall_chain,
                            static_cast<std::uint8_t>(
                                (falling_state & 0x3e0000) >> 17));
                        if (fall_chain >= 2 &&
                            (falling_base == 8 ||
                             level_.base_tiles[support_above] == 8)) {
                            const auto shatter = falling_base == 8
                                ? source
                                : support_above;
                            level_.base_tiles[shatter] = 54;
                            level_.state_tiles[shatter] = 0;
                            object_motions_[shatter] = {};
                            object_activity_ticks_[shatter] =
                                kObjectActivityWakeTicks;
                            wake_object_physics_near(
                                static_cast<std::uint16_t>(
                                    shatter % level_.width),
                                static_cast<std::uint16_t>(
                                    shatter / level_.width));
                            changed = true;
                            run_base47_followup();
                            continue;
                        }

                        falling_state &= ~0x3e0000;
                        motion.fall_chain = 0;
                        const auto can_prepare_buoyant_roll =
                            [this, x, y, &is_player_tile](int dx) {
                                const auto side_x = static_cast<int>(x) + dx;
                                const auto upper_y = static_cast<int>(y) - 1;
                                return can_rock_enter(side_x, y) &&
                                    can_rock_enter(side_x, upper_y) &&
                                    !is_player_tile(side_x, y) &&
                                    !is_player_tile(side_x, upper_y);
                            };
                        const auto roll_dx = can_prepare_buoyant_roll(-1)
                            ? -1
                            : can_prepare_buoyant_roll(1) ? 1 : 0;
                        if (roll_dx != 0 &&
                            (level_.state_tiles[support_above] & 0x200) == 0) {
                            motion.phase = roll_dx < 0
                                ? ObjectMotionPhase::RollPrepLeft
                                : ObjectMotionPhase::RollPrepRight;
                            motion.progress = static_cast<std::uint8_t>(
                                std::min<unsigned int>(
                                    12u,
                                    ((falling_state & 0x7000) >> 12) + 1u));
                            falling_state = (falling_state & ~0xe07) |
                                (roll_dx < 0 ? 4 : 2) | 0x200 |
                                (roll_dx < 0 ? 0x800 : 0x400);
                            activity_ticks = kObjectActivityTicks;
                        }
                        changed = true;
                        run_base47_followup();
                        continue;
                    } else {
                        const auto fall_chain = std::max(
                            motion.fall_chain,
                            static_cast<std::uint8_t>(
                                (falling_state & 0x3e0000) >> 17));
                        if (falling_base == 8 && fall_chain >= 2) {
                            level_.base_tiles[source] = 54;
                            level_.state_tiles[source] = 0;
                            object_motions_[source] = {};
                            object_activity_ticks_[source] =
                                kObjectActivityWakeTicks;
                            wake_object_physics_near(x, y);
                            changed = true;
                            continue;
                        }
                        // method_351 keeps the upward candidate when the
                        // target is blocked. Non-rock support clears the
                        // transient fall/angle/direction state in place; it
                        // never falls through to the empty cell below.
                        falling_state =
                            (falling_state & ~0x3e0000 & ~0xc00) & ~7;
                        motion.fall_chain = 0;
                        run_base47_followup();
                        continue;
                    }
                }

                const auto below = index(x, static_cast<std::uint16_t>(y + 1));
                if (x == player_x_ && static_cast<std::uint16_t>(y + 1) == player_y_) {
                    activity_ticks = kObjectActivityTicks;
                    if (falling_base == kDiamond) {
                        // bn() moves only an already downward-moving diamond
                        // into the player's grid cell. The next frame's
                        // 24-pixel overlap test above performs collection;
                        // an idle diamond remains supported by the occupied
                        // tile and never auto-collects from overhead.
                        if ((falling_state & 7) == 3 &&
                            can_rock_enter(x, static_cast<int>(y) + 1)) {
                            move_object(
                                source,
                                below,
                                ObjectMotionPhase::FallDown,
                                kRockFallMotionUnits,
                                motion.fall_chain,
                                true);
                        }
                        changed = true;
                        continue;
                    }
                    motion = {};
                    player_under_pressure = true;
                    if ((falling_state & 7) == 3) {
                        if (falling_base == 0 || falling_base == 9) {
                            // method_351() uses the same state48 two-point hit
                            // for ordinary and frozen falling objects. This is
                            // normal damage, not an instant max-health crush.
                            static_cast<void>(apply_damage(2));
                        }
                        falling_state &= ~7;
                    }
                    const bool crush_animation_active =
                        player_motion_ticks_ == 0 && hurt_ticks_ == 0 &&
                        burn_ticks_ == 0 && death_ticks_ == 0 &&
                        suicide_ticks_ == 0 && !player_frozen_ &&
                        !entering_ && !exiting_ &&
                        combat_gate_cutscene_phase_ == 0 && !chest_tile_ &&
                        !action_active_ && !player_animation_gated_this_step_ &&
                        !player_water_blocks_crush;
                    if (!crush_animation_active) {
                        crush_ticks_ = 0;
                    } else {
                        crush_pressure_active_ = true;
                        if (crush_timeout_ticks_ == 0) {
                            // av() resets l to 40 and clears f88b before its
                            // max-health pressure damage. This independent
                            // timeout guarantees that animation-end damage
                            // rejected by invulnerability is retried.
                            crush_timeout_ticks_ = kCrushTimeoutSteps;
                            invulnerability_ticks_ = 0;
                            static_cast<void>(apply_damage(max_health_));
                            crush_ticks_ = 0;
                            crush_timeout_returned_this_step_ = true;
                            return true;
                        } else {
                            if (crush_ticks_ < kCrushGraceSteps) {
                                ++crush_ticks_;
                            }
                            if (crush_ticks_ == kCrushGraceSteps) {
                                // aB() case 11 checks b.a() before the final
                                // animation update and calls
                                // a(f116i[8], 32, 0) while pressure remains.
                                static_cast<void>(apply_damage(max_health_));
                                crush_ticks_ = 0;
                            }
                        }
                    }
                    changed = true;
                    run_base47_followup();
                    continue;
                }
                if (falling_base == 0 &&
                    is_crushable_enemy(level_.base_tiles[below]) &&
                    crush_falling_target(below)) {
                    const auto fall_chain = static_cast<std::uint8_t>(
                        std::min(31, static_cast<int>(motion.fall_chain) + 1));
                    move_object(
                        source,
                        below,
                        ObjectMotionPhase::FallDown,
                        kRockFallMotionUnits,
                        fall_chain);
                    changed = true;
                    continue;
                }
                // method_351 uses method_309 for ordinary rocks.  The
                // stricter method_310 rules belong to the separate moving
                // object class and incorrectly make rocks stop on valid
                // trigger tiles such as switches.
                // cGame.method_351() explicitly treats a base-21 spear as a
                // transferable target. It is not method_344() support: the
                // falling object overwrites the spear cell and keeps moving.
                if (level_.base_tiles[below] == 21) {
                    const auto fall_chain = static_cast<std::uint8_t>(
                        std::min(31, static_cast<int>(motion.fall_chain) + 1));
                    move_object(
                        source,
                        below,
                        ObjectMotionPhase::FallDown,
                        kRockFallMotionUnits,
                        fall_chain,
                        false,
                        true);
                    changed = true;
                    continue;
                }
                if (can_falling_object_enter(x, static_cast<int>(y) + 1)) {
                    const auto fall_chain = static_cast<std::uint8_t>(
                        std::min(31, static_cast<int>(motion.fall_chain) + 1));
                    move_object(
                        source,
                        below,
                        ObjectMotionPhase::FallDown,
                        kRockFallMotionUnits,
                        fall_chain);
                    changed = true;
                    continue;
                }

                // method_351 only considers a side roll while another
                // falling object supports the rock.  This left-first order
                // is also the order used by the handset code.
                if (is_rock_support(level_.base_tiles[below])) {
                    // method_351 waits for the supporting falling object to
                    // finish its current motion before preparing a side roll.
                    if (object_motions_[below].progress > 0) {
                        run_base47_followup();
                        continue;
                    }
                    const auto fall_chain = std::max(
                        motion.fall_chain,
                        static_cast<std::uint8_t>(
                            (falling_state & 0x3e0000) >> 17));
                    if (fall_chain >= 2) {
                        // The target bn() turns a base-8 object into base 54
                        // after two completed falls. If the supporting object
                        // is base 8, it is the one that shatters instead.
                        const auto shatter = falling_base == 8
                            ? source
                            : (level_.base_tiles[below] == 8 ? below : source);
                        if (falling_base == 8 ||
                            level_.base_tiles[below] == 8) {
                            level_.base_tiles[shatter] = 54;
                            level_.state_tiles[shatter] = 0;
                            object_motions_[shatter] = {};
                            object_activity_ticks_[shatter] =
                                kObjectActivityWakeTicks;
                            wake_object_physics_near(
                                static_cast<std::uint16_t>(shatter % level_.width),
                                static_cast<std::uint16_t>(shatter / level_.width));
                            changed = true;
                            run_base47_followup();
                            continue;
                        }
                    }
                    falling_state &= ~0x3e0000;
                    motion.fall_chain = 0;
                    const auto can_prepare_roll = [this, x, y](int dx) {
                        const auto side_x = static_cast<int>(x) + dx;
                        return can_rock_enter(side_x, y) &&
                            can_rock_enter(side_x, static_cast<int>(y) + 1) &&
                            !(static_cast<std::uint16_t>(side_x) == player_x_ &&
                              static_cast<std::uint16_t>(y) == player_y_);
                    };
                    const auto roll_dx = can_prepare_roll(-1)
                        ? -1
                        : can_prepare_roll(1) ? 1 : 0;
                    if (roll_dx != 0) {
                        motion.phase = roll_dx < 0
                            ? ObjectMotionPhase::RollPrepLeft
                            : ObjectMotionPhase::RollPrepRight;
                        motion.progress = static_cast<std::uint8_t>(
                            std::min<unsigned int>(
                                12u,
                                ((falling_state & 0x7000) >> 12) + 1u));
                        motion.fall_chain = 0;
                        falling_state = (falling_state & ~0xe07) |
                            (roll_dx < 0 ? 4 : 2) | 0x200 |
                            (roll_dx < 0 ? 0x800 : 0x400);
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                    }
                } else {
                    const auto fall_chain = std::max(
                        motion.fall_chain,
                        static_cast<std::uint8_t>(
                            (falling_state & 0x3e0000) >> 17));
                    if (falling_base == 8 && fall_chain >= 2) {
                        // With no falling-object support, the original also
                        // shatters a base-8 object after two falls.
                        level_.base_tiles[source] = 54;
                        level_.state_tiles[source] = 0;
                        object_motions_[source] = {};
                        object_activity_ticks_[source] =
                            kObjectActivityWakeTicks;
                        wake_object_physics_near(x, y);
                        changed = true;
                        continue;
                    }
                    // method_351 clears the transient fall count, angle and
                    // direction when a falling object meets non-supporting
                    // terrain instead of silently retaining a stale state.
                    falling_state = (falling_state & ~0x3e0000 & ~0xc00) & ~7;
                    motion.fall_chain = 0;
                }
                run_base47_followup();
                continue;
            }

        }
    }
    }
    changed = step_wind_foregrounds(min_x, max_x, min_y, max_y) || changed;
    if (!player_under_pressure && crush_ticks_ != 0) {
        crush_ticks_ = 0;
        changed = true;
    }
    changed = step_angkor_level5() || changed;
    if (dead_) {
        return true;
    }
    changed = step_ice_beams() || changed;
    changed = step_water() || changed;
    changed = apply_flame_damage() || changed;
    return changed;
}

bool GameplaySession::is_pushable(std::uint8_t base) const noexcept {
    return base == 0 || base == 8 || base == 9 || base == 47;
}

bool GameplaySession::is_falling(std::uint8_t base) const noexcept {
    return base == 0 || base == 1 || base == 8 || base == 9 || base == 47;
}

bool GameplaySession::crush_falling_target(std::size_t tile) {
    if (is_patroller(level_.base_tiles[tile])) {
        remove_enemy_with_effect(tile);
        return true;
    }
    switch (level_.base_tiles[tile]) {
    case 16: {
        const auto x = static_cast<std::uint16_t>(tile % level_.width);
        const auto y = static_cast<std::uint16_t>(tile / level_.width);
        std::array<std::size_t, 2> parts{tile, tile};
        if (y + 1 < level_.height &&
            level_.base_tiles[index(x, static_cast<std::uint16_t>(y + 1))] == 16) {
            parts[1] = index(x, static_cast<std::uint16_t>(y + 1));
        } else if (y > 0 &&
                   level_.base_tiles[index(x, static_cast<std::uint16_t>(y - 1))] == 16) {
            parts[1] = index(x, static_cast<std::uint16_t>(y - 1));
        }
        for (const auto part : parts) {
            level_.base_tiles[part] = kEmpty;
            level_.state_tiles[part] = -1;
            object_motions_[part] = {};
            object_activity_ticks_[part] = 0;
        }
        spawn_effect(
            GameplayEffectKind::EnemyDeath,
            x,
            y,
            0,
            kEnemyDeathEffectSteps);
        return true;
    }
    case 11:
    case 45:
    case 46:
        remove_enemy_with_effect(tile);
        return true;
    case 10:
        if (level_.state_tiles[tile] <= 0) {
            level_.state_tiles[tile] = 1;
        }
        return false;
    default:
        return false;
    }
}

bool GameplaySession::is_patroller(std::uint8_t base) const noexcept {
    return base == 19 || base == 43 || base == 49;
}

void GameplaySession::wake_object_physics_near(
    std::uint16_t center_x,
    std::uint16_t center_y) {
    constexpr int radius = 1;
    for (int y = static_cast<int>(center_y) - radius;
         y <= static_cast<int>(center_y) + radius;
         ++y) {
        for (int x = static_cast<int>(center_x) - radius;
             x <= static_cast<int>(center_x) + radius;
             ++x) {
            if (!in_bounds(x, y)) {
                continue;
            }
            const auto tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(y));
            // cGame.method_345() writes field_336 for every cell in the
            // complete 3x3 neighborhood. The dispatcher decides which of
            // those cells has behavior; this helper must not filter types.
            object_activity_ticks_[tile] = kObjectActivityWakeTicks;
        }
    }
}

void GameplaySession::move_object(
    std::size_t source,
    std::size_t destination,
    ObjectMotionPhase phase,
    std::uint8_t progress,
    std::uint8_t fall_chain,
    bool allow_player_occupied,
    bool allow_projectile_occupied) {
    if (source >= level_.tile_count() || destination >= level_.tile_count() ||
        source == destination || level_.base_tiles[source] == kEmpty) {
        return;
    }
    const auto destination_x = static_cast<std::uint16_t>(destination % level_.width);
    const auto destination_y = static_cast<std::uint16_t>(destination / level_.width);
    const auto source_x = static_cast<std::uint16_t>(source % level_.width);
    const auto source_y = static_cast<std::uint16_t>(source / level_.width);
    const auto replaces_projectile = allow_projectile_occupied &&
        level_.base_tiles[destination] == 21;
    if ((!allow_player_occupied &&
         destination_x == player_x_ && destination_y == player_y_) ||
        (level_.base_tiles[destination] != kEmpty &&
         !replaces_projectile)) {
        // cGame only commits a move after method_310/method_309 has observed
        // an empty destination. The one source exception is method_351's
        // explicit field_334 == 21 transfer branch above.
        return;
    }
    const auto moved_base = level_.base_tiles[source];
    auto moved_state = level_.state_tiles[source];
    const bool chute_drop = moved_base == 0 && phase == ObjectMotionPhase::FallDown &&
        is_angkor_rock_chute(source_x, source_y);
    std::int8_t rotation_steps = 0;
    const auto is_rock_transfer = moved_base == 0 || moved_base == 1 ||
        moved_base == 8 || moved_base == 9 || moved_base == 47;
    const auto writes_transfer_marker =
        phase == ObjectMotionPhase::FallDown ||
        phase == ObjectMotionPhase::RollDownLeft ||
        phase == ObjectMotionPhase::RollDownRight ||
        phase == ObjectMotionPhase::PushedLeft ||
        phase == ObjectMotionPhase::PushedRight ||
        phase == ObjectMotionPhase::WindUp;
    if (is_rock_transfer && writes_transfer_marker) {
        // cGame.method_351() writes Integer.MIN_VALUE when an object is
        // committed to a new tile. Keep that activity marker in the raw
        // state; the low direction bits remain independently readable.
        moved_state |= std::numeric_limits<std::int32_t>::min();
    }
    if (is_rock_transfer) {
        // The handset stores the movement direction in the low three bits.
        // The sprite animation supplies the rolling frames; the 0x38 bits
        // are not a free-running rotation accumulator.
        switch (phase) {
        case ObjectMotionPhase::FallDown:
            moved_state = (moved_state & ~7) | 3;
            break;
        case ObjectMotionPhase::WindUp:
            // method_351's water/target transfer adds one completed fall to
            // the packed state before writing direction 1 at the destination.
            moved_state = static_cast<std::int32_t>(
                static_cast<std::uint32_t>(moved_state) + 131072u);
            moved_state = (moved_state & ~7) | 1;
            break;
        case ObjectMotionPhase::PushedLeft:
            // cGame.method_286(): a horizontal push clears the old roll
            // marker and preparation bit, then records the direction used
            // by method_351 to advance the 0x38 angle at progress 12 and 0.
            moved_state = ((moved_state & ~0xe07) | 4 | 0x800);
            break;
        case ObjectMotionPhase::PushedRight:
            moved_state = ((moved_state & ~0xe07) | 2 | 0x400);
            break;
        case ObjectMotionPhase::RollDownLeft:
            moved_state = (moved_state & ~7) | 4;
            break;
        case ObjectMotionPhase::RollDownRight:
            moved_state = (moved_state & ~7) | 2;
            break;
        default:
            break;
        }
        if (phase == ObjectMotionPhase::FallDown) {
            // method_351 stores the completed-fall count in bits 17..21;
            // base-8 shattering and later support decisions read that raw
            // field rather than a separate C++ counter.
            if (chute_drop) {
                // method_351 adds to the whole Java int. For the first
                // refill -1 + 0x20000 wraps and preserves the low angle bits.
                const auto packed = static_cast<std::uint32_t>(level_.state_tiles[source]) + 0x20000u;
                moved_state = static_cast<std::int32_t>((packed & ~7u) | 0x80000003u);
                fall_chain = static_cast<std::uint8_t>((packed >> 17) & 31u);
            } else {
                const auto encoded_fall_chain = std::min(
                    31, static_cast<int>(fall_chain));
                moved_state = (moved_state & ~0x3e0000) |
                    (encoded_fall_chain << 17);
            }
        }
    }
    level_.base_tiles[destination] = moved_base;
    level_.state_tiles[destination] = moved_state;
    object_motions_[destination] =
        ObjectMotionState{phase, progress, fall_chain, rotation_steps};
    object_activity_ticks_[destination] = kObjectActivityTicks;
    level_.base_tiles[source] = kEmpty;
    level_.state_tiles[source] = chute_drop ? moved_state : -1;
    object_motions_[source] = {};
    object_activity_ticks_[source] = 0;
    // method_351() calls method_345(source), then writes one extra cell at
    // source_y + 2*direction to activity 24. It does not wake a second
    // destination-centered 3x3 region.
    wake_object_physics_near(source_x, source_y);
    if (is_rock_transfer &&
        (phase == ObjectMotionPhase::FallDown ||
         phase == ObjectMotionPhase::RollDownLeft ||
         phase == ObjectMotionPhase::RollDownRight ||
         phase == ObjectMotionPhase::WindUp)) {
        const auto vertical_delta = phase == ObjectMotionPhase::WindUp
            ? -1
            : destination_y < source_y ? -1 : 1;
        const auto extra_y =
            static_cast<int>(source_y) + 2 * vertical_delta;
        if (in_bounds(source_x, extra_y)) {
            object_activity_ticks_[index(
                source_x, static_cast<std::uint16_t>(extra_y))] =
                kObjectActivityTicks;
        }
    } else {
        wake_object_physics_near(destination_x, destination_y);
    }
}

}  // namespace dr
