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

bool GameplaySession::move_patrolling_objects(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = false;
    // cGame.method_304() scans bottom-to-top and left-to-right. Preserve that
    // order: an enemy transferred right or up can be visited again later in
    // the same frame, exactly as the handset dispatcher does.
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto tile = index(x, y);
            // Java dispatches base 32 through bX_void() before the generic
            // object pass. GameplaySession::step_hook() performs that same
            // dispatch earlier in step(), so consuming its q_void wake here
            // would subtract a second six-pixel activity step in one tick.
            if (level_.base_tiles[tile] == 32) {
                continue;
            }
            auto& activity_ticks = object_activity_ticks_[tile];
            if (activity_ticks == 0 || is_hook_target(tile)) {
                continue;
            }
            activity_ticks = activity_ticks > kObjectStep
                ? static_cast<std::uint8_t>(activity_ticks - kObjectStep)
                : 0;
            const auto base = level_.base_tiles[tile];
            if (base == 11) {
                changed = step_wall_crawler_at(x, y) || changed;
            } else if (base == 14) {
                changed = step_base14_at(x, y) || changed;
            } else if (is_patroller(base)) {
                changed = step_patroller_at(x, y, base) || changed;
            } else if (base == 45) {
                changed = step_monkey_at(x, y) || changed;
            }
        }
    }
    return changed;
}

bool GameplaySession::step_patroller_at(
    std::uint16_t x,
    std::uint16_t y,
    std::uint8_t base) {
    const auto source = index(x, y);
    if (level_.base_tiles[source] != base || !is_patroller(base)) {
        return false;
    }
    if (is_hook_target(source)) {
        return true;
    }
    const bool scripted_contact =
        (level_.trigger_tiles[source] & 0xff) == 35;
    if (!scripted_contact && enemy_hit_by_dynamic_hazard(x, y)) {
        // The handset starts the death effect at frame 1, past the sound cue at frame 0.
        remove_enemy_with_effect(source);
        return true;
    }

    auto& motion = object_motions_[source];
    auto state = level_.state_tiles[source];
    const bool base43_chase = base == 43 && (state & 0xf00) != 0;
    const auto report_contact = [this, base, base43_chase](
                                    int object_x,
                                    int object_y,
                                    std::int32_t object_state,
                                    std::uint8_t object_progress) {
        const auto contact_direction = static_cast<std::uint8_t>(object_state & 7);
        if (enemy_attack_locked_this_step_ ||
            !enemy_contact_damage_active(base, object_state) ||
            !patroller_overlaps_player(
                object_x, object_y, object_state, object_progress)) {
            return false;
        }
        // method_325 can clear var10 to zero when the patrol direction is
        // blocked, but method_350 still reports the overlap. That frame hurts
        // the hero without a directional knockback.
        static_cast<void>(apply_damage(
            1,
            contact_direction >= 1 && contact_direction <= 4
                ? contact_direction
                : 0));
        if (base43_chase && in_bounds(object_x, object_y)) {
            const auto contact_tile = index(
                static_cast<std::uint16_t>(object_x),
                static_cast<std::uint16_t>(object_y));
            level_.state_tiles[contact_tile] &= ~0xf00;
        }
        return true;
    };
    if (motion.progress > 0) {
        motion.progress = static_cast<std::uint8_t>(
            motion.progress > kPatrollerMotionStep
                ? motion.progress - kPatrollerMotionStep
                : 0);
        if (motion.progress == 0) {
            motion.phase = ObjectMotionPhase::Idle;
        }
        static_cast<void>(report_contact(x, y, state, motion.progress));
        return true;
    }

    const auto hurt_state = state & 0xf8;
    if (hurt_state != 0) {
        if ((world_ticks_ & 3u) == 0) {
            state = (state & ~0xf8) | std::max(0, hurt_state - 8);
            if (base == 43 && (state & 0xf8) == 0) {
                state = (state & ~0xf00) | 0xc00;
            }
            level_.state_tiles[source] = state;
        }
        // cGame.method_325() rewrites field_336=24 on every hurt frame.
        // Refresh the equivalent activity budget while the 0x78 hurt state
        // is counting down.
        object_activity_ticks_[source] = kObjectActivityTicks;
        // i.e(byte) performs its shared overlap test after decrementing the
        // 0xf8 countdown. The exact frame that reaches zero is already a
        // damaging frame for bases 19, 43 and 49.
        static_cast<void>(report_contact(x, y, state, motion.progress));
        return true;
    }

    if (scripted_contact && motion.progress <= 6) {
        static_cast<void>(report_contact(x, y, state, motion.progress));
        return true;
    }

    std::uint8_t direction = static_cast<std::uint8_t>(state & 7);
    std::uint8_t progress = kPatrollerMotionUnits;
    bool blocked_turn = false;
    if (base43_chase) {
        progress = 18;
        direction = enemy_direction_toward(
            x, y, player_x_, player_y_, true);
        state = (state & ~7) | direction;
        state -= 0x100;
    } else if ((state & kPatrollerTargetXMask) != 0) {
        const auto target_x = static_cast<std::uint16_t>(
            (state & kPatrollerTargetXMask) >> 17);
        const auto target_y = static_cast<std::uint16_t>(
            (state & kPatrollerTargetYMask) >> 24);
        if (x == target_x && y == target_y) {
            state &= ~kPatrollerTargetXMask;
            direction = (static_cast<std::uint32_t>(state) & 0x80000000u) == 0
                ? 2u
                : 1u;
            state = (state & ~7) | direction;
            progress = 0;
        } else {
            direction = enemy_direction_toward(
                x, y, target_x, target_y, true);
            state = (state & ~7) | direction;
            if (direction == 0) {
                progress = 0;
            }
        }
    } else if (direction == 0) {
        direction = static_cast<std::uint8_t>(
            (state & kPatrollerStoredDirectionMask) >> 12);
        state = (state & ~7) | direction;
        const auto [dx, dy] = ice_direction_delta(direction);
        if (direction == 0 || !can_patroller_enter(
                static_cast<int>(x) + dx,
                static_cast<int>(y) + dy) ||
            retractable_spike_occupies(
                static_cast<int>(x) + dx,
                static_cast<int>(y) + dy)) {
            progress = 0;
        }
    } else {
        const auto [dx, dy] = ice_direction_delta(direction);
        if (!can_patroller_enter(
                static_cast<int>(x) + dx,
                static_cast<int>(y) + dy) ||
            retractable_spike_occupies(
                static_cast<int>(x) + dx,
                static_cast<int>(y) + dy)) {
            const auto stored_direction = opposite_direction(direction);
            state = (state & ~kPatrollerStoredDirectionMask) |
                (static_cast<std::int32_t>(stored_direction) << 12);
            state &= ~7;
            direction = 0;
            blocked_turn = true;
        }
    }

    level_.state_tiles[source] = state;
    if (direction == 0 || progress == 0) {
        motion = blocked_turn
            ? ObjectMotionState{
                  ObjectMotionPhase::Idle,
                  kPatrollerMotionUnits,
                  0,
                  0}
            : ObjectMotionState{};
        object_activity_ticks_[source] = kObjectActivityWakeTicks;
        static_cast<void>(report_contact(x, y, state, motion.progress));
        wake_object_physics_near(x, y);
        return true;
    }

    const auto [dx, dy] = ice_direction_delta(direction);
    const auto target_x = static_cast<int>(x) + dx;
    const auto target_y = static_cast<int>(y) + dy;
    if (!can_patroller_enter(target_x, target_y) ||
        retractable_spike_occupies(target_x, target_y)) {
        return true;
    }

    // method_325() tests the patroller's original tile after choosing its
    // destination. The source still carries its old pixel progress at this
    // point, which is what detects a hero crossing into the enemy tile.
    static_cast<void>(report_contact(x, y, state, motion.progress));
    const auto destination = index(
        static_cast<std::uint16_t>(target_x),
        static_cast<std::uint16_t>(target_y));
    move_object(
        source,
        destination,
        ObjectMotionPhase::Idle,
        progress,
        0,
        true);
    if (level_.base_tiles[destination] == base) {
        object_activity_ticks_[destination] = kObjectActivityWakeTicks;
        static_cast<void>(report_contact(
            target_x,
            target_y,
            level_.state_tiles[destination],
            progress));
    }
    return true;
}

