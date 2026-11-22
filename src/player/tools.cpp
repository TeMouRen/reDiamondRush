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

bool GameplaySession::step_action() {
    if (!action_active_) {
        return false;
    }
    if (action_kind_ == ActionKind::Hook) {
        return step_hook();
    }
    ++action_ticks_;
    if (action_kind_ == ActionKind::Unlock) {
        bool unlocked = false;
        if (!action_hit_applied_ && action_ticks_ >= kUnlockCommitStep) {
            action_hit_applied_ = true;
            unlocked = commit_unlock_action();
        }
        if (action_ticks_ >= kUnlockAnimationSteps) {
            action_active_ = false;
            action_kind_ = ActionKind::None;
            action_hit_applied_ = false;
            action_ticks_ = 0;
            action_animation_ = 0;
            unlock_tile_.reset();
        }
        return unlocked;
    }
    bool hit = false;
    if (!action_hit_applied_ && action_ticks_ >= 3) {
        action_hit_applied_ = true;
        hit = strike_tool_target();
    }
    const auto blocked_animation = action_animation_ >= 41 && action_animation_ <= 44;
    const auto vertical = action_direction_ == MoveDirection::Up ||
        action_direction_ == MoveDirection::Down;
    const auto duration = blocked_animation
        ? (vertical ? kVerticalBlockedStrikeAnimationSteps
                    : kHorizontalBlockedStrikeAnimationSteps)
        : (action_direction_ == MoveDirection::Up
               ? kUpStrikeAnimationSteps
               : kHorizontalStrikeAnimationSteps);
    if (action_ticks_ >= duration) {
        action_active_ = false;
        action_kind_ = ActionKind::None;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_animation_ = 0;
    }
    return hit;
}

