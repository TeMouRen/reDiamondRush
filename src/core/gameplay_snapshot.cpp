#include "core/gameplay_session.hpp"

namespace dr {

GameplayFrameSnapshot GameplaySession::snapshot() const noexcept {
    return GameplayFrameSnapshot{
        world_ticks_,
        state_fingerprint(),
        player_x_,
        player_y_,
        diamonds_collected_,
        special_collectibles_collected_,
        pending_events_.size(),
        health_,
        max_health_,
        lives_,
        gold_keys_,
        silver_keys_,
        player_motion_ticks_,
        action_ticks_,
        action_animation_,
        completed_,
        dead_,
        entering_,
        exiting_,
        player_frozen_,
        action_active_,
        action_active_ && action_kind_ == ActionKind::Hook};
}

}  // namespace dr