bool GameplaySession::step_wall_crawler_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto source = index(x, y);
    if (level_.base_tiles[source] != 11) {
        return false;
    }
    if (is_hook_target(source)) {
        return true;
    }
    auto state = level_.state_tiles[source];
    auto& motion = object_motions_[source];
    const auto finish_source_frame = [&]() {
        // cGame.method_331() checks the original dispatcher coordinates after
        // the wall-following branch. A crawler that moved into the player's
        // tile is therefore not hit until that destination is processed on a
        // later scan position; a player left on the source tile is checked
        // even when the source base was cleared by the move.
        if (player_x_ == x && player_y_ == y) {
            static_cast<void>(apply_burn_damage(1));
        }
        if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kWallCrawlerMotionStep
                    ? motion.progress - kWallCrawlerMotionStep
                    : 0);
        }
        return true;
    };
    const auto destruction_frame = (state & 0xf00) >> 8;
    if (destruction_frame != 0) {
        if (destruction_frame >= 4) {
            level_.base_tiles[source] = kEmpty;
            level_.state_tiles[source] = -1;
            motion = {};
        } else if ((((world_ticks_ - 1u) >> 1u) & 1u) == 0) {
            level_.state_tiles[source] = state + 0x100;
        }
        return finish_source_frame();
    }

    if (level_.environment_tiles[source] != 0) {
        // bV_void()/method_331() starts the four-stage dissolve sequence as
        // soon as any packed water segment occupies the crawler's cell.
        level_.state_tiles[source] = (state & ~0xf00) | 0x100;
        return finish_source_frame();
    }

    if (motion.progress > 4) {
        return finish_source_frame();
    }

    const bool reversed = (state & 16) != 0;
    const auto direction = static_cast<std::uint8_t>(state & 7);
    auto move_to = [&](int target_x, int target_y, std::int32_t target_state) {
        if (!can_patroller_enter(target_x, target_y)) {
            return false;
        }
        const auto destination = index(
            static_cast<std::uint16_t>(target_x),
            static_cast<std::uint16_t>(target_y));
        level_.state_tiles[source] = target_state;
        move_object(
            source,
            destination,
            ObjectMotionPhase::Idle,
            kWallCrawlerMotionUnits,
            0,
            true);
        return true;
    };

    bool moved = false;
    if (direction != 0) {
        int normal_x = 0;
        int normal_y = 0;
        int move_x = 0;
        int move_y = 0;
        std::uint8_t first_turn = 0;
        std::uint8_t second_turn = 0;
        switch (direction) {
        case 1:
            normal_x = reversed ? -1 : 1;
            move_y = -1;
            first_turn = reversed ? 4 : 2;
            second_turn = reversed ? 2 : 4;
            break;
        case 2:
            normal_y = reversed ? -1 : 1;
            move_x = 1;
            first_turn = reversed ? 1 : 3;
            second_turn = reversed ? 3 : 1;
            break;
        case 3:
            normal_x = reversed ? 1 : -1;
            move_y = 1;
            first_turn = reversed ? 2 : 4;
            second_turn = reversed ? 4 : 2;
            break;
        case 4:
            normal_y = reversed ? 1 : -1;
            move_x = -1;
            first_turn = reversed ? 3 : 1;
            second_turn = reversed ? 1 : 3;
            break;
        default:
            break;
        }

        const bool forward_open = can_patroller_enter(
            static_cast<int>(x) + move_x,
            static_cast<int>(y) + move_y);
        const bool normal_open = can_patroller_enter(
            static_cast<int>(x) + normal_x,
            static_cast<int>(y) + normal_y);
        const bool diagonal_open = can_patroller_enter(
            static_cast<int>(x) + normal_x - move_x,
            static_cast<int>(y) + normal_y - move_y);
        if (forward_open && normal_open && diagonal_open) {
            if (motion.progress == 0) {
                moved = move_to(
                    static_cast<int>(x) + move_x,
                    static_cast<int>(y) + move_y,
                    state);
            }
        } else if (normal_open) {
            moved = move_to(
                static_cast<int>(x) + normal_x,
                static_cast<int>(y) + normal_y,
                (state & ~7) | first_turn);
        } else if (forward_open) {
            if (motion.progress == 0) {
                moved = move_to(
                    static_cast<int>(x) + move_x,
                    static_cast<int>(y) + move_y,
                    state);
            }
        } else {
            level_.state_tiles[source] = (state & ~7) | second_turn;
        }
    } else {
        if (x > 0 && level_.base_tiles[index(x - 1, y)] != kEmpty) {
            state = (state & ~7) | (reversed ? 1 : 3);
        } else if (y + 1 < level_.height &&
                   level_.base_tiles[index(x, y + 1)] != kEmpty) {
            state = (state & ~7) | (reversed ? 2 : 4);
        }
        if (x + 1 < level_.width &&
            level_.base_tiles[index(x + 1, y)] != kEmpty) {
            state = (state & ~7) | (reversed ? 3 : 1);
        }
        if (y + 1 < level_.height &&
            level_.base_tiles[index(x, y + 1)] != kEmpty) {
            state = (state & ~7) | (reversed ? 4 : 2);
        }
        level_.state_tiles[source] = state;
    }

    if (!moved && level_.base_tiles[source] == 11) {
        // The target method_331() calls method_61(1,64,0) after its
        // wall-following update, then decrements field_335 by five.
        return finish_source_frame();
    }
    wake_object_physics_near(x, y);
    return finish_source_frame();
}

