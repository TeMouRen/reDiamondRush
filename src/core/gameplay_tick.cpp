#include "core/gameplay_session.hpp"
#include "core/gameplay_session_detail.hpp"
#include "core/player_animation_rules.hpp"

namespace dr {

void GameplaySession::begin_tick(std::uint64_t now_ms) {
    current_time_ms_ = now_ms;
    ++world_ticks_;
    crush_timeout_returned_this_step_ = false;
    player_animation_gated_this_step_ =
        hurt_ticks_ > 0 || burn_ticks_ > 0 || death_ticks_ > 0 ||
        suicide_ticks_ > 0 || entering_ || exiting_ || player_frozen_ ||
        combat_gate_cutscene_phase_ != 0 || chest_tile_.has_value() ||
        action_active_;
    enemy_attack_locked_this_step_ = action_active_ &&
        player_hammer_animation_is_active(player_animation_for_enemy_logic());
    if (crush_pressure_active_ && crush_timeout_ticks_ > 0) {
        --crush_timeout_ticks_;
    }
    if (combat_gate_message_ticks_ > 0) {
        --combat_gate_message_ticks_;
    }
    advance_effects();
    static_cast<void>(step_linked_doors());
}

std::optional<MoveResult> GameplaySession::step_status_phase() {
    if (treasure_completion_ticks_) {
        ++*treasure_completion_ticks_;
        if (*treasure_completion_ticks_ > 140) {
            completed_ = true;
            return MoveResult::Completed;
        }
    }

    const bool burn_was_active = burn_ticks_ > 0;
    const bool hurt_was_active = hurt_ticks_ > 0;
    bool death_started_this_step = false;
    if (burn_was_active) {
        --burn_ticks_;
        if (burn_ticks_ == 0) {
            if (health_ == 0) {
                death_ticks_ = kDeathTransitionSteps;
                death_started_this_step = true;
                pending_events_.push_back(GameplayEvent::HeroDeath);
            } else {
                invulnerability_ticks_ = kDamageInvulnerabilitySteps;
            }
        }
    } else if (hurt_was_active) {
        --hurt_ticks_;
        invulnerability_ticks_ = kDamageInvulnerabilitySteps;
        if (hurt_ticks_ == 0 && health_ == 0) {
            death_ticks_ = kDeathTransitionSteps;
            death_started_this_step = true;
            pending_events_.push_back(GameplayEvent::HeroDeath);
        }
    } else if (invulnerability_ticks_ > 0) {
        --invulnerability_ticks_;
    }
    if (death_ticks_ > 0 && !death_started_this_step) {
        --death_ticks_;
        if (death_ticks_ == 0) {
            return finish_player_death();
        }
    }
    if (suicide_ticks_ > 0) {
        --suicide_ticks_;
        if (suicide_ticks_ == 0) {
            return finish_player_death();
        }
    }
    if (entering_ || exiting_) {
        return step_transition();
    }
    return std::nullopt;
}

void GameplaySession::advance_player_motion_after_world_step() {
    if (player_frozen_) {
        // method_304() moves the shell first; UVoid() follows it only after
        // the world scan, then copies its interpolation without a second step.
        auto tile = index(player_x_, player_y_);
        if (level_.base_tiles[tile] == detail::kEmpty) {
            for (const int dx : {0, -1, 1}) {
                const auto x = static_cast<int>(player_x_) + dx;
                const auto y = static_cast<int>(player_y_) + 1;
                if (!in_bounds(x, y)) {
                    continue;
                }
                const auto candidate = index(
                    static_cast<std::uint16_t>(x),
                    static_cast<std::uint16_t>(y));
                const auto state = static_cast<std::uint32_t>(
                    level_.state_tiles[candidate]);
                if (level_.base_tiles[candidate] == 9 && (state & 7u) == 3u &&
                    (state & detail::kFrozenAppearanceMask) ==
                        (static_cast<std::uint32_t>(
                             detail::kFrozenPlayerAppearance) << 22u)) {
                    player_x_ = static_cast<std::uint16_t>(x);
                    player_y_ = static_cast<std::uint16_t>(y);
                    player_motion_direction_ = MoveDirection::Down;
                    tile = candidate;
                    break;
                }
            }
        }
        player_motion_ticks_ = object_motions_[tile].progress;
        player_motion_started_tick_.reset();
        player_turning_ = false;
        return;
    }
    if (player_motion_ticks_ == 0) {
        player_motion_started_tick_.reset();
        player_turning_ = false;
        return;
    }
    // A hit can start knockback from inside the same world scan. In that
    // case the scheduled start is one tick ahead and must not be consumed by
    // the tail of the current frame. Input-driven movement schedules the same
    // boundary at the beginning of the next frame.
    if (player_motion_started_tick_ &&
        *player_motion_started_tick_ >= world_ticks_) {
        player_motion_started_tick_.reset();
        return;
    }
    // cGame.method_267 hides the player as the last 6 pixels of the
    // seal step are consumed. The particle stays anchored to the destination.
    if (!prologue_player_hidden_ && !player_turning_ && player_motion_ticks_ == 6 &&
        level_.world_index == 0 && level_.archive_level_index == 13 &&
        player_x_ == 61 && player_y_ == 3) {
        prologue_player_hidden_ = true;
        spawn_effect(GameplayEffectKind::Common, player_x_, player_y_, 5,
                     detail::kPlayerVanishEffectSteps);
    }
    player_motion_ticks_ = static_cast<std::uint8_t>(
        player_motion_ticks_ > 6 ? player_motion_ticks_ - 6 : 0);
    if (player_motion_ticks_ == 0) {
        player_motion_started_tick_.reset();
        player_turning_ = false;
    }
}

MoveResult GameplaySession::step_player_phase() {
    if (combat_gate_cutscene_phase_ != 0) {
        // Target i.aO() keeps scanning nearby map objects while i.aN()
        // advances the combat-gate camera later in the same frame.
        static_cast<void>(settle_world());
        static_cast<void>(queue_story_trigger_at_player());
        if (crush_timeout_returned_this_step_) {
            return dead_ ? MoveResult::Died : MoveResult::Moved;
        }
        advance_player_motion_after_world_step();
        const auto result =
            step_combat_gate_cutscene();
        return dead_ ? MoveResult::Died : result;
    }
    if (!story_active_ && player_motion_ticks_ <= 6) {
        static_cast<void>(try_unlock_adjacent_lock());
    }
    if (action_active_) {
        static_cast<void>(step_action());
        // cGame.method_263() is followed by method_304() in the same update,
        // including the frame that finishes the hook pull. Do not defer the
        // freshly transferred boulder's falling scan to the next tick.
        static_cast<void>(settle_world());
        static_cast<void>(queue_story_trigger_at_player());
        if (crush_timeout_returned_this_step_) {
            return dead_ ? MoveResult::Died : MoveResult::Moved;
        }
        advance_player_motion_after_world_step();
        if (combat_gate_cutscene_phase_ != 0) {
            const auto result =
                step_combat_gate_cutscene();
            return dead_ ? MoveResult::Died : result;
        }
        return dead_ ? MoveResult::Died : MoveResult::Moved;
    }
    // method_342 checks the occupied chest every frame, including a combat
    // chest unlocked while the player is already standing on it.
    if (!story_active_ && !chest_tile_ && !player_animation_gated_this_step_ &&
        !treasure_completion_ticks_ && health_ > 0 && player_motion_ticks_ == 0) {
        static_cast<void>(queue_closed_chest_at_player());
    }
    if (chest_tile_) {
        const auto collected = step_chest();
        static_cast<void>(settle_world());
        static_cast<void>(queue_story_trigger_at_player());
        if (crush_timeout_returned_this_step_) {
            return dead_ ? MoveResult::Died : MoveResult::Moved;
        }
        advance_player_motion_after_world_step();
        if (combat_gate_cutscene_phase_ != 0) {
            const auto result =
                step_combat_gate_cutscene();
            return dead_ ? MoveResult::Died : result;
        }
        if (dead_) {
            return MoveResult::Died;
        }
        return collected ? MoveResult::Collected : MoveResult::Moved;
    }
    static_cast<void>(settle_world());
    static_cast<void>(queue_story_trigger_at_player());
    if (crush_timeout_returned_this_step_) {
        return dead_ ? MoveResult::Died : MoveResult::Moved;
    }
    advance_player_motion_after_world_step();
    if (combat_gate_cutscene_phase_ != 0) {
        const auto result =
            step_combat_gate_cutscene();
        return dead_ ? MoveResult::Died : result;
    }
    return dead_ ? MoveResult::Died : MoveResult::Moved;
}

}  // namespace dr
