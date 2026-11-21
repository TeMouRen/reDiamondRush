#pragma once

#include <cstdint>

#include "world/water_state.hpp"

namespace dr {

inline constexpr std::uint8_t kBasePlayerMaxHealth = 4;
inline constexpr std::uint8_t kMaxPlayerMaxHealth = 8;

[[nodiscard]] constexpr std::uint8_t player_palette_for_max_health(
    std::uint8_t max_health) noexcept {
    // i.loadHeroSprite() uses iByteArr[8] - 4. Clamp malformed saves to the
    // five palettes present in o.f while preserving the valid 4..8 mapping.
    if (max_health <= kBasePlayerMaxHealth) {
        return 0;
    }
    const auto palette = static_cast<std::uint8_t>(
        max_health - kBasePlayerMaxHealth);
    return palette > kMaxPlayerMaxHealth - kBasePlayerMaxHealth
        ? static_cast<std::uint8_t>(kMaxPlayerMaxHealth - kBasePlayerMaxHealth)
        : palette;
}

[[nodiscard]] constexpr bool player_uses_environment_animation(
    std::uint8_t animation) noexcept {
    return animation <= 9 || animation == 11 ||
        (animation >= 24 && animation <= 27);
}

[[nodiscard]] constexpr bool player_cell_has_swimmable_water_segment(
    std::int32_t environment_cell) noexcept {
    for (std::uint8_t segment = 0; segment < 3; ++segment) {
        const auto state = water_segment_state(environment_cell, segment);
        if (state.flow_id != 0 &&
            (state.visual_state == 7 || state.visual_state == 8)) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] constexpr bool player_action_animation_is_finite(
    std::uint8_t animation) noexcept {
    return (animation >= 13 && animation <= 18) ||
        (animation >= 20 && animation <= 23) ||
        (animation >= 28 && animation <= 33) ||
        (animation >= 41 && animation <= 46);
}

[[nodiscard]] constexpr bool player_hammer_animation_is_active(
    std::uint8_t animation) noexcept {
    return animation >= 13 && animation <= 16;
}

[[nodiscard]] constexpr std::uint8_t map_player_animation_request(
    std::uint8_t requested,
    std::uint8_t facing,
    bool interior_tile,
    std::int32_t environment_cell,
    std::uint8_t base_below) noexcept {
    if (!interior_tile || facing < 1 || facing > 4) {
        return requested;
    }

    if (player_cell_has_swimmable_water_segment(environment_cell) &&
        player_uses_environment_animation(requested)) {
        return static_cast<std::uint8_t>(35u + facing);
    }

    const bool unsupported =
        static_cast<std::int8_t>(base_below) < 0 || base_below == 14;
    if (!unsupported) {
        return requested;
    }

    switch (requested) {
    case 0: return 0;
    case 1: return 35;
    case 2: return 2;
    case 3: return 34;
    case 14: return 28;
    case 16: return 29;
    case 20: return 30;
    case 21: return 32;
    case 22: return 31;
    case 23: return 33;
    case 42: return 46;
    case 44: return 45;
    default: return requested;
    }
}

[[nodiscard]] constexpr std::uint8_t post_update_player_animation_request(
    std::uint8_t current,
    std::uint8_t facing,
    bool has_support) noexcept {
    switch (current) {
    case 5: return has_support ? current : 24;
    case 7: return has_support ? current : 25;
    case 8: return has_support ? current : 26;
    case 9: return has_support ? current : 27;
    case 24: return has_support ? 5 : current;
    case 25: return has_support ? 7 : current;
    case 26: return has_support ? current : 8;
    case 27: return has_support ? current : 9;
    case 36:
    case 37:
    case 38:
    case 39:
        return facing >= 1 && facing <= 4
            ? static_cast<std::uint8_t>(3u + facing)
            : current;
    default:
        return current;
    }
}

} // namespace dr
