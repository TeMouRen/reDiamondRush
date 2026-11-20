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

MoveResult GameplaySession::move(MoveDirection direction) {
    if (completed_) {
        return MoveResult::Completed;
    }
    if (dead_) {
        return MoveResult::Died;
    }
    if (player_frozen_) {
        consume_freeze_input(direction);
        return MoveResult::Moved;
    }
    if (hurt_ticks_ > 0 || burn_ticks_ > 0 || death_ticks_ > 0 || suicide_ticks_ > 0 ||
        health_ == 0) {
        return MoveResult::Blocked;
    }
    push_attempted_ = false;
    if (entering_ || exiting_ || combat_gate_cutscene_phase_ != 0 ||
        chest_tile_ || treasure_completion_ticks_ || action_active_) {
        return MoveResult::Moved;
    }

    int dx = 0;
    int dy = 0;
    switch (direction) {
    case MoveDirection::Left: dx = -1; break;
    case MoveDirection::Right: dx = 1; break;
    case MoveDirection::Up: dy = -1; break;
    case MoveDirection::Down: dy = 1; break;
    }

    const int target_x = static_cast<int>(player_x_) + dx;
    const int target_y = static_cast<int>(player_y_) + dy;
    if (!in_bounds(target_x, target_y)) {
        return MoveResult::Blocked;
    }
    const auto source_x = player_x_;
    const auto source_y = player_y_;

    bool pushed = false;
    const auto target_index = index(static_cast<std::uint16_t>(target_x),
                                    static_cast<std::uint16_t>(target_y));
    const auto target_base = level_.base_tiles[target_index];
    const auto target_trigger_value = level_.trigger_tiles[target_index];
    const auto target_trigger = static_cast<std::uint8_t>(target_trigger_value & 0xff);
    const bool water_blocks_base_dispatch =
        level_.environment_tiles[target_index] != 0 && !diving_gear_;
    const bool foreground_already_allows_entry =
        (target_trigger == kStateGateTrigger && (target_trigger_value >> 8) < 3) ||
        target_trigger == kExitTrigger;
    if (water_blocks_base_dispatch && !foreground_already_allows_entry) {
        // a_boolean_int_int_boolean()/method_288(): field_330[10] is the
        // persistent diving-equipment flag. Without it a non-zero field_500
        // target skips the base-layer switch. Foreground 3 below state 3 and
        // foreground 5 may already have accepted entry before that skip.
        return MoveResult::Blocked;
    }
    // Java aBoolean() lets foreground-3 states below 3 continue into the
    // player-layer switch, but state 3 and above skip that switch and block.
    if (target_trigger == kStateGateTrigger && (target_trigger_value >> 8) >= 3) {
        return MoveResult::Blocked;
    }
    // Java aBoolean() handles a closed foreground-7 door before dispatching
    // the player layer. Keep that gate ahead of enemy entry and pushing too;
    // otherwise a rock or dynamic enemy can bypass the closed door.
    if (is_closed_door(target_x, target_y)) {
        return MoveResult::Blocked;
    }
    // Java's player-layer case 10 only accepts movement while xByte == 3.
    // Read the dispatcher at the movement decision itself; a web must not be
    // entered while water is flowing or a queued reflow is pending.
    if (target_base == 10) {
        if (!water_action_gate_open()) {
            return MoveResult::Blocked;
        }
        if (level_.state_tiles[target_index] <= 0) {
            level_.state_tiles[target_index] = 1;
            object_activity_ticks_[target_index] = kObjectActivityTicks;
        }
    }
    if (!water_blocks_base_dispatch && (target_base == 46 || target_base == 49)) {
        // Java aBoolean() blocks player-layer 49 explicitly; base 46 reaches
        // the same blocked result through its default branch. Their object
        // dispatch and hazard collision paths remain separate from entry.
        return MoveResult::Blocked;
    }
    if (!water_blocks_base_dispatch &&
        (target_base == 19 || target_base == 43 || target_base == 45)) {
        // cGame.method_288() enters these dynamic enemy tiles. Contact is
        // resolved by the following method_304() object-dispatch frame, not
        // by the input method before the player changes tiles. This is what
        // permits a player to cross an enemy during the hurt invulnerability
        // window and keeps stunned enemies non-solid.
        player_x_ = static_cast<std::uint16_t>(target_x);
        player_y_ = static_cast<std::uint16_t>(target_y);
        player_motion_ticks_ = 18;
        player_motion_started_tick_ = world_ticks_ + 1;
        player_motion_direction_ = direction;
        crush_ticks_ = 0;
        crush_timeout_ticks_ = kCrushTimeoutSteps;
        crush_pressure_active_ = false;
        wake_object_physics_near(source_x, source_y);
        wake_object_physics_near(player_x_, player_y_);
        return MoveResult::Moved;
    }
    if (water_blocks_base_dispatch) {
        // The accepting foreground branch owns var15 in method_288(); the
        // water flag keeps the player-layer switch from overriding it.
    } else if (target_base == 48) {
        pushed = try_push_two_cell_ice_object(target_x, target_y, dx, dy);
        if (!pushed) {
            push_attempted_ = dx != 0;
            return MoveResult::Blocked;
        }
    } else if (is_pushable(target_base)) {
        pushed = try_push(target_x, target_y, dx, dy);
        if (!pushed) {
            push_attempted_ = dx != 0;
            return MoveResult::Blocked;
        }
    } else {
        // In cGame.a(...), an empty target is still blocked for horizontal
        // movement when the cell directly below it contains a vertically
        // falling ordinary rock. The falling rock owns that one-cell landing
        // approach, so the hero cannot stand above it before it settles.
        const auto below_target_is_falling_rock =
            dx != 0 && target_base == kEmpty &&
            in_bounds(target_x, target_y + 1) &&
            level_.base_tiles[index(
                static_cast<std::uint16_t>(target_x),
                static_cast<std::uint16_t>(target_y + 1))] == 0 &&
            (level_.state_tiles[index(
                static_cast<std::uint16_t>(target_x),
                static_cast<std::uint16_t>(target_y + 1))] & 7) == 3;
        // Java's empty-target branch also rejects the cell immediately next
        // to an extended retractable spike before committing the move. The
        // original stores the slow and fast extension as two global timers,
        // so reproduce that predicate instead of using rendered occupancy.
        const auto target_blocked_by_retractable_spike =
            target_base == kEmpty &&
            retractable_spike_blocks_player_entry(target_x, target_y);
        if (!can_enter(target_x, target_y) ||
            below_target_is_falling_rock ||
            target_blocked_by_retractable_spike) {
            // The original method_288 keeps the hero in place but carries the
            // horizontal push bit through to the push animation when a
            // falling rock owns the landing cell below the empty target.
            if (below_target_is_falling_rock) {
                push_attempted_ = true;
            }
            return MoveResult::Blocked;
        }
    }

    player_x_ = static_cast<std::uint16_t>(target_x);
    player_y_ = static_cast<std::uint16_t>(target_y);
    player_turning_ = false;
    player_motion_ticks_ = 18;
    player_motion_started_tick_ = world_ticks_ + 1;
    player_motion_direction_ = direction;
    crush_ticks_ = 0;
    crush_timeout_ticks_ = kCrushTimeoutSteps;
    crush_pressure_active_ = false;
    // Leaving a tile can uncover the support/roll side of a boulder. The
    // handset wakes the old and new player neighborhoods for that transition;
    // waking only the destination leaves an upper rock dormant one tile behind.
    wake_object_physics_near(source_x, source_y);
    wake_object_physics_near(player_x_, player_y_);
    static_cast<void>(dig_at_player());
    bool collected = false;
    const auto player_tile = index(player_x_, player_y_);
    if (!queue_closed_chest_at_player()) {
        collected = collect_at_player();
    }
    if (is_angkor_level5() &&
        (level_.trigger_tiles[player_tile] & 0xff) == 1) {
        trigger_angkor_level5_line(player_tile);
    }
    const auto player_trigger_after_move = level_.trigger_tiles[player_tile];
    if ((player_trigger_after_move & 0xff) == 4) {
        const auto checkpoint_order = static_cast<std::uint16_t>(
            std::max(0, player_trigger_after_move >> 8));
        if (checkpoint_order >= next_checkpoint_order_) {
            next_checkpoint_order_ = static_cast<std::uint16_t>(checkpoint_order + 1u);
            capture_checkpoint();
            constexpr std::uint64_t kCheckpointNoticeTicks = 13;  // 650 ms at 20 Hz.
            checkpoint_notice_until_ = world_ticks_ + kCheckpointNoticeTicks;
        }
    }
    const auto exit_trigger = static_cast<std::uint8_t>(
        level_.trigger_tiles[player_tile] & 0xff);
    if (exit_trigger == kExitTrigger || exit_trigger == kAutoWalkExitTrigger) {
        if (!play_door_transitions_) {
            completed_ = true;
            return MoveResult::Completed;
        }
        // Java case 28 sets xBoolean just like case 5. The update loop then
        // owns the player's direction until the hero leaves the stage; the
        // existing transition state provides the same input lock here.
        begin_exit(player_tile);
        return MoveResult::Moved;
    }
    if (collected) {
        return MoveResult::Collected;
    }
    return pushed ? MoveResult::Pushed : MoveResult::Moved;
}

