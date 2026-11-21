#include "world/level_session.hpp"

#include <algorithm>
#include <cstdlib>

#include "world/level_detail.hpp"

namespace dr {
using namespace detail;

bool GameplaySession::has_living_boss() const noexcept {
    // Tibet advances the gate as it enters phase 15, before clearing active.
    return (angkor_boss_.active && angkor_boss_.health > 0) ||
        (bavaria_boss_.active && bavaria_boss_.health > 0) ||
        (tibet_boss_.active && tibet_boss_.phase != 15 && tibet_boss_.health > 0);
}

void GameplaySession::finish_boss_death_effect_frame() {
    const auto draw_tick = world_ticks_ + 1;
    const auto sweep = [draw_tick](std::int32_t phase_ticks) {
        const auto positive_ticks = static_cast<std::uint64_t>(
            std::max<std::int32_t>(0, phase_ticks));
        return static_cast<int>((draw_tick % 48) * (positive_ticks % 48) % 48);
    };
    const auto damage_if_near = [this](int explosion_x, int explosion_y) {
        // cGame.method_268() checks the 3x3 tile neighborhood around each
        // explosion and routes contact through the regular player damage path.
        if (std::abs(static_cast<int>(player_x_) - explosion_x / kTileSize) <= 1 &&
            std::abs(static_cast<int>(player_y_) - explosion_y / kTileSize) <= 1) {
            static_cast<void>(apply_damage(1));
        }
    };

    const auto& angkor = angkor_boss_;
    if (angkor.active && angkor.phase == 7) {
        damage_if_near(
            angkor.anchor_x + sweep(angkor.phase_ticks),
            angkor.anchor_y - (angkor.damage_phase == 10 ? 144 : 0));
    }

    const auto& bavaria = bavaria_boss_;
    if (bavaria.active && bavaria.phase == 12 &&
        bavaria.animation < bavaria_animation_y_offsets_.size() &&
        bavaria.animation_frame < bavaria_animation_y_offsets_[bavaria.animation].size()) {
        damage_if_near(
            bavaria.anchor_x + sweep(bavaria.phase_ticks),
            504 + bavaria_animation_y_offsets_[bavaria.animation][bavaria.animation_frame] + 24);
    }

    const auto& tibet = tibet_boss_;
    if (tibet.active && tibet.phase == 12 &&
        tibet.animation < tibet_animation_y_offsets_.size() &&
        tibet.animation_frame < tibet_animation_y_offsets_[tibet.animation].size()) {
        damage_if_near(
            tibet.anchor_x + sweep(tibet.phase_ticks),
            504 + tibet_animation_y_offsets_[tibet.animation][tibet.animation_frame] + 24);
    }
}

}  // namespace dr