bool GameplaySession::begin_tool_action(MoveDirection facing) {
    const auto direction_code = [](MoveDirection direction) noexcept {
        switch (direction) {
        case MoveDirection::Up: return 1;
        case MoveDirection::Right: return 2;
        case MoveDirection::Down: return 3;
        case MoveDirection::Left: return 4;
        }
        return 1;
    };
    const auto move_direction = [](int direction) noexcept {
        switch (direction) {
        case 1: return MoveDirection::Up;
        case 2: return MoveDirection::Right;
        case 3: return MoveDirection::Down;
        case 4: return MoveDirection::Left;
        default: return MoveDirection::Up;
        }
    };

    const int facing_code = direction_code(facing);
    int hook_direction = -1;
    int hook_preference = 0;
    bool hook_ambiguous = false;
    if (tool_state_ >= 2 && level_.width > 3) {
        for (const int candidate_direction : {2, 4}) {
            const int dx = candidate_direction == 2 ? 1 : -1;
            const bool has_full_reach = dx > 0
                ? player_x_ < static_cast<std::uint16_t>(level_.width - 3)
                : player_x_ > 3;
            if (!has_full_reach) {
                continue;
            }
            for (int distance = 1; distance <= 3; ++distance) {
                const auto x = static_cast<int>(player_x_) + dx * distance;
                const auto tile = index(static_cast<std::uint16_t>(x), player_y_);
                const auto base = level_.base_tiles[tile];
                const auto state = level_.state_tiles[tile];
                if (is_closed_door(x, player_y_)) {
                    break;
                }
                if (base == 48 && (state & 8) != 0) {
                    continue;
                }
                if (base == kEmpty) {
                    continue;
                }
                if (!can_select_hook_target(base, state) || distance == 1) {
                    break;
                }
                if (base == 11 || base == 19 || base == 43) {
                    hook_preference |= candidate_direction;
                }
                if (hook_direction >= 0) {
                    hook_ambiguous = true;
                    hook_direction = hook_preference == 2 ? 2 :
                        hook_preference == 4 ? 4 : -1;
                } else {
                    hook_direction = candidate_direction;
                }
                break;
            }
        }
    }

    int hammer_direction = -1;
    if (tool_state_ >= 1) {
        constexpr std::array<int, 12> kTargetDx{
            0, 1, 0, -1, 1, 1, -1, -1, 0, 2, 0, -2};
        constexpr std::array<int, 12> kTargetDy{
            -1, 0, 1, 0, -1, 1, 1, -1, -2, 0, 2, 0};
        constexpr std::array<int, 12> kMotionMasks{
            0, 0, 0, 0, 3, 6, 12, 9, 1, 2, 4, 8};
        int target_count = 0;
        for (std::size_t candidate_index = 0;
             candidate_index < kTargetDx.size();
             ++candidate_index) {
            const auto x = static_cast<int>(player_x_) + kTargetDx[candidate_index];
            const auto y = static_cast<int>(player_y_) + kTargetDy[candidate_index];
            if (!in_bounds(x, y)) {
                continue;
            }
            const auto tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(y));
            const auto base = level_.base_tiles[tile];
            const auto state = level_.state_tiles[tile];
            const auto movement_direction = state & 7;
            bool moving_enemy = false;
            int selected_direction = -1;
            bool candidate = false;
            switch (base) {
            case 9:
            case 18:
            case 30:
                candidate = kMotionMasks[candidate_index] == 0;
                break;
            case 19:
            case 43:
                moving_enemy = (state & 0xf8) == 0;
                break;
            case 45:
                moving_enemy = (state & 0xf) != 10;
                break;
            case 46:
            case 49:
            case 50:
                if (kMotionMasks[candidate_index] == 0) {
                    ++target_count;
                    candidate = true;
                }
                break;
            default:
                break;
            }

            if (moving_enemy) {
                if (kMotionMasks[candidate_index] == 0) {
                    selected_direction = static_cast<int>(candidate_index) + 1;
                } else if (object_motions_[tile].progress >= 12) {
                    if ((kMotionMasks[candidate_index] & 1) != 0 &&
                        movement_direction == 3) {
                        selected_direction = kTargetDx[candidate_index] == 0 ? 1 :
                            kTargetDx[candidate_index] < 0 ? 4 : 2;
                    } else if ((kMotionMasks[candidate_index] & 8) != 0 &&
                               movement_direction == 2) {
                        selected_direction = kTargetDy[candidate_index] == 0 ? 4 :
                            kTargetDy[candidate_index] < 0 ? 1 : 3;
                    }
                }
                if (selected_direction != -1) {
                    candidate = true;
                    ++target_count;
                }
            }

            if (!candidate) {
                continue;
            }
            if (target_count == 0) {
                if (facing_code == static_cast<int>(candidate_index) + 1) {
                    hammer_direction = facing_code;
                } else if (hammer_direction < 0) {
                    hammer_direction = static_cast<int>(candidate_index) + 1;
                }
            } else if (target_count != 1) {
                hammer_direction = facing_code;
                break;
            } else {
                hammer_direction = selected_direction;
            }
        }
    }

    int selected_direction = facing_code;
    bool use_hook = false;
    if (hammer_direction > 0 && hook_direction == facing_code) {
        use_hook = true;
    } else if (hammer_direction > 0 && hook_direction < 0 && !hook_ambiguous) {
        selected_direction = hammer_direction;
    } else if (hammer_direction >= 0 || hook_direction <= 0 || hook_ambiguous) {
        if (hook_ambiguous && (facing_code == 2 || facing_code == 4)) {
            use_hook = true;
        } else if (hook_ambiguous && hook_direction > 0) {
            use_hook = true;
            selected_direction = hook_direction;
        }
    } else {
        use_hook = true;
        selected_direction = hook_direction;
    }

    if (use_hook) {
        // The hint is consumed when the hook is selected, before launch checks.
        const auto player_tile = index(player_x_, player_y_);
        if (level_.trigger_tiles[player_tile] == kHookHintMarker) {
            tool_hint_ = ToolHint::None;
            clear_connected_trigger_group(player_tile, kToolHintTrigger);
        }
        if (begin_hook(move_direction(selected_direction))) {
            return true;
        }
    }

    action_kind_ = ActionKind::Strike;
    action_active_ = true;
    action_hit_applied_ = false;
    action_ticks_ = 0;
    action_direction_ = move_direction(selected_direction);
    action_animation_ = action_direction_ == MoveDirection::Up ? 13u :
        action_direction_ == MoveDirection::Right ? 14u :
        action_direction_ == MoveDirection::Down ? 15u : 16u;
    return true;
}

bool GameplaySession::can_select_hook_target(
    std::uint8_t base,
    std::int32_t state) const noexcept {
    if (base == 48 && (state & 8) != 0) {
        return false;
    }
    switch (base) {
    case 0:
    case 1:
    case 8:
    case 9:
    case 11:
    case 14:
    case 19:
    case 43:
    case 47:
    case 48:
        return true;
    default:
        return false;
    }
}