bool GameplaySession::activate(MoveDirection direction) {
    if (player_frozen_) {
        consume_freeze_input(std::nullopt);
        return true;
    }
    if (completed_ || dead_ || hurt_ticks_ > 0 || burn_ticks_ > 0 || death_ticks_ > 0 ||
        suicide_ticks_ > 0 ||
        health_ == 0 || entering_ || exiting_ || combat_gate_cutscene_phase_ != 0 ||
        chest_tile_ || treasure_completion_ticks_ ||
        player_motion_ticks_ > 0 || action_active_) {
        return false;
    }
    const auto tile = index(player_x_, player_y_);
    if (player_x_ != checkpoint_player_x_ || player_y_ != checkpoint_player_y_ ||
        (level_.trigger_tiles[tile] & 0xff) != 4) {
        // cGame.method_227() refuses to enter the tool-target scan while the
        // player's current segment-0 water visual is the settled head (7/8).
        // This gate is after the checkpoint branch: a checkpoint action still
        // restores even when an old water segment overlaps the checkpoint.
        const auto current_water_visual = level_.environment_tiles.size() ==
                level_.tile_count()
            ? water_segment_state(level_.environment_tiles[tile], 0).visual_state
            : std::uint8_t{0};
        if (current_water_visual == 7 || current_water_visual == 8) {
            return false;
        }
        if (tool_state_ == 0) {
            return false;
        }
        return begin_tool_action(direction);
    }
    restore_checkpoint_with_effect();
    pending_events_.push_back(GameplayEvent::Checkpoint);
    return true;
}

