#pragma once

#include <cstdint>

namespace dr {

// Fully open blue chest frame; the renderer clamps shorter red animations.
inline constexpr std::uint8_t kChestOpenFrame = 3;

// The original level setup assigns the red marker to these rewards.
[[nodiscard]] constexpr std::int32_t chest_marker_for_reward(
    std::uint8_t base,
    std::int32_t default_marker) noexcept {
    switch (base) {
    case 4:  // Gold key
    case 6:  // Extra life
    case 24: // Hammer
    case 26:
    case 27:
    case 40:
    case 42:
        return 14;
    default:
        return default_marker;
    }
}

enum class ChestRewardPersistence : std::uint8_t {
    ReopensOnLevelEntry,
    RemovedOnLevelComplete,
    RemovedImmediately,
    SavedImmediately,
};

enum class TreasureCompletionKind : std::uint8_t {
    None,
    WorldTreasure,
    BossChestReplay,
};

// The original game persists chest coordinates according to the reward object,
// not the chest's foreground code (14/33) or its visual style.
[[nodiscard]] constexpr ChestRewardPersistence chest_reward_persistence(
    std::uint8_t base) noexcept {
    switch (base) {
    case 4:  // Gold key
    case 5:  // Silver key
    case 7:  // Full health
    case 41: // Ordinary diamonds
        return ChestRewardPersistence::ReopensOnLevelEntry;
    case 2:  // Special collectible
    case 40:
    case 42:
        return ChestRewardPersistence::RemovedOnLevelComplete;
    case 6:  // Extra life
    case 24:
    case 26:
    case 27:
        return ChestRewardPersistence::RemovedImmediately;
    case 51:
    case 52:
    case 53:
        return ChestRewardPersistence::SavedImmediately;
    default:
        return ChestRewardPersistence::RemovedOnLevelComplete;
    }
}

[[nodiscard]] constexpr bool chest_reward_reopens_on_level_entry(
    std::uint8_t base) noexcept {
    return chest_reward_persistence(base) ==
        ChestRewardPersistence::ReopensOnLevelEntry;
}

[[nodiscard]] constexpr bool chest_reward_removes_marker_immediately(
    std::uint8_t base) noexcept {
    const auto persistence = chest_reward_persistence(base);
    return persistence == ChestRewardPersistence::RemovedImmediately ||
        persistence == ChestRewardPersistence::SavedImmediately;
}

[[nodiscard]] constexpr bool chest_reward_saves_immediately(
    std::uint8_t base) noexcept {
    return chest_reward_persistence(base) ==
        ChestRewardPersistence::SavedImmediately;
}

// Replayed boss-world treasure chests return to the seal after a delay, but do
// not award a second world treasure or start its gem animation.
[[nodiscard]] constexpr TreasureCompletionKind treasure_completion_kind(
    std::uint8_t reward_base,
    bool from_chest,
    bool boss_treasure_level) noexcept {
    if (reward_base >= 51 && reward_base <= 53) {
        return TreasureCompletionKind::WorldTreasure;
    }
    if (from_chest && boss_treasure_level && reward_base == 41) {
        return TreasureCompletionKind::BossChestReplay;
    }
    return TreasureCompletionKind::None;
}

static_assert(treasure_completion_kind(53, true, true) == TreasureCompletionKind::WorldTreasure);
static_assert(treasure_completion_kind(41, true, true) == TreasureCompletionKind::BossChestReplay);
static_assert(treasure_completion_kind(41, true, false) == TreasureCompletionKind::None);
static_assert(treasure_completion_kind(41, false, true) == TreasureCompletionKind::None);

[[nodiscard]] constexpr bool chest_is_locked(std::int32_t trigger) noexcept {
    const auto trigger_code = static_cast<std::uint8_t>(trigger & 0xff);
    return (trigger_code == 14 || trigger_code == 33) &&
        (trigger >> 8) == 255;
}

// cGame.method_196() suppresses the base-2 special collectible while a chest
// with trigger 14/33 is locked or still in its closed/opening state.
// This is deliberately narrower than hiding every object under a chest.
[[nodiscard]] constexpr bool chest_hides_special_reward(
    std::uint8_t base,
    std::int32_t trigger) noexcept {
    const auto trigger_code = static_cast<std::uint8_t>(trigger & 0xff);
    const auto chest_state = trigger >> 8;
    return base == 2 &&
        (trigger_code == 14 || trigger_code == 33) &&
        (chest_state <= 11 || chest_is_locked(trigger));
}

} // namespace dr