bool GameplaySession::step_monkey_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto source = index(x, y);
    if (level_.base_tiles[source] != 45) {
        return false;
    }
    auto state = level_.state_tiles[source];
    const auto hit_count = static_cast<std::uint8_t>((state & 0x1c00) >> 10);
    const auto animation = static_cast<std::uint8_t>(state & 0xf);
    const auto duration = monkey_animation_duration(animation);
    auto animation_tick = static_cast<std::uint16_t>(
        (state & kMonkeyAnimationTickMask) >> 13);
    ++animation_tick;
    state = (state & ~kMonkeyAnimationTickMask) |
        (static_cast<std::int32_t>(animation_tick) << 13);
    level_.state_tiles[source] = state;
    object_motions_[source].progress =
        animation >= 4 && animation <= 9 ? 12 : 0;
    object_activity_ticks_[source] = kObjectActivityTicks;

    if (animation_tick <= duration / 2) {
        return true;
    }

    if (enemy_hit_by_dynamic_hazard(x, y)) {
        remove_enemy_with_effect(source);
        pending_events_.push_back(GameplayEvent::EnemyHurt);
        return true;
    }

    if (static_cast<std::uint16_t>(x) == player_x_ &&
        static_cast<std::uint16_t>(y) == player_y_ && animation != 10) {
        auto contact_direction = direction_code(player_motion_direction_);
        switch (animation) {
        case 4:
        case 5: contact_direction = 1; break;
        case 6: contact_direction = 2; break;
        case 7:
        case 8: contact_direction = 3; break;
        case 9: contact_direction = 4; break;
        default: break;
        }
        static_cast<void>(apply_damage(1, contact_direction));
    }

    int attack_x = x;
    int attack_y = y;
    // The port stores the hero's current facing in the same direction field
    // used for the last cell motion; this is the C++ counterpart of
    // field_326[field_233 & 7] at the target call sites.
    auto attack_direction = direction_code(player_motion_direction_);
    switch (animation) {
    case 4:
    case 5: ++attack_y; attack_direction = 1; break;
    case 6: --attack_x; attack_direction = 2; break;
    case 7:
    case 8: --attack_y; attack_direction = 3; break;
    case 9: ++attack_x; attack_direction = 4; break;
    case 10: attack_x = -1; attack_y = -1; break;
    default: break;
    }
    if (attack_x >= 0 && attack_y >= 0 && in_bounds(attack_x, attack_y) &&
        static_cast<std::uint16_t>(attack_x) == player_x_ &&
        static_cast<std::uint16_t>(attack_y) == player_y_) {
        // cGame.method_206() maps animations 4/5/6/7/8/9 to directions
        // 1/2/3/4 before calling method_61(1,48,direction).
        static_cast<void>(apply_damage(1, attack_direction));
    }

    if (animation_tick < duration) {
        return true;
    }

    const auto target_direction = enemy_direction_toward(
        x, y, player_x_, player_y_, true);
    const bool faces_left = animation == 0 || animation == 3 ||
        animation == 4 || animation == 7 || animation == 9;
    const bool target_is_left = target_direction == 4;
    std::uint8_t next_animation = 0;
    int destination_x = x;
    int destination_y = y;
    if (faces_left != target_is_left) {
        next_animation = target_is_left ? 3 : 2;
    } else {
        const auto [dx, dy] = ice_direction_delta(target_direction);
        destination_x += dx;
        destination_y += dy;
        const bool player_at_destination =
            in_bounds(destination_x, destination_y) &&
            static_cast<std::uint16_t>(destination_x) == player_x_ &&
            static_cast<std::uint16_t>(destination_y) == player_y_;
        if (target_is_left) {
            if (player_at_destination && animation != 0) {
                next_animation = 0;
                destination_x = x;
                destination_y = y;
            } else {
                switch (target_direction) {
                case 1: next_animation = 4; break;
                case 3: next_animation = 7; break;
                case 4: next_animation = 9; break;
                default: next_animation = 0; break;
                }
            }
        } else {
            if (player_at_destination && animation != 1) {
                next_animation = 1;
                destination_x = x;
                destination_y = y;
            } else {
                switch (target_direction) {
                case 1: next_animation = 5; break;
                case 2: next_animation = 6; break;
                case 3: next_animation = 8; break;
                default: next_animation = 1; break;
                }
            }
        }
    }

    const bool scripted_contact =
        (level_.trigger_tiles[source] & 0xff) == 35;
    if (scripted_contact || !in_bounds(destination_x, destination_y) ||
        level_.base_tiles[index(
            static_cast<std::uint16_t>(destination_x),
            static_cast<std::uint16_t>(destination_y))] != kEmpty) {
        if (destination_x != x || destination_y != y) {
            next_animation = 0;
        }
        destination_x = x;
        destination_y = y;
    }

    const auto next_state =
        (static_cast<std::int32_t>(hit_count) << 10) | next_animation;
    if (destination_x == x && destination_y == y) {
        level_.state_tiles[source] = next_state;
        object_motions_[source] = {};
    } else {
        level_.state_tiles[source] = next_state;
        move_object(
            source,
            index(
                static_cast<std::uint16_t>(destination_x),
                static_cast<std::uint16_t>(destination_y)),
            ObjectMotionPhase::Idle,
            0,
            0,
            true);
    }
    wake_object_physics_near(x, y);
    return true;
}