bool GameplaySession::suicide() {
    if (dead_ || completed_ || health_ == 0 || hurt_ticks_ > 0 || burn_ticks_ > 0 ||
        death_ticks_ > 0 || suicide_ticks_ > 0 || crush_ticks_ > 0 ||
        player_frozen_ || entering_ || exiting_ || combat_gate_cutscene_phase_ != 0 ||
        chest_tile_ || treasure_completion_ticks_ ||
        player_motion_ticks_ > 0 || action_active_) {
        return false;
    }
    suicide_ticks_ = kSuicideAnimationSteps;
    pending_events_.push_back(GameplayEvent::HeroDeath);
    return true;
}

void GameplaySession::begin_player_turn(MoveDirection direction) {
    player_motion_direction_ = direction;
    player_motion_ticks_ = 18;
    player_motion_started_tick_ = world_ticks_ + 1;
    player_turning_ = true;
}

void GameplaySession::mark_player_input_committed_after_world_step() noexcept {
    if (player_motion_started_tick_ &&
        *player_motion_started_tick_ == world_ticks_ + 1) {
        *player_motion_started_tick_ = world_ticks_;
    }
}

void GameplaySession::reset_push_hold_counter() noexcept {
    // Source aXInt is reset by UVoid's no-direction branch. A push is
    // accepted only after aBoolean() has decremented 6 through -1.
    push_hold_counter_ = 6;
}