bool GameplaySession::can_attach_hook_target(
    std::uint8_t base,
    std::int32_t state) const noexcept {
    if (base == 48 && (state & 8) != 0) {
        return false;
    }
    switch (base) {
    case 0:
    case 1:
    case 2:
    case 4:
    case 5:
    case 6:
    case 7:
    case 8:
    case 9:
    case 11:
    case 14:
    case 19:
    case 43:
    case 47:
    case 48:
    case 49:
        return true;
    default:
        return false;
    }
}

bool GameplaySession::begin_hook(MoveDirection direction) {
    const int dx = direction == MoveDirection::Right ? 1 : -1;
    for (int distance = 1; distance <= 3; ++distance) {
        const auto x = static_cast<int>(player_x_) + dx * distance;
        if (!in_bounds(x, player_y_) || is_closed_door(x, player_y_)) {
            break;
        }
        const auto tile = index(static_cast<std::uint16_t>(x), player_y_);
        const auto base = level_.base_tiles[tile];
        const auto state = level_.state_tiles[tile];
        if (base == 48 && (state & 8) != 0) {
            continue;
        }
        if (base == kEmpty) {
            continue;
        }
        if (distance == 1 || !can_select_hook_target(base, state)) {
            break;
        }
        const auto tip_x = static_cast<std::uint16_t>(
            static_cast<int>(player_x_) + dx);
        const auto tip = index(tip_x, player_y_);
        if (level_.base_tiles[tip] != kEmpty) {
            return false;
        }
        action_kind_ = ActionKind::Hook;
        action_active_ = true;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_direction_ = direction;
        action_animation_ = hook_action_animation(false);
        hook_phase_ = HookPhase::Extending;
        hook_tip_x_ = tip_x;
        hook_target_x_ = static_cast<std::uint16_t>(x);
        hook_target_y_ = player_y_;
        hook_progress_ = kHookMotionUnits;
        hook_distance_ = 0;
        hook_target_original_state_ = -1;
        level_.base_tiles[tip] = 32;
        level_.state_tiles[tip] = 4 | (dx > 0 ? 1 : 0);
        // Java case 6 seeds the first hook segment with cByte=30. It is not
        // dispatched until the following world pass.
        object_activity_ticks_[tip] = kHookSegmentStartActivityTicks;
        object_motions_[tip] = ObjectMotionState{
            dx > 0 ? ObjectMotionPhase::HookExtendRight
                   : ObjectMotionPhase::HookExtendLeft,
            kHookMotionUnits,
            0,
            0};
        return true;
    }
    return false;
}

std::uint8_t GameplaySession::hook_action_animation(bool pulling) const noexcept {
    const bool faces_left = action_direction_ == MoveDirection::Left;
    auto animation = static_cast<std::uint8_t>(
        pulling ? (faces_left ? 23u : 21u) : (faces_left ? 22u : 20u));
    if (player_y_ + 1 >= level_.height) {
        return animation;
    }

    const auto support = level_.base_tiles[
        index(player_x_, static_cast<std::uint16_t>(player_y_ + 1))];
    if (support != kEmpty && support != 14) {
        return animation;
    }

    switch (animation) {
    case 20: return 30;
    case 21: return 32;
    case 22: return 31;
    case 23: return 33;
    default: return animation;
    }
}