std::uint8_t GameplaySession::enemy_direction_toward(
    std::uint16_t x,
    std::uint16_t y,
    std::uint16_t target_x,
    std::uint16_t target_y,
    bool reject_blocked_vertical) const noexcept {
    const auto delta_x = static_cast<int>(x) - static_cast<int>(target_x);
    const auto delta_y = static_cast<int>(y) - static_cast<int>(target_y);
    const auto abs_x = std::abs(delta_x);
    const auto abs_y = std::abs(delta_y);
    std::uint8_t direction = 0;
    if (abs_x > abs_y) {
        direction = delta_x > 0 ? 4u : delta_x < 0 ? 2u : 0u;
        if (direction != 0) {
            const auto [dx, dy] = ice_direction_delta(direction);
            const auto next_x = static_cast<int>(x) + dx;
            const auto next_y = static_cast<int>(y) + dy;
            if (!can_patroller_enter(next_x, next_y) ||
                retractable_spike_occupies(next_x, next_y)) {
                direction = 0;
            }
        }
    }
    if (direction == 0) {
        direction = delta_y > 0 ? 1u : delta_y < 0 ? 3u : 0u;
        if (direction != 0 && reject_blocked_vertical) {
            const auto [dx, dy] = ice_direction_delta(direction);
            const auto next_x = static_cast<int>(x) + dx;
            const auto next_y = static_cast<int>(y) + dy;
            const bool next_has_water =
                in_bounds(next_x, next_y) &&
                level_.environment_tiles.size() == level_.tile_count() &&
                level_.environment_tiles[index(
                    static_cast<std::uint16_t>(next_x),
                    static_cast<std::uint16_t>(next_y))] != 0;
            if (!can_patroller_enter(next_x, next_y) ||
                next_has_water ||
                retractable_spike_occupies(next_x, next_y)) {
                direction = delta_x > 0 ? 4u : delta_x < 0 ? 2u : 0u;
                if (direction != 0) {
                    const auto [fallback_x, fallback_y] =
                        ice_direction_delta(direction);
                    const auto fallback_target_x =
                        static_cast<int>(x) + fallback_x;
                    const auto fallback_target_y =
                        static_cast<int>(y) + fallback_y;
                    if (!in_bounds(fallback_target_x, fallback_target_y) ||
                        level_.base_tiles[index(
                            static_cast<std::uint16_t>(fallback_target_x),
                            static_cast<std::uint16_t>(fallback_target_y))] !=
                            kEmpty) {
                        direction = 0;
                    }
                }
            }
        }
    }
    return direction;
}

std::uint8_t GameplaySession::player_animation_for_enemy_logic() const noexcept {
    if (!action_active_) {
        return 0;
    }
    const auto facing = direction_code(action_direction_);
    if (player_x_ == 0 || player_y_ == 0 ||
        player_x_ + 1 >= level_.width || player_y_ + 1 >= level_.height) {
        return action_animation_;
    }
    const auto player_tile = index(player_x_, player_y_);
    const auto environment_cell = player_tile < level_.environment_tiles.size()
        ? level_.environment_tiles[player_tile]
        : 0;
    return map_player_animation_request(
        action_animation_,
        facing,
        true,
        environment_cell,
        level_.base_tiles[player_tile + level_.width]);
}

bool GameplaySession::can_patroller_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    const auto trigger_value = level_.trigger_tiles[tile];
    const auto trigger = trigger_value & 0xff;
    // Exact cGame.method_310() predicate used by methods 206, 324, 325 and
    // 331. Trigger 7 is passable only after its linked door state is open.
    return trigger != 14 && trigger != 33 && trigger != 4 && trigger != 32 &&
        (trigger != 7 || ((trigger_value >> 8) & 0xf0) != 0);
}

bool GameplaySession::moving_object_overlaps_tile(
    int tile_x,
    int tile_y,
    int object_x,
    int object_y) const noexcept {
    if (std::abs(tile_x - object_x) > 1 || std::abs(tile_y - object_y) > 1 ||
        !in_bounds(object_x, object_y)) {
        return false;
    }
    const auto object = index(
        static_cast<std::uint16_t>(object_x),
        static_cast<std::uint16_t>(object_y));
    const auto direction = static_cast<std::uint8_t>(level_.state_tiles[object] & 7);
    const auto progress = direction == 0 ? 0 : object_motions_[object].progress;
    const auto [move_x, move_y] = ice_direction_delta(direction);
    const auto tile_pixel_x = tile_x * 24;
    const auto tile_pixel_y = tile_y * 24;
    const auto object_pixel_x = object_x * 24 - move_x * progress;
    const auto object_pixel_y = object_y * 24 - move_y * progress;
    return std::abs(tile_pixel_x - object_pixel_x) < 24 &&
        std::abs(tile_pixel_y - object_pixel_y) < 24;
}

