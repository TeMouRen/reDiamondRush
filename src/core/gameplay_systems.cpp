#include "core/gameplay_systems.hpp"

#include "core/gameplay_session.hpp"

namespace dr {

std::optional<MoveResult> GameplayPlayerSystem::step_status(
    GameplaySession& session) {
    return session.step_status_phase();
}

void GameplayPlayerSystem::advance_motion(GameplaySession& session) noexcept {
    session.advance_player_motion_after_world_step();
}

bool GameplayInteractionSystem::step_action(GameplaySession& session) {
    return session.step_action();
}

bool GameplayInteractionSystem::collect_at_player(GameplaySession& session) {
    return session.collect_at_player();
}

bool GameplayInteractionSystem::step_chest(GameplaySession& session) {
    return session.step_chest();
}

MoveResult GameplayInteractionSystem::step_combat_gate_cutscene(
    GameplaySession& session) {
    return session.step_combat_gate_cutscene();
}

void GameplaySaveSystem::capture_checkpoint(
    GameplaySession& session,
    bool emit_event) {
    session.capture_checkpoint(emit_event);
}

void GameplaySaveSystem::restore_checkpoint_with_effect(
    GameplaySession& session) {
    session.restore_checkpoint_with_effect();
}

}  // namespace dr