bool GameplaySession::step_hook() {
    ++action_ticks_;
    const int dx = action_direction_ == MoveDirection::Right ? 1 : -1;
    const auto wake_hook_dispatch_neighborhood = [this](std::uint16_t x) {
        // bX_void() writes cByte=24 for the current segment and then calls
        // q_void_int_int(), which leaves the complete 3x3 neighborhood at
        // the wake value 48. Keep both writes explicit: the former is the
        // source state, while the latter is what later map dispatch sees.
        object_activity_ticks_[index(x, player_y_)] = kObjectActivityTicks;
        wake_object_physics_near(x, player_y_);
    };
    if (hook_phase_ == HookPhase::Extending) {
        const auto tip = index(hook_tip_x_, player_y_);
        if (hook_progress_ > 0) {
            hook_progress_ = static_cast<std::uint8_t>(
                hook_progress_ > kHookStep ? hook_progress_ - kHookStep : 0);
            object_motions_[tip].progress = hook_progress_;
            wake_hook_dispatch_neighborhood(hook_tip_x_);
            return true;
        }
        const auto next_x = static_cast<int>(hook_tip_x_) + dx;
        if (!in_bounds(next_x, player_y_)) {
            wake_hook_dispatch_neighborhood(hook_tip_x_);
            cancel_hook();
            return false;
        }
        const auto next = index(static_cast<std::uint16_t>(next_x), player_y_);
        if (level_.base_tiles[next] != kEmpty &&
            can_attach_hook_target(level_.base_tiles[next], level_.state_tiles[next])) {
            wake_hook_dispatch_neighborhood(hook_tip_x_);
            hook_target_x_ = static_cast<std::uint16_t>(next_x);
            hook_target_y_ = player_y_;
            contact_hook_target(next);
            return true;
        }
        const auto trigger = level_.trigger_tiles[next] & 0xff;
        const auto tip_state = level_.state_tiles[tip];
        const auto remaining_segments = tip_state >> 1;
        if (level_.base_tiles[next] != kEmpty || trigger == 14 || trigger == 33 ||
            is_closed_door(next_x, player_y_) || remaining_segments <= 0) {
            wake_hook_dispatch_neighborhood(hook_tip_x_);
            cancel_hook();
            return false;
        }
        wake_hook_dispatch_neighborhood(hook_tip_x_);
        hook_tip_x_ = static_cast<std::uint16_t>(next_x);
        hook_progress_ = kHookMotionUnits;
        level_.base_tiles[next] = 32;
        level_.state_tiles[next] = ((remaining_segments - 1) << 1) |
            (tip_state & 1);
        // bX_void() creates the next segment with cByte=30, then calls
        // q_void_int_int(current), which wakes the surrounding 3x3 cells to
        // 48. The Java aO() pass scans x in ascending order: a rightward
        // segment is therefore dispatched again in this same pass, while a
        // leftward segment has already passed the scan cursor and waits for
        // the next pass.
        object_activity_ticks_[next] = kObjectActivityWakeTicks;
        object_motions_[next] = ObjectMotionState{
            dx > 0 ? ObjectMotionPhase::HookExtendRight
                   : ObjectMotionPhase::HookExtendLeft,
            kHookMotionUnits,
            0,
            0};
        if (dx > 0) {
            // bd() sees the newly-created right segment later in the same
            // aO() scan and applies one 6-unit progress step immediately.
            hook_progress_ = static_cast<std::uint8_t>(kHookMotionUnits - kHookStep);
            object_motions_[next].progress = hook_progress_;
        }
        return true;
    }
    if (hook_phase_ != HookPhase::Pulling) {
        cancel_hook();
        return false;
    }
    const auto target = index(hook_target_x_, hook_target_y_);
    if (hook_progress_ > 0) {
        hook_progress_ = static_cast<std::uint8_t>(
            hook_progress_ > kHookStep ? hook_progress_ - kHookStep : 0);
        object_motions_[target].progress = hook_progress_;
        if ((hook_distance_ == 1 || hook_distance_ == -1) && hook_progress_ <= 6) {
            const auto animation = hook_action_animation(true);
            if (action_animation_ != animation) {
                action_animation_ = animation;
                action_ticks_ = 0;
            }
        }
        return true;
    }
    const int pull_dx = hook_distance_ > 0 ? 1 : -1;
    hook_distance_ = static_cast<std::int8_t>(hook_distance_ - pull_dx);
    if (hook_distance_ != 0) {
        move_hook_target(pull_dx);
        return true;
    }
    level_.state_tiles[target] = hook_target_original_state_;
    object_motions_[target] = {};
    // method_263() calls method_345(current - var1) after the final transfer,
    // where var1 is the last pull direction. This is the previous source
    // cell, not an unconditional target-centered wake.
    const int final_pull_dx = action_direction_ == MoveDirection::Right ? -1 : 1;
    const int final_source_x = static_cast<int>(hook_target_x_) - final_pull_dx;
    if (in_bounds(final_source_x, hook_target_y_)) {
        wake_object_physics_near(
            static_cast<std::uint16_t>(final_source_x), hook_target_y_);
    }
    if (hook_target_x_ == player_x_ && hook_target_y_ == player_y_) {
        static_cast<void>(collect_at_player());
    }
    clear_hook_chain();
    action_active_ = false;
    action_kind_ = ActionKind::None;
    action_ticks_ = 0;
    action_animation_ = 0;
    hook_phase_ = HookPhase::None;
    hook_target_original_state_ = -1;
    return true;
}

