#include "core/gameplay_objects.hpp"

#include "core/gameplay_session.hpp"

namespace dr {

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

bool GameplaySession::step_tibet_ice_traps() {
    bool changed = false;
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 36) {
                continue;
            }
            const auto above = index(x, static_cast<std::uint16_t>(y - 1));
            auto& state = level_.state_tiles[tile];
            if (state == 0) {
                if (level_.base_tiles[above] == 11) {
                    state = 1;
                    advance_combat_gate();
                    changed = true;
                }
                continue;
            }
            if (player_x_ == x && player_y_ == y - 1) {
                // cGame.method_318() uses the state64 damage path.
                static_cast<void>(apply_burn_damage(1));
                if (dead_) {
                    return true;
                }
            }
            changed = true;
        }
    }
    return changed;
}

}  // namespace dr