bool GameplaySession::patroller_overlaps_player(
    int object_x,
    int object_y,
    std::int32_t object_state,
    std::uint8_t object_progress) const noexcept {
    if (!in_bounds(object_x, object_y) ||
        std::abs(object_x - static_cast<int>(player_x_)) > 1 ||
        std::abs(object_y - static_cast<int>(player_y_)) > 1) {
        return false;
    }

    constexpr std::array<int, 5> direction_x{0, 0, -1, 0, 1};
    constexpr std::array<int, 5> direction_y{0, 1, 0, -1, 0};
    const auto object_direction = static_cast<std::uint8_t>(object_state & 7);
    const auto player_direction = player_turning_
        ? 0u
        : direction_code(player_motion_direction_);
    const auto player_progress = player_turning_ ? 0 : player_motion_ticks_;
    const auto object_dx = object_direction < direction_x.size()
        ? direction_x[object_direction]
        : 0;
    const auto object_dy = object_direction < direction_y.size()
        ? direction_y[object_direction]
        : 0;
    const auto player_dx = player_direction < direction_x.size()
        ? direction_x[player_direction]
        : 0;
    const auto player_dy = player_direction < direction_y.size()
        ? direction_y[player_direction]
        : 0;
    const auto object_pixel_x = object_x * kTileSize +
        object_dx * static_cast<int>(object_progress);
    const auto object_pixel_y = object_y * kTileSize +
        object_dy * static_cast<int>(object_progress);
    const auto player_pixel_x = static_cast<int>(player_x_) * kTileSize +
        player_dx * static_cast<int>(player_progress);
    const auto player_pixel_y = static_cast<int>(player_y_) * kTileSize +
        player_dy * static_cast<int>(player_progress);
    return std::abs(object_pixel_x - player_pixel_x) < kTileSize &&
        std::abs(object_pixel_y - player_pixel_y) < kTileSize;
}

bool GameplaySession::strike_enemy(std::size_t tile) {
    const auto base = level_.base_tiles[tile];
    if (base != 19 && base != 43 && base != 45 && base != 46 && base != 49) {
        return false;
    }
    if (base == 46 || base == 49) {
        // The original collision routine reports the hit but deliberately skips
        // the ordinary enemy hurt transition for these two objects.
    } else if (base == 43 && (level_.state_tiles[tile] & 0xf8) == 0) {
        auto state = level_.state_tiles[tile];
        if ((state & 0x18000) == 0) {
            remove_enemy_with_effect(tile);
        } else {
            state -= 0x8000;
            const auto x = static_cast<std::uint16_t>(tile % level_.width);
            const auto y = static_cast<std::uint16_t>(tile / level_.width);
            state = (state & ~kPatrollerTargetXMask) |
                (static_cast<std::int32_t>(x) << 17);
            state = (state & ~kPatrollerTargetYMask) |
                (static_cast<std::int32_t>(y) << 24);
            if ((state & 7) == 1 || (state & 7) == 3) {
                state = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(state) | 0x80000000u);
            } else {
                state = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(state) & 0x7fffffffu);
            }
            level_.state_tiles[tile] = (state & ~0xf8) | 0x78;
            object_motions_[tile] = {};
        }
    } else if (base == 45) {
        auto hits = (level_.state_tiles[tile] & 0x1c00) >> 10;
        if (hits >= 3) {
            remove_enemy_with_effect(tile);
        } else {
            ++hits;
            level_.state_tiles[tile] = 0xA | (hits << 10);
            level_.state_tiles[tile] = (level_.state_tiles[tile] & ~0xf8) | 0x78;
            object_motions_[tile] = {};
        }
    } else {
        level_.state_tiles[tile] = (level_.state_tiles[tile] & ~0xf8) | 0x78;
        object_motions_[tile] = {};
    }
    // cGame.method_335()/method_345() wake the struck enemy's field_336
    // neighborhood. Keep dispatching the hurt countdown until it reaches
    // zero; otherwise the discrete port leaves a patroller frozen forever
    // once its old activity window expires.
    if (level_.base_tiles[tile] == base) {
        object_activity_ticks_[tile] = kObjectActivityTicks;
    }
    pending_events_.push_back(GameplayEvent::EnemyHurt);
    return true;
}