void GameplaySession::contact_hook_target(std::size_t target) {
    hook_phase_ = HookPhase::Pulling;
    hook_progress_ = 0;
    hook_distance_ = static_cast<std::int8_t>(
        static_cast<int>(player_x_) - static_cast<int>(hook_target_x_));
    // Bit 31 is a valid movement marker; preserve the complete signed state,
    // including the frozen object's appearance bits.
    auto state = level_.state_tiles[target];
    const auto base = level_.base_tiles[target];
    if (base == 1 || base == 2 || base == 4 || base == 5 ||
        base == 6 || base == 7) {
        hook_distance_ = static_cast<std::int8_t>(hook_distance_ -
            (action_direction_ == MoveDirection::Right ? 1 : -1));
    }
    if (base == 0 || base == 8 || base == 9 || base == 47) {
        state &= ~0x7000;
        state &= ~0x200;
    }
    hook_target_original_state_ = state;
    // Keep the contact frame's direction paired with its existing motion.
    // The pull direction is installed together with the first tile transfer.
    pending_events_.push_back(GameplayEvent::Hooking);
}

void GameplaySession::move_hook_target(int dx) {
    const auto source_x = hook_target_x_;
    const auto destination_x = static_cast<std::uint16_t>(
        static_cast<int>(source_x) + dx);
    if (!in_bounds(destination_x, hook_target_y_)) {
        cancel_hook();
        return;
    }
    const auto source = index(source_x, hook_target_y_);
    const auto destination = index(destination_x, hook_target_y_);
    // A pulled object stops in front of the hero. It must never overwrite the
    // hero or another object while the hook animation is being resolved.
    const auto moved_base = level_.base_tiles[source];
    const bool collectible_target = moved_base == 1 || moved_base == 2 ||
        moved_base == 4 || moved_base == 5 || moved_base == 6 || moved_base == 7;
    if (destination_x == player_x_ && hook_target_y_ == player_y_ &&
        !collectible_target) {
        cancel_hook();
        return;
    }
    if (level_.base_tiles[destination] != kEmpty &&
        level_.base_tiles[destination] != 32) {
        cancel_hook();
        return;
    }
    if (level_.base_tiles[destination] == 32) {
        // method_263 consumes the hook segment as the target advances along
        // the chain. It is not an object being overwritten.
        level_.base_tiles[destination] = kEmpty;
        level_.state_tiles[destination] = -1;
        object_motions_[destination] = {};
    }
    auto moved_state = (hook_target_original_state_ & ~7) | (dx < 0 ? 4 : 2);
    if (moved_base == 48) {
        if ((moved_state & 8) == 0) {
            if (dx > 0) {
                moved_state |= 16;
                hook_target_original_state_ |= 16;
            } else {
                moved_state &= ~16;
                hook_target_original_state_ &= ~16;
            }
        }
        const auto companion_y = static_cast<int>(hook_target_y_) +
            ((moved_state & 8) == 0 ? -1 : 1);
        if (!in_bounds(destination_x, companion_y)) {
            cancel_hook();
            return;
        }
        const auto companion_source = index(
            source_x, static_cast<std::uint16_t>(companion_y));
        const auto companion_destination = index(
            destination_x, static_cast<std::uint16_t>(companion_y));
        if (level_.base_tiles[companion_destination] != kEmpty) {
            cancel_hook();
            return;
        }
        level_.base_tiles[companion_destination] = level_.base_tiles[companion_source];
        level_.state_tiles[companion_destination] = level_.state_tiles[companion_source];
        object_motions_[companion_destination] = ObjectMotionState{
            dx < 0 ? ObjectMotionPhase::PulledLeft : ObjectMotionPhase::PulledRight,
            kHookMotionUnits,
            0,
            0};
        level_.base_tiles[companion_source] = kEmpty;
        level_.state_tiles[companion_source] = -1;
        object_motions_[companion_source] = {};
    }
    level_.base_tiles[destination] = moved_base;
    level_.state_tiles[destination] = moved_state;
    object_motions_[destination] = ObjectMotionState{
        dx < 0 ? ObjectMotionPhase::PulledLeft : ObjectMotionPhase::PulledRight,
        kHookMotionUnits,
        0,
        0};
    // cGame.method_263() calls method_345() after every hook transfer. The
    // pulled object therefore re-enters the falling-object dispatcher as soon
    // as the hook animation has finished; without this wake the new cell can
    // remain permanently dormant when it has no support below it.
    object_activity_ticks_[destination] = kObjectActivityTicks;
    level_.base_tiles[source] = kEmpty;
    level_.state_tiles[source] = -1;
    object_motions_[source] = {};
    wake_object_physics_near(source_x, hook_target_y_);
    hook_target_x_ = destination_x;
    hook_progress_ = kHookMotionUnits;
}