bool GameplaySession::can_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    if (is_closed_door(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto base = level_.base_tiles[tile];

    if (base == kEmpty) {
        return true;
    }
    switch (base) {
    case 1:
    case 2:
    case 4:
    case 5:
    case 6:
    case 7:
    case 10:
    case 11:
    case 14:
    case 19:
    case 24:
    case 26:
    case 27:
    case 33:
    case 40:
    case 41:
    case 42:
    case 43:
    case 45:
    case 50:
    case 51:
    case 52:
    case 53:
        return true;
    default:
        return false;
    }
}

bool GameplaySession::try_push(int x, int y, int dx, int dy) {
    // A handset push is committed only while the hero is standing still.
    // Keeping this guard in the session as well as Runtime prevents direct
    // callers from chaining a second push through the first motion frame.
    if (player_motion_ticks_ > 0) {
        return false;
    }
    // The snake occupies both shaft columns from the current head frame down.
    if (angkor_boss_.active && dx != 0 &&
        (x + dx == angkor_boss_.anchor_x / kTileSize ||
         x + dx == angkor_boss_.anchor_x / kTileSize + 1) &&
        y >= angkor_head_top() / kTileSize) {
        return false;
    }
    // Java aBoolean() decrements aXInt for every contact with player-layer
    // 0/8/9/47. Ordinary play resets it to 6 on an idle no-direction frame,
    // so six attempts only brace against the object and the seventh can push.
    --push_hold_counter_;
    if (push_hold_counter_ >= 0 || dx == 0 || dy != 0) {
        return false;
    }
    const auto source = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto support_y = y + 1;
    if (in_bounds(x, support_y)) {
        const auto support = index(
            static_cast<std::uint16_t>(x),
            static_cast<std::uint16_t>(support_y));
        // cGame.method_288() only rejects the special moving-enemy support
        // case. It does not require a non-empty support tile below the rock;
        // the ordinary falling dispatcher resolves that state on its own.
        const auto support_base = level_.base_tiles[support];
        // DiamondRushSource/i.java:12306 excludes only player-layer
        // 19/45/49/43 here; base 46 is not part of this push-support gate.
        const auto blocked_support_enemy =
            (support_base == 19 || support_base == 43 ||
             support_base == 45 || support_base == 49) &&
            (level_.trigger_tiles[support] & 0xff) != 35;
        if (blocked_support_enemy) {
            return false;
        }
    }
    const int destination_x = x + dx;
    const int destination_y = y + dy;
    if (!in_bounds(destination_x, destination_y)) {
        return false;
    }
    const auto destination = index(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(destination_y));
    const auto destination_trigger_value = level_.trigger_tiles[destination];
    const auto destination_trigger = static_cast<std::uint8_t>(
        destination_trigger_value & 0xff);
    // Java aBoolean() applies this extra foreground-7 check only to the
    // two-cell rock destination. It is separate from eBoolean(), whose
    // trigger exclusion list intentionally does not include code 7.
    const bool destination_foreground_door_closed =
        destination_trigger == kDoorTrigger &&
        ((destination_trigger_value >> 8) & 0xf0) == 0;
    const bool destination_accepts_push =
        level_.base_tiles[destination] == kEmpty &&
        destination_trigger != 14 && destination_trigger != 33 &&
        destination_trigger != 5 && destination_trigger != 28 &&
        !destination_foreground_door_closed;
    if (!destination_accepts_push ||
        (static_cast<std::uint16_t>(destination_x) == player_x_ &&
         static_cast<std::uint16_t>(destination_y) == player_y_)) {
        return false;
    }
    move_object(
        source,
        destination,
        dx < 0 ? ObjectMotionPhase::PushedLeft : ObjectMotionPhase::PushedRight,
        18);
    return true;
}

bool GameplaySession::try_push_two_cell_ice_object(
    int x,
    int y,
    int dx,
    int dy) {
    // Java aBoolean()'s player-layer 48 branch moves the complete vertical
    // pair, rather than treating the adjacent cell as an ordinary wall.
    if (player_motion_ticks_ > 0) {
        return false;
    }
    --push_hold_counter_;
    if (push_hold_counter_ >= 0 || dx == 0 || dy != 0) {
        return false;
    }

    const auto target = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const bool target_is_upper = (level_.state_tiles[target] & 8) != 0;
    const int first_offset = target_is_upper ? 0 : -1;
    const int second_offset = target_is_upper ? 1 : 0;
    // x is already the adjacent object, whereas Java uses heroX + 2*dx.
    const int destination_x = x + dx;
    if (!in_bounds(destination_x, y + first_offset) ||
        !in_bounds(destination_x, y + second_offset) ||
        !in_bounds(x, y + second_offset + 1)) {
        return false;
    }

    const auto source_first = index(
        static_cast<std::uint16_t>(x),
        static_cast<std::uint16_t>(y + first_offset));
    const auto source_second = index(
        static_cast<std::uint16_t>(x),
        static_cast<std::uint16_t>(y + second_offset));
    const auto destination_first = index(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(y + first_offset));
    const auto destination_second = index(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(y + second_offset));
    const auto support = index(
        static_cast<std::uint16_t>(x),
        static_cast<std::uint16_t>(y + second_offset + 1));
    // The source checks both destination player-layer cells and requires a
    // non-empty cell beneath the pair before committing the transfer.
    if (level_.base_tiles[source_first] != 48 ||
        level_.base_tiles[source_second] != 48 ||
        level_.base_tiles[destination_first] != kEmpty ||
        level_.base_tiles[destination_second] != kEmpty ||
        level_.base_tiles[support] == kEmpty) {
        return false;
    }

    const auto first_state = level_.state_tiles[source_first];
    const auto second_state = level_.state_tiles[source_second];
    const auto emitter = static_cast<std::size_t>(
        static_cast<std::uint32_t>(first_state) >> 24u);
    if (emitter < ice_beams_.size()) {
        // The upper half carries the emitter index. Clear the old beam before
        // rebuilding it from the pair's new upper cell below.
        ice_beams_[emitter] = {};
    }

    level_.base_tiles[destination_first] = 48;
    level_.base_tiles[destination_second] = 48;
    level_.state_tiles[destination_first] = first_state;
    level_.state_tiles[destination_second] =
        (second_state & ~0xf) | (dx > 0 ? 2 : 4);
    level_.base_tiles[source_first] = kEmpty;
    level_.base_tiles[source_second] = kEmpty;
    level_.state_tiles[source_first] = -1;
    level_.state_tiles[source_second] = -1;
    object_motions_[source_first] = {};
    object_motions_[source_second] = {};
    object_activity_ticks_[source_first] = 0;
    object_activity_ticks_[source_second] = 0;
    object_motions_[destination_first] = {};
    object_motions_[destination_second] = ObjectMotionState{
        dx > 0 ? ObjectMotionPhase::PushedRight
               : ObjectMotionPhase::PushedLeft,
        kRockFallMotionUnits,
        0,
        0};
    wake_object_physics_near(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(y + second_offset));
    reset_ice_beam_from_emitter(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(y + first_offset));
    return true;
}

bool GameplaySession::apply_damage(
    std::uint8_t amount,
    std::uint8_t knockback_direction) {
    if (amount == 0 || dead_ || death_ticks_ > 0 || health_ == 0 ||
        invulnerability_ticks_ > 0 || burn_ticks_ > 0 ||
        chest_search_started_) {
        return dead_;
    }
    health_ = amount >= health_ ? 0 : static_cast<std::uint8_t>(health_ - amount);
    ++level_hits_;
    // i.method_61() may replace animation 19 with the hurt animation. Once
    // that happens, i.aB() can no longer finish case 19 and call i.aA().
    suicide_ticks_ = 0;
    pending_events_.push_back(GameplayEvent::HeroHurt);
    hurt_ticks_ = GameplaySession::kHurtAnimationSteps;
    invulnerability_ticks_ = kDamageInvulnerabilitySteps;
    if (knockback_direction >= 1 && knockback_direction <= 4) {
        const auto first_direction = knockback_direction;
        auto candidate = first_direction;
        do {
            const auto [dx, dy] = ice_direction_delta(candidate);
            const auto target_x = static_cast<int>(player_x_) + dx;
            const auto target_y = static_cast<int>(player_y_) + dy;
            if (in_bounds(target_x, target_y)) {
                const auto target = index(
                    static_cast<std::uint16_t>(target_x),
                    static_cast<std::uint16_t>(target_y));
                const auto foreground = static_cast<std::int8_t>(
                    level_.trigger_tiles[target] & 0xff);
                if (level_.base_tiles[target] == kEmpty && foreground < 0) {
                    player_x_ = static_cast<std::uint16_t>(target_x);
                    player_y_ = static_cast<std::uint16_t>(target_y);
                    player_motion_ticks_ = 18;
                    player_motion_started_tick_ = world_ticks_ + 1;
                    player_motion_direction_ = move_direction(candidate);
                    break;
                }
            }
            candidate = candidate >= 4
                ? 1
                : static_cast<std::uint8_t>(candidate + 1);
        } while (candidate != first_direction);
    }
    return false;
}

bool GameplaySession::apply_burn_damage(std::uint8_t amount) {
    // The selected JAR's method_61 case 64 calls method_211(1000) and
    // returns before the generic directional knockback branch. The direction
    // argument present at several call sites is therefore not applied here.
    if (amount == 0 || dead_ || death_ticks_ > 0 || health_ == 0 ||
        invulnerability_ticks_ > 0 || burn_ticks_ > 0 ||
        chest_search_started_) {
        return dead_;
    }
    health_ = amount >= health_ ? 0 : static_cast<std::uint8_t>(health_ - amount);
    suicide_ticks_ = 0;
    hurt_ticks_ = 0;
    burn_ticks_ = kBurnAnimationSteps;
    ++level_hits_;
    pending_events_.push_back(GameplayEvent::HeroHurt);
    return false;
}

MoveResult GameplaySession::finish_player_death() {
    ++level_retries_;
    if (lives_ > 0) {
        --lives_;
        restore_checkpoint_with_effect();
        // i.aA() refills health after i.bm(); a manual i.bm() does not.
        health_ = max_health_;
        return MoveResult::Restored;
    }
    dead_ = true;
    return MoveResult::Died;
}

bool GameplaySession::apply_flame_damage() {
    const auto flame = angkor_flame_state(world_ticks_);
    // Frame zero is the emitter's idle pose. It must not leave an invisible hitbox.
    if (flame.animation_frame == 0 || flame.reach == 0) {
        return false;
    }
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto base = level_.base_tiles[index(x, y)];
            if (base != 22 && base != 23) {
                continue;
            }
            const auto direction = base == 22 ? 1 : -1;
            // The original loop checks the emitter tile first, then each active jet tile.
            for (int distance = 0; distance <= flame.reach; ++distance) {
                const auto flame_x = static_cast<int>(x) + direction * distance;
                if (!in_bounds(flame_x, y)) {
                    break;
                }
                if (static_cast<std::uint16_t>(flame_x) == player_x_ && y == player_y_) {
                    static_cast<void>(apply_burn_damage(1));
                    return true;
                }
            }
        }
    }
    return false;
}

