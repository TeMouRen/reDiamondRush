#include "core/gameplay_session.hpp"

namespace dr {

bool GameplaySession::step_actor_phase(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = move_patrolling_objects(min_x, max_x, min_y, max_y);
    if (dead_) {
        return true;
    }
    changed = step_breakable_objects(min_x, max_x, min_y, max_y) || changed;
    changed = step_tibet_ice_traps() || changed;
    changed = step_falling_icicles() || changed;
    changed = step_mines() || changed;
    changed = step_sword_knights() || changed;
    changed = step_retractable_spikes() || changed;
    changed = step_pressure_switches() || changed;
    changed = step_color_switch() || changed;
    changed = step_ice_lasers() || changed;
    changed = step_ice_combat_objects(min_x, max_x, min_y, max_y) || changed;
    return changed;
}

}  // namespace dr