void GameplaySession::cancel_hook() {
    clear_hook_chain();
    action_active_ = false;
    action_kind_ = ActionKind::None;
    action_ticks_ = 0;
    action_animation_ = 0;
    hook_phase_ = HookPhase::None;
    hook_progress_ = 0;
    hook_distance_ = 0;
    hook_target_original_state_ = -1;
}

void GameplaySession::clear_hook_chain() {
    const int dx = action_direction_ == MoveDirection::Right ? 1 : -1;
    for (int distance = 1; distance <= 3; ++distance) {
        const auto x = static_cast<int>(player_x_) + dx * distance;
        if (!in_bounds(x, player_y_)) {
            break;
        }
        const auto tile = index(static_cast<std::uint16_t>(x), player_y_);
        if (level_.base_tiles[tile] != 32) {
            continue;
        }
        level_.base_tiles[tile] = kEmpty;
        level_.state_tiles[tile] = -1;
        object_motions_[tile] = {};
    }
}

bool GameplaySession::is_hook_target(std::size_t tile) const noexcept {
    return action_active_ && action_kind_ == ActionKind::Hook &&
        hook_phase_ == HookPhase::Pulling &&
        tile == index(hook_target_x_, hook_target_y_);
}

bool GameplaySession::strike_tool_target() {
    int dx = 0;
    int dy = 0;
    switch (action_direction_) {
    case MoveDirection::Left: dx = -1; break;
    case MoveDirection::Right: dx = 1; break;
    case MoveDirection::Up: dy = -1; break;
    case MoveDirection::Down: dy = 1; break;
    }
    const auto target_x = static_cast<int>(player_x_) + dx;
    const auto target_y = static_cast<int>(player_y_) + dy;
    const auto target_in_bounds = in_bounds(target_x, target_y);
    const auto tile = target_in_bounds
        ? index(static_cast<std::uint16_t>(target_x), static_cast<std::uint16_t>(target_y))
        : 0;
    if (!target_in_bounds) {
        return false;
    }
    const auto base = level_.base_tiles[tile];
    const bool ice_hammer = tool_state_ >= 8;
    bool changed = false;
    bool consumed = false;
    bool blocked = false;
    if (ice_hammer) {
        spawn_effect(
            GameplayEffectKind::ToolImpact,
            static_cast<std::uint16_t>(target_x),
            static_cast<std::uint16_t>(target_y),
            0,
            kToolImpactEffectSteps);
        changed = true;
    }

    switch (base) {
    case 0:
        blocked = true;
        break;
    case 9:
        consumed = true;
        changed = thaw_frozen_object(tile) || changed;
        break;
    case 10: {
        // DiamondRushSource/i.java:aBoolean() only commits a player-layer 10
        // break when xByte == 3.  The structured water controller represents
        // that idle gate with dispatcher mode 3 and no pending pool/reflow
        // cursor; active water phases must leave the web untouched.
        // Java reads xByte on the impact frame. There is no action-start
        // exception: a flow started after the input must block this hit.
        if (water_action_gate_open() && level_.state_tiles[tile] <= 0) {
            level_.state_tiles[tile] = 1;
            object_activity_ticks_[tile] = kObjectActivityTicks;
            consumed = true;
            changed = true;
        }
        break;
    }
    case 16:
        consumed = true;
        blocked = true;
        break;
    case 18: {
        const auto player_trigger = level_.trigger_tiles[index(player_x_, player_y_)] & 0xff;
        if (color_switch_direction_ == 0 && player_trigger != 15 && player_trigger != 16) {
            color_switch_direction_ = color_switch_progress_ == 0 ? 1 : -1;
            pending_events_.push_back(GameplayEvent::Switch);
        }
        consumed = true;
        changed = true;
        break;
    }
    case 30:
        if (level_.state_tiles[tile] == 0) {
            level_.state_tiles[tile] = 1;
            pending_events_.push_back(GameplayEvent::Break);
        }
        consumed = true;
        changed = true;
        break;
    default:
        if ((base != kEmpty && base >= 80) || is_closed_door(target_x, target_y)) {
            consumed = true;
            blocked = true;
        }
        break;
    }

    if (blocked) {
        pending_events_.push_back(GameplayEvent::HammerBlocked);
        action_animation_ = action_direction_ == MoveDirection::Up ? 41u :
            action_direction_ == MoveDirection::Right ? 42u :
            action_direction_ == MoveDirection::Down ? 43u : 44u;
        action_ticks_ = 0;
        changed = true;
    }
    if (consumed) {
        return changed;
    }

    constexpr std::array<std::pair<int, int>, 5> kHitOffsets{{
        {0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    for (const auto [offset_x, offset_y] : kHitOffsets) {
        const auto candidate_x = target_x + offset_x;
        const auto candidate_y = target_y + offset_y;
        if (!in_bounds(candidate_x, candidate_y)) {
            continue;
        }
        const auto candidate = index(
            static_cast<std::uint16_t>(candidate_x),
            static_cast<std::uint16_t>(candidate_y));
        const auto candidate_base = level_.base_tiles[candidate];
        bool hit = candidate_base == 1 &&
            candidate_x == target_x && candidate_y == target_y;
        const bool enemy = candidate_base == 19 || candidate_base == 43 ||
            candidate_base == 45 || candidate_base == 46 || candidate_base == 49;
        if (enemy) {
            hit = moving_object_overlaps_tile(
                target_x, target_y, candidate_x, candidate_y);
        }
        if (!hit) {
            continue;
        }
        // cGame.method_230 plays the contact sound before checking whether
        // the target can freeze, take damage, or share the hero's tile.
        if (enemy) {
            pending_events_.push_back(GameplayEvent::EnemyHurt);
        }
        if (ice_hammer && (candidate_x != player_x_ || candidate_y != player_y_)) {
            changed = freeze_object(candidate) || changed;
        } else if (enemy && (candidate_base == 46 || candidate_base == 49)) {
            changed = true;
        } else if (enemy) {
            changed = strike_enemy(candidate) || changed;
        }
    }
    return changed;
}

bool GameplaySession::water_action_gate_open() const noexcept {
    if (water_controller_.dispatcher_mode != 3 ||
        water_controller_.reflow_flow != 0 ||
        water_controller_.pool_tick >= 0 ||
        water_controller_.fill_tick >= 0) {
        return false;
    }

    const auto has_active_source = [this](
                                      std::uint16_t x,
                                      std::uint16_t y) noexcept {
        if (x >= level_.width || y >= level_.height) {
            return false;
        }
        const auto state = water_segment_state(
            level_.environment_tiles[index(x, y)], 2);
        return state.flow_id != 0 &&
            state.flow_id < water_flows_.size() &&
            water_flows_[state.flow_id].active;
    };
    const auto queued_reflow_is_actionable = [this, &has_active_source](
                                                const WaterReflowRequest& request) {
        if (request.x == 0 || request.y == 0 ||
            request.x + 1 >= level_.width) {
            return false;
        }
        // Keep this in step with step_water(): a queued touch blocks only when
        // its current neighbor can actually be loaded as the next reflow.
        return (request.x > 0 &&
                has_active_source(
                    static_cast<std::uint16_t>(request.x - 1), request.y)) ||
            has_active_source(
                static_cast<std::uint16_t>(request.x + 1), request.y) ||
            (request.y > 0 &&
             has_active_source(
                 request.x, static_cast<std::uint16_t>(request.y - 1)));
    };
    if (std::any_of(
            water_reflow_queue_.begin(),
            water_reflow_queue_.end(),
            queued_reflow_is_actionable)) {
        return false;
    }
    // A source activation can be pending before its first flow segment is
    // installed. In that same-frame hand-off window the queued touch is still
    // work for step_water(), even though no neighbor carries an active id yet.
    if (!water_reflow_queue_.empty() &&
        water_controller_.activate_sources) {
        return false;
    }

    // The reference xByte gate is idle only after all moving/cleanup slots have
    // settled. The input action captures this result before its animation;
    // these live-slot checks prevent mode 3 from exposing a transient gap.
    return std::none_of(
        water_flows_.begin(),
        water_flows_.end(),
        [](const WaterFlowState& flow) {
            return flow.active &&
                (flow.mode == 1 || flow.mode == 2 || flow.mode == 3 ||
                 flow.mode == 6 || flow.mode == 7);
        });
}

}  // namespace dr