void GameplaySession::reduce_diamond_gate(std::size_t amount) {
    if (!diamond_gate_tile_ || diamond_gate_remaining_ == 0) {
        return;
    }
    diamond_gate_remaining_ = amount >= diamond_gate_remaining_
        ? 0
        : diamond_gate_remaining_ - amount;
    if (diamond_gate_remaining_ == 0) {
        level_.base_tiles[*diamond_gate_tile_] = kEmpty;
        level_.state_tiles[*diamond_gate_tile_] = -1;
    }
}

bool GameplaySession::dig_at_player() {
    const auto tile = index(player_x_, player_y_);
    if (level_.base_tiles[tile] != 10) {
        return false;
    }
    if (!water_action_gate_open() || level_.state_tiles[tile] > 0) {
        return false;
    }
    level_.state_tiles[tile] = 1;
    object_activity_ticks_[tile] = kObjectActivityTicks;
    return true;
}

void GameplaySession::begin_entrance(std::uint16_t target_x, std::uint16_t target_y) {
    entering_ = true;
    transition_direction_ = MoveDirection::Right;
    entrance_steps_remaining_ = target_x;
    player_x_ = 0;
    transition_ticks_ = 0;

    if (target_y < level_.height && target_x >= 2) {
        const auto door_x = static_cast<std::uint16_t>(target_x - 2);
        auto& door = level_.trigger_tiles[index(door_x, target_y)];
        door = (-193 << 8) | kDoorTrigger;
    }
    if (target_y < level_.height) {
        for (std::uint16_t x = player_x_; x <= target_x; ++x) {
            if (is_closed_door(x, target_y)) {
                auto& trigger = level_.trigger_tiles[index(x, target_y)];
                trigger = (trigger & 0xff) | 0x3000;
            }
        }
    }
}