bool GameplaySession::step_ice_wasp_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto tile = index(x, y);
    if (level_.base_tiles[tile] != 46) {
        return false;
    }

    auto state = level_.state_tiles[tile];
    auto animation = static_cast<std::uint8_t>(state & 31);
    auto animation_tick = static_cast<std::uint16_t>((state & 8160) >> 5);
    auto& motion = object_motions_[tile];

    if ((level_.trigger_tiles[tile] & 0xff) == 35) {
        animation_tick = static_cast<std::uint16_t>(
            (animation_tick + 1u) %
            (ice_wasp_animation_duration(animation) + 1u));
        level_.state_tiles[tile] = static_cast<std::int32_t>(animation_tick << 5);
        return true;
    }

    if (animation == 8 || animation == 9) {
        if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kObjectStep
                    ? motion.progress - kObjectStep
                    : 0);
            if ((player_x_ == x && player_y_ == y) ||
                (player_x_ == x && player_y_ == y + 1 &&
                 motion.progress <= kObjectStep)) {
                static_cast<void>(apply_damage(
                    1, static_cast<std::uint8_t>(animation & 7u)));
            }
            return true;
        }
        const auto below = index(x, static_cast<std::uint16_t>(y + 1));
        if (level_.base_tiles[below] == kEmpty) {
            level_.state_tiles[tile] = animation;
            move_object(tile, below, ObjectMotionPhase::Idle, 18, 0, true);
        } else {
            level_.state_tiles[tile] = animation == 8 ? 10 : 11;
            motion = {};
        }
        return true;
    }

    const auto below = index(x, static_cast<std::uint16_t>(y + 1));
    if (level_.base_tiles[below] == kEmpty) {
        level_.state_tiles[tile] = (animation & 1u) == 0 ? 8 : 9;
        move_object(tile, below, ObjectMotionPhase::Idle, 18, 0, true);
        return true;
    }

    if (enemy_hit_by_dynamic_hazard(x, y)) {
        remove_enemy_with_effect(tile);
        pending_events_.push_back(GameplayEvent::EnemyHurt);
        return true;
    }

    const auto player_direction = direction_code(player_motion_direction_);
    const auto player_above = player_x_ == x &&
        static_cast<int>(player_y_) + 1 == y;
    const auto player_left = player_y_ == y &&
        static_cast<int>(player_x_) + 1 == x;
    const auto player_right = player_y_ == y &&
        static_cast<int>(player_x_) == x + 1;
    const bool player_is_adjacent = player_above || player_left || player_right;

    // These are the two explicit jInt==6 shortcuts in method_312(). They
    // are what make a wasp react while the hero crosses its row, instead of
    // waiting for the normal 28-tick idle animation to wrap around.
    const bool vertical_fast_pass =
        player_motion_ticks_ == 6 && player_y_ == y &&
        (player_direction == 1 || player_direction == 3) &&
        animation <= 3 &&
        ((player_x_ < x && level_.base_tiles[index(
              static_cast<std::uint16_t>(x - 1), y)] == kEmpty) ||
         (player_x_ > x && level_.base_tiles[index(
              static_cast<std::uint16_t>(x + 1), y)] == kEmpty));
    const bool horizontal_fast_pass =
        player_motion_ticks_ == 6 && player_x_ == x &&
        (player_direction == 2 || player_direction == 4) &&
        player_y_ < y && y > 0 &&
        level_.base_tiles[index(x, static_cast<std::uint16_t>(y - 1))] ==
            kEmpty;

    if (player_is_adjacent) {
        if (player_above) {
            animation = 17;
        } else if (player_left) {
            animation = 16;
        } else if (player_right) {
            animation = 15;
        }
        animation_tick = 0;
    } else if (horizontal_fast_pass) {
        animation = (animation == 0 || animation == 2) ? 6 : 7;
        animation_tick = 0;
    } else if (vertical_fast_pass) {
        animation = player_x_ < x ? 4 : 5;
        animation_tick = 0;
    } else {
        ++animation_tick;
        if (animation_tick == ice_wasp_projectile_tick(animation)) {
            std::uint8_t projectile_direction = 0;
            int projectile_x = x;
            int projectile_y = y;
            if (animation == 4) {
                projectile_direction = 4;
                --projectile_x;
            } else if (animation == 5) {
                projectile_direction = 2;
                ++projectile_x;
            } else if (animation == 6 || animation == 7) {
                projectile_direction = 1;
                --projectile_y;
            }
            if (projectile_direction != 0 &&
                in_bounds(projectile_x, projectile_y)) {
                const auto projectile = index(
                    static_cast<std::uint16_t>(projectile_x),
                    static_cast<std::uint16_t>(projectile_y));
                if (level_.base_tiles[projectile] == kEmpty) {
                    level_.base_tiles[projectile] = 21;
                    level_.state_tiles[projectile] = projectile_direction;
                    object_motions_[projectile] = ObjectMotionState{
                        ObjectMotionPhase::Idle,
                        kIceProjectileSpawnOffset,
                        0,
                        0};
                    object_activity_ticks_[projectile] =
                        kObjectActivityTicks;
                }
            }
        }

        if (animation_tick > ice_wasp_animation_duration(animation)) {
            animation_tick = 0;
            const auto target_direction = enemy_direction_toward(
                x, y, player_x_, player_y_, false);
            switch (target_direction) {
            case 1:
                animation = player_x_ == x && animation != 6 && animation != 7
                    ? (animation == 2 ? 6 : 7)
                    : (player_x_ < x ? 2 : 3);
                break;
            case 2:
                animation = player_y_ == y && animation != 5 ? 5 : 1;
                break;
            case 4:
                animation = player_y_ == y && animation != 4 ? 4 : 0;
                break;
            case 3:
            default:
                animation = player_x_ < x ? 0 : 1;
                break;
            }
        }
    }

    level_.state_tiles[tile] = static_cast<std::int32_t>(
        animation | (animation_tick << 5));
    object_activity_ticks_[tile] = kObjectActivityTicks;
    return true;
}

