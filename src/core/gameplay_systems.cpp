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

bool GameplayObjectSystem::step_actor_phase(
    GameplaySession& session,
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = session.move_patrolling_objects(min_x, max_x, min_y, max_y);
    if (session.dead_) {
        return true;
    }
    changed = session.step_breakable_objects(min_x, max_x, min_y, max_y) || changed;
    changed = session.step_tibet_ice_traps() || changed;
    changed = session.step_falling_icicles() || changed;
    changed = session.step_mines() || changed;
    changed = session.step_sword_knights() || changed;
    changed = session.step_retractable_spikes() || changed;
    changed = session.step_pressure_switches() || changed;
    changed = session.step_color_switch() || changed;
    changed = session.step_ice_lasers() || changed;
    changed = session.step_ice_combat_objects(min_x, max_x, min_y, max_y) || changed;
    return changed;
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
