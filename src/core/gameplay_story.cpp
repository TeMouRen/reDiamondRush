#include "core/gameplay_session.hpp"

namespace dr {

void GameplaySession::set_story_active(bool active) noexcept {
    story_active_ = active;
}

bool GameplaySession::story_active() const noexcept {
    return story_active_;
}

bool GameplaySession::has_story_request() const noexcept {
    return pending_story_request_.has_value();
}

bool GameplaySession::prologue_crossing_active() const noexcept {
    return prologue_crossing_active_;
}

bool GameplaySession::prologue_player_hidden() const noexcept {
    return prologue_player_hidden_;
}

bool GameplaySession::queue_story_request(int script_id) noexcept {
    if (script_id < 0 || story_active_ || pending_story_request_) {
        return false;
    }
    pending_story_request_ = script_id;
    return true;
}

std::optional<int> GameplaySession::take_story_request() noexcept {
    auto request = pending_story_request_;
    pending_story_request_.reset();
    return request;
}

bool GameplaySession::queue_story_trigger_at_player() {
    if (dead_ || !in_bounds(player_x_, player_y_)) {
        return false;
    }
    const bool prologue = level_.world_index == 0 &&
        level_.archive_level_index == 13;
    if (prologue && !prologue_crossing_seen_ && player_x_ == 46 &&
        player_y_ == 7 && player_motion_ticks_ == 0) {
        prologue_crossing_seen_ = true;
        prologue_crossing_active_ = true;
    }
    const auto tile = index(player_x_, player_y_);
    const auto trigger = level_.trigger_tiles[tile];
    if (trigger < 0) {
        return false;
    }
    const auto code = trigger & 0xff;
    if (prologue && code == 0) {
        if ((trigger >> 8) == 13) {
            prologue_first_death_story_ = true;
        } else if ((trigger >> 8) == 16) {
            prologue_second_death_story_ = true;
        }
    }
    if (story_active_ || pending_story_request_) {
        return false;
    }
    if ((code != 0 || player_motion_ticks_ > 6) &&
        (code != 30 || player_motion_ticks_ > 0)) {
        return false;
    }
    if (!queue_story_request(trigger >> 8)) {
        return false;
    }
    level_.trigger_tiles[tile] = -1;
    return true;
}

bool GameplaySession::scripted_set_base(int x, int y, int base) {
    if (!in_bounds(x, y) || base < -1 || base > 255) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x),
                            static_cast<std::uint16_t>(y));
    level_.base_tiles[tile] = static_cast<std::uint8_t>(base);
    object_motions_[tile] = {};
    object_activity_ticks_[tile] = 0;
    wake_object_physics_near(static_cast<std::uint16_t>(x),
                             static_cast<std::uint16_t>(y));
    return true;
}

bool GameplaySession::scripted_set_state(int x, int y, std::int32_t state) {
    if (!in_bounds(x, y)) {
        return false;
    }
    level_.state_tiles[index(static_cast<std::uint16_t>(x),
                             static_cast<std::uint16_t>(y))] = state;
    return true;
}

bool GameplaySession::scripted_set_trigger(int x, int y,
                                            std::int32_t trigger) {
    if (!in_bounds(x, y)) {
        return false;
    }
    level_.trigger_tiles[index(static_cast<std::uint16_t>(x),
                               static_cast<std::uint16_t>(y))] = trigger;
    return true;
}

MoveResult GameplaySession::scripted_move(MoveDirection direction) {
    push_attempted_ = false;
    if (player_motion_ticks_ != 0 || entering_ || exiting_) {
        return MoveResult::Blocked;
    }
    // Java UVoid resets aXInt to zero during a demo. Each scripted direction
    // can push immediately while still using the normal collision checks.
    const auto manual_push_hold = push_hold_counter_;
    push_hold_counter_ = 0;
    const auto result = move(direction);
    push_hold_counter_ = manual_push_hold;
    if (result != MoveResult::Blocked) {
        mark_player_input_committed_after_world_step();
    }
    return result;
}

}  // namespace dr