void GameplaySession::begin_exit(std::size_t tile) {
    exiting_ = true;
    transition_ticks_ = player_motion_ticks_;
    const auto encoded_direction = static_cast<std::uint8_t>(
        level_.state_tiles[tile] & 0xff);
    switch (encoded_direction) {
    case 1: transition_direction_ = MoveDirection::Up; break;
    case 2: transition_direction_ = MoveDirection::Right; break;
    case 3: transition_direction_ = MoveDirection::Down; break;
    case 4: transition_direction_ = MoveDirection::Left; break;
    default: transition_direction_ = MoveDirection::Right; break;
    }
}

MoveResult GameplaySession::step_transition() {
    if (entering_) {
        if (transition_ticks_ > 0) {
            transition_ticks_ = static_cast<std::uint8_t>(
                transition_ticks_ > kObjectStep ? transition_ticks_ - kObjectStep : 0);
            player_motion_ticks_ = transition_ticks_;
            return MoveResult::Moved;
        }
        if (entrance_steps_remaining_ > 0 && player_x_ + 1 < level_.width) {
            ++player_x_;
            --entrance_steps_remaining_;
            player_motion_direction_ = MoveDirection::Right;
            player_motion_ticks_ = 18;
            transition_ticks_ = 18;
            if (entrance_steps_remaining_ > 0) {
                return MoveResult::Moved;
            }
        }
        entering_ = false;
        // The final entrance step already placed the hero on the spawn tile.
        // Do not leave a one-tile interpolation counter behind; that counter
        // is only for an in-flight step and otherwise renders a backward hop.
        player_motion_ticks_ = 0;
        player_motion_started_tick_.reset();
        transition_ticks_ = 0;
        if (player_x_ >= 2) {
            close_door(static_cast<std::uint16_t>(player_x_ - 2), player_y_);
        }
        const auto trigger = level_.trigger_tiles[index(player_x_, player_y_)];
        if ((trigger & 0xff) == 4) {
            const auto checkpoint_order = static_cast<std::uint16_t>(
                std::max(0, trigger >> 8));
            next_checkpoint_order_ = std::max<std::uint16_t>(
                next_checkpoint_order_,
                static_cast<std::uint16_t>(checkpoint_order + 1u));
        }
        capture_checkpoint();
        return MoveResult::Moved;
    }

    if (transition_ticks_ > 0) {
        transition_ticks_ = static_cast<std::uint8_t>(
            transition_ticks_ > kObjectStep ? transition_ticks_ - kObjectStep : 0);
        player_motion_ticks_ = transition_ticks_;
        return MoveResult::Moved;
    }

    int dx = 0;
    int dy = 0;
    switch (transition_direction_) {
    case MoveDirection::Left: dx = -1; break;
    case MoveDirection::Right: dx = 1; break;
    case MoveDirection::Up: dy = -1; break;
    case MoveDirection::Down: dy = 1; break;
    }
    const auto next_x = static_cast<int>(player_x_) + dx;
    const auto next_y = static_cast<int>(player_y_) + dy;
    if (next_x >= 0 && next_y >= 0 &&
        next_x < static_cast<int>(level_.width) &&
        next_y < static_cast<int>(level_.height)) {
        player_x_ = static_cast<std::uint16_t>(next_x);
        player_y_ = static_cast<std::uint16_t>(next_y);
        player_motion_direction_ = transition_direction_;
        player_motion_ticks_ = 18;
        transition_ticks_ = 18;
        return MoveResult::Moved;
    }
    exiting_ = false;
    completed_ = true;
    return MoveResult::Completed;
}

}  // namespace dr