bool GameplaySession::step_base14_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto source = index(x, y);
    if (level_.base_tiles[source] != 14 || is_hook_target(source)) {
        return false;
    }

    auto state = level_.state_tiles[source];
    const auto timer = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(state) >> 8u) & 0xffu);
    auto direction = (state & 8) != 0 ? 4u : 2u;
    if (timer >= 20) {
        const auto side_x = direction == 4
            ? static_cast<int>(x) - 1
            : static_cast<int>(x) + 1;
        const auto side_base = in_bounds(side_x, y)
            ? level_.base_tiles[index(
                  static_cast<std::uint16_t>(side_x), y)]
            : 0xff;
        const auto side_open = side_base == kEmpty || side_base == 16 ||
            side_base == 19 || side_base == 43;
        if (can_accept_object(x, static_cast<int>(y) + 1) || side_open) {
            level_.state_tiles[source] =
                (state & ~0xff00) | (19 << 8);
        }
    } else {
        auto& motion = object_motions_[source];
        if (timer > 0) {
            level_.state_tiles[source] =
                (state & ~0xff00) |
                (static_cast<std::int32_t>(timer - 1) << 8);
            object_activity_ticks_[source] = kObjectActivityTicks;
        } else if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kObjectStep
                    ? motion.progress - kObjectStep
                    : 0);
        } else {
            auto destination_x = x;
            auto destination_y = y;
            if (can_accept_object(x, static_cast<int>(y) + 1)) {
                destination_y = static_cast<std::uint16_t>(y + 1);
                direction = 3;
            } else {
                const auto side_x = direction == 4
                    ? static_cast<int>(x) - 1
                    : static_cast<int>(x) + 1;
                if (can_accept_object(side_x, y)) {
                    destination_x = static_cast<std::uint16_t>(side_x);
                } else {
                    direction = 0;
                    const auto side_base = in_bounds(side_x, y)
                        ? level_.base_tiles[index(
                              static_cast<std::uint16_t>(side_x), y)]
                        : 0xff;
                    if (side_base != 16 && side_base != 19 &&
                        side_base != 43) {
                        // method_336() parks a blocked base-14 mover at
                        // timer 20 unless the side cell is one of the
                        // explicit enemy blockers.
                        state = (state & ~0xff00) | (20 << 8);
                    }
                }
            }

            if (destination_x != x || destination_y != y) {
                move_object(
                    source,
                    index(destination_x, destination_y),
                    ObjectMotionPhase::Idle,
                    kRockFallMotionUnits,
                    0,
                    true);
                const auto destination = index(destination_x, destination_y);
                level_.state_tiles[destination] =
                    (level_.state_tiles[destination] & ~7) | direction;
            } else {
                level_.state_tiles[source] =
                    (state & ~7) | direction;
            }
        }
    }

    // method_336() tests the object's current tile after advancing its
    // motion. It does not use the generic player-contact direction.
    if (player_x_ == x && player_y_ == y) {
        static_cast<void>(apply_damage(
            1, static_cast<std::uint8_t>(direction)));
    }
    return true;
}

void GameplaySession::begin_ice_projectile_impact(std::size_t tile) {
    level_.state_tiles[tile] |= 8;
    object_motions_[tile] = {};
}

bool GameplaySession::step_ice_projectile_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto tile = index(x, y);
    if (level_.base_tiles[tile] != 21) {
        return false;
    }

    const auto state = level_.state_tiles[tile];
    const auto direction = static_cast<std::uint8_t>(state & 7);
    auto& motion = object_motions_[tile];
    if ((state & 8) != 0) {
        if ((level_.trigger_tiles[tile] & 0xff) != 35) {
            ++motion.progress;
        }
        if (motion.progress >= kIceProjectileImpactSteps) {
            level_.base_tiles[tile] = kEmpty;
            level_.state_tiles[tile] = -1;
            motion = {};
            object_activity_ticks_[tile] = 0;
        } else {
            object_activity_ticks_[tile] = kObjectActivityTicks;
        }
        return true;
    }

    const auto [dx, dy] = ice_direction_delta(direction);
    if (dx == 0 && dy == 0) {
        begin_ice_projectile_impact(tile);
        object_activity_ticks_[tile] = kObjectActivityTicks;
        return true;
    }
    const auto target_x = static_cast<int>(x) + dx;
    const auto target_y = static_cast<int>(y) + dy;
    if (!in_bounds(target_x, target_y)) {
        begin_ice_projectile_impact(tile);
        object_activity_ticks_[tile] = kObjectActivityTicks;
        return true;
    }
    if ((player_x_ == x && player_y_ == y) ||
        (player_x_ == target_x && player_y_ == target_y &&
         motion.progress <= kIceProjectileStep)) {
        // cGame.method_306(48) uses method_61(2,48,0).
        static_cast<void>(apply_damage(2));
    }

    if (motion.progress > 0) {
        motion.progress = static_cast<std::uint8_t>(
            motion.progress > kIceProjectileStep
                ? motion.progress - kIceProjectileStep
                : 0);
        object_activity_ticks_[tile] = kObjectActivityTicks;
        return true;
    }

    const auto target = index(
        static_cast<std::uint16_t>(target_x),
        static_cast<std::uint16_t>(target_y));
    if (level_.base_tiles[target] == kEmpty) {
        level_.state_tiles[tile] = state;
        move_object(
            tile,
            target,
            ObjectMotionPhase::Idle,
            direction == 4 ? 12 : 24,
            0,
            true);
        object_activity_ticks_[target] = kObjectActivityWakeTicks;
        return true;
    }

    if (level_.base_tiles[target] == 21) {
        const auto other_direction = static_cast<std::uint8_t>(
            level_.state_tiles[target] & 7);
        const auto [other_dx, other_dy] = ice_direction_delta(other_direction);
        const auto ahead_x = target_x + other_dx;
        const auto ahead_y = target_y + other_dy;
        const auto moved_state = level_.state_tiles[tile];
        level_.base_tiles[tile] = kEmpty;
        level_.state_tiles[tile] = -1;
        object_motions_[tile] = {};
        object_activity_ticks_[tile] = 0;
        // Java method_334() calls kVoid(source) before rebuilding the
        // crossed spear. That wake is what keeps the spear recreated at the
        // source tile eligible for the next world scan.
        wake_object_physics_near(x, y);
        if (in_bounds(ahead_x, ahead_y)) {
            const auto ahead = index(
                static_cast<std::uint16_t>(ahead_x),
                static_cast<std::uint16_t>(ahead_y));
            if (level_.base_tiles[ahead] == kEmpty) {
                level_.base_tiles[ahead] = 21;
                level_.state_tiles[ahead] = level_.state_tiles[target];
                object_motions_[ahead] = ObjectMotionState{
                    ObjectMotionPhase::Idle,
                    kIceProjectileSpawnOffset,
                    0,
                    0};
            }
        }
        level_.state_tiles[target] = moved_state;
        object_motions_[target] = ObjectMotionState{
            ObjectMotionPhase::Idle,
            kIceProjectileSpawnOffset,
            0,
            0};
        object_activity_ticks_[target] = kObjectActivityWakeTicks;
        return true;
    }

    switch (level_.base_tiles[target]) {
    case 10:
    case 30:
        if (level_.state_tiles[target] < 1) {
            level_.state_tiles[target] = 1;
            // cGame.method_334() advances the terrain destruction state here
            // without emitting the ordinary terrain-break sound.
        }
        break;
    case 19:
    case 43:
    case 45:
    case 46:
        remove_enemy_with_effect(target);
        pending_events_.push_back(GameplayEvent::EnemyHurt);
        break;
    default:
        break;
    }
    begin_ice_projectile_impact(tile);
    object_activity_ticks_[target] = kObjectActivityWakeTicks;
    object_activity_ticks_[tile] = kObjectActivityTicks;
    return true;
}

