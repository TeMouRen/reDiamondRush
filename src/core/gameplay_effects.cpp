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

bool GameplaySession::player_vanish_effect_active() const noexcept {
    return std::any_of(effects_.begin(), effects_.end(), [](const GameplayEffectState& effect) {
        return effect.kind == GameplayEffectKind::Common && effect.animation == 5;
    });
}

void GameplaySession::advance_effects() {
    for (auto& effect : effects_) {
        if (effect.age < effect.duration) {
            ++effect.age;
        }
    }
    effects_.erase(
        std::remove_if(
            effects_.begin(),
            effects_.end(),
            [](const GameplayEffectState& effect) {
                return effect.age >= effect.duration;
            }),
        effects_.end());
}

void GameplaySession::spawn_effect(
    GameplayEffectKind kind,
    std::uint16_t x,
    std::uint16_t y,
    std::uint8_t animation,
    std::uint8_t duration) {
    constexpr std::size_t kMaxEffects = 8;
    if (effects_.size() >= kMaxEffects) {
        effects_.erase(effects_.begin());
    }
    effects_.push_back(GameplayEffectState{kind, x, y, animation, 0, duration});
}

}  // namespace dr