bool GameplaySession::step_sword_knights() {
    bool changed = false;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            const auto top = index(x, y);
            const auto bottom = index(x, static_cast<std::uint16_t>(y + 1));
            if (level_.base_tiles[top] != 16 || level_.base_tiles[bottom] != 16) {
                continue;
            }

            auto state = level_.state_tiles[bottom];
            const auto direction = (state & 7) == 4 ? 4u : 2u;
            // method_337 uses x - field_325[direction]: state 4 attacks the
            // tile to the left, state 2 attacks the tile to the right.
            const auto attack_dx = direction == 4 ? -1 : 1;
            const auto attack_x = static_cast<int>(x) + attack_dx;
            const bool player_in_attack_line =
                in_bounds(attack_x, y) &&
                player_x_ == static_cast<std::uint16_t>(attack_x) &&
                (player_y_ == y || player_y_ == y + 1);
            auto progress = object_motions_[bottom].progress;
            if (progress == 0 && player_in_attack_line &&
                player_motion_ticks_ <= 12) {
                progress = 36;
            } else if (progress > 0) {
                --progress;
                if (player_in_attack_line && progress <= 11) {
                    static_cast<void>(apply_damage(1));
                }
            }

            level_.state_tiles[top] = state;
            level_.state_tiles[bottom] = state;
            object_motions_[top] = ObjectMotionState{
                ObjectMotionPhase::Idle, progress, 0, 0};
            object_motions_[bottom] = ObjectMotionState{
                ObjectMotionPhase::Idle, progress, 0, 0};
            if (progress > 0) {
                object_activity_ticks_[top] = kObjectActivityTicks;
                object_activity_ticks_[bottom] = kObjectActivityTicks;
                changed = true;
            }
            if (enemy_hit_by_dynamic_hazard(x, y) ||
                enemy_hit_by_dynamic_hazard(x, static_cast<std::uint16_t>(y + 1))) {
                remove_enemy_with_effect(bottom);
                pending_events_.push_back(GameplayEvent::EnemyHurt);
                changed = true;
            }
        }
    }
    return changed;
}

bool GameplaySession::enemy_hit_by_dynamic_hazard(
    std::uint16_t x,
    std::uint16_t y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }

    if (y > 0) {
        const auto above = index(x, static_cast<std::uint16_t>(y - 1));
        // i.hBoolean() accepts the impact at <=6 remaining pixels. Even a
        // stationary frozen shell can crush a base-49 enemy underneath it.
        if (object_motions_[above].progress <= 6) {
            const auto above_base = level_.base_tiles[above];
            const bool above_is_falling_object = above_base == 0 ||
                above_base == 1 || above_base == 8 || above_base == 9;
            if ((above_is_falling_object &&
                 ((level_.state_tiles[above] & 7) == 3 ||
                  (level_.base_tiles[index(x, y)] != 16 && above_base != 1))) ||
                above_base == 46 || above_base == 14 || above_base == 48) {
                return true;
            }
        }
    }

    const auto side_is_active_blade = [this, y](int side_x, bool right_side) {
        if (!in_bounds(side_x, y)) {
            return false;
        }
        const auto side = index(
            static_cast<std::uint16_t>(side_x), y);
        if (level_.base_tiles[side] != 14 ||
            object_motions_[side].progress > 0) {
            return false;
        }
        const auto state = level_.state_tiles[side];
        // cGame.method_343() only kills on the side toward which the blade
        // currently sweeps. Direction 3 is the vertical/downward pose.
        return (state & 7) != 3 && ((state & 8) != 0) == right_side;
    };
    return side_is_active_blade(static_cast<int>(x) + 1, true) ||
        side_is_active_blade(static_cast<int>(x) - 1, false);
}

void GameplaySession::remove_enemy_with_effect(std::size_t tile) {
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    if (level_.base_tiles[tile] == 16) {
        const auto top = y > 0 && level_.base_tiles[index(x, y - 1)] == 16
            ? index(x, y - 1)
            : tile;
        const auto bottom = y + 1 < level_.height &&
                level_.base_tiles[index(x, y + 1)] == 16
            ? index(x, y + 1)
            : tile;
        for (const auto part : std::array<std::size_t, 2>{top, bottom}) {
            level_.base_tiles[part] = kEmpty;
            level_.state_tiles[part] = -1;
            object_motions_[part] = {};
            object_activity_ticks_[part] = 0;
        }
        spawn_effect(
            GameplayEffectKind::EnemyDeath,
            static_cast<std::uint16_t>(top % level_.width),
            static_cast<std::uint16_t>(top / level_.width),
            0,
            kEnemyDeathEffectSteps);
        advance_combat_gate();
        return;
    }
    level_.base_tiles[tile] = kEmpty;
    level_.state_tiles[tile] = -1;
    object_motions_[tile] = {};
    spawn_effect(
        GameplayEffectKind::EnemyDeath,
        x,
        y,
        0,
        kEnemyDeathEffectSteps);
    // The original decrements the currently active arena, not a per-enemy tag.
    advance_combat_gate();
}

}  // namespace dr
