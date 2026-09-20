#pragma once

#include <algorithm>
#include <cstdint>

#include "core/gameplay_session.hpp"
#include "core/water_state.hpp"

namespace dr {

struct ObjectMotionOffset final {
    int x = 0;
    int y = 0;

    constexpr bool operator==(const ObjectMotionOffset&) const = default;
};

// cGame.method_156(): a creature carried by trigger 35 does not add its
// AFrame anchor to the wind displacement. field_335 replaces both offsets.
[[nodiscard]] constexpr ObjectMotionOffset monkey_sprite_offset(
    std::int32_t state,
    std::int32_t trigger,
    std::uint8_t motion_progress,
    int frame_x,
    int frame_y) noexcept {
    if ((state & 7) == 1 && (trigger & 0xff) == 35) {
        return {0, static_cast<int>(motion_progress)};
    }
    return {frame_x, frame_y};
}

// cGame.method_192(): field_335 is a remaining pixel offset. Side-roll
// preparation is drawn as a shallow parabola in the source tile; after the
// diagonal transfer, the destination tile contributes only the remaining
// vertical offset.
[[nodiscard]] constexpr ObjectMotionOffset falling_object_motion_offset(
    std::uint8_t base,
    std::int32_t state,
    ObjectMotionPhase phase,
    std::uint8_t progress,
    std::uint64_t visual_tick) noexcept {
    const auto pixels = static_cast<int>(progress);
    const auto direction = static_cast<std::uint8_t>(state & 7);
    constexpr int direction_x[5]{0, 0, -1, 0, 1};
    constexpr int direction_y[5]{0, 1, 0, -1, 0};
    switch (phase) {
    case ObjectMotionPhase::FallDown:
    case ObjectMotionPhase::RollPrepLeft:
    case ObjectMotionPhase::RollPrepRight:
    case ObjectMotionPhase::RollDownLeft:
    case ObjectMotionPhase::RollDownRight:
    case ObjectMotionPhase::PushedLeft:
    case ObjectMotionPhase::PushedRight: {
        auto x = direction <= 4 ? direction_x[direction] * pixels : 0;
        auto y = direction <= 4 ? direction_y[direction] * pixels : 0;
        if ((state & 0x200) != 0) {
            y += pixels * pixels / 24;
            if (base != 9) {
                x += static_cast<int>(visual_tick % 3u) - 1;
            }
            x = -x;
        }
        return {x, y};
    }
    case ObjectMotionPhase::PulledLeft:
        return {pixels, 0};
    case ObjectMotionPhase::PulledRight:
        return {-pixels, 0};
    case ObjectMotionPhase::IceFall:
        return {0, -pixels};
    case ObjectMotionPhase::WindUp:
        // method_307() moves the object into the cell above and records
        // direction 1. field_335 is therefore a positive offset back toward
        // the source cell until the upward transfer reaches zero.
        return {0, pixels};
    case ObjectMotionPhase::Idle:
    case ObjectMotionPhase::HookExtendLeft:
    case ObjectMotionPhase::HookExtendRight:
        return {};
    }
    return {};
}

[[nodiscard]] constexpr bool water_bob_support_base(
    std::uint8_t base) noexcept {
    // cGame.method_344(): these are the only falling-object bases treated as
    // support below a water surface.
    return base == 0 || base == 1 || base == 8 || base == 9;
}

// cGame.method_191()/method_192(): the water-surface displacement advances
// every two visual ticks and is phase-shifted by the map X coordinate.
[[nodiscard]] constexpr int water_bob_offset(
    std::uint16_t tile_x,
    std::uint64_t visual_tick) noexcept {
    const auto phase = (visual_tick >> 1u) + tile_x;
    auto offset = static_cast<int>(phase % 4u);
    if (((phase / 4u) & 1u) != 0u) {
        offset = 4 - offset;
    }
    return offset;
}

[[nodiscard]] constexpr int player_water_bob_offset(
    std::uint16_t tile_x,
    std::uint64_t visual_tick,
    bool moving_vertically,
    bool below_has_water,
    std::uint8_t below_base) noexcept {
    if (moving_vertically || !below_has_water ||
        !water_bob_support_base(below_base)) {
        return 0;
    }
    return water_bob_offset(tile_x, visual_tick);
}

[[nodiscard]] constexpr int object_water_bob_offset(
    std::uint8_t object_base,
    std::uint16_t tile_x,
    std::uint64_t visual_tick,
    bool current_has_water,
    bool below_has_water,
    std::uint8_t below_base) noexcept {
    const bool uses_method_192 = object_base == 0 || object_base == 1 ||
        object_base == 8 || object_base == 9 || object_base == 47;
    if (!uses_method_192 ||
        (!current_has_water &&
         !(below_has_water && water_bob_support_base(below_base)))) {
        return 0;
    }
    return water_bob_offset(tile_x, visual_tick);
}

enum class GameplayTriggerLayer : std::uint8_t {
    Hidden,
    BeforeObjects,
    AbovePlayer,
};

enum class GameplayObjectLayer : std::uint8_t {
    BelowPlayer,
    AbovePlayer,
};

// cGame.method_153() paints base-54 mine explosions in the second object
// pass, after method_191() has painted the player. All other ordinary object
// sprites belong to the first pass.
[[nodiscard]] constexpr GameplayObjectLayer gameplay_object_layer(
    std::uint8_t base) noexcept {
    return base == 54
        ? GameplayObjectLayer::AbovePlayer
        : GameplayObjectLayer::BelowPlayer;
}

// cGame's cached background pass draws f120a values 80..254 through
// f104a[42]. Values below 80 use the floor/object passes; 255 is empty.
[[nodiscard]] constexpr int background_static_terrain_composition(
    std::uint8_t base) noexcept {
    return base >= 80 && base != 0xffu
        ? static_cast<int>(base) - 80
        : -1;
}

[[nodiscard]] constexpr GameplayTriggerLayer gameplay_trigger_layer(
    std::int32_t trigger) noexcept {
    if (trigger == -1) {
        return GameplayTriggerLayer::Hidden;
    }

    const auto code = static_cast<std::uint8_t>(trigger & 0xff);
    switch (code) {
    case 3:
    case 4:
    case 5:
    case 6:
    case 7:
    case 8:
    case 9:
    case 14:
    case 15:
    case 16:
    case 28:
    case 33:
    case 34:
    case 35:
    case 37:
        return GameplayTriggerLayer::BeforeObjects;
    case 20:
    case 21:
    case 22:
    case 23:
    case 24:
    case 25:
    case 31:
    case 32:
    case 36:
        return GameplayTriggerLayer::AbovePlayer;
    default:
        return code >= 80
            ? GameplayTriggerLayer::AbovePlayer
            : GameplayTriggerLayer::Hidden;
    }
}

// i.a_void_int_int_int_int_boolean()/cGame.method_150() cache the checkpoint
// base (composition 7) before ordinary map objects are painted. The animated
// 0..6 overlay remains in the later trigger pass.
[[nodiscard]] constexpr bool checkpoint_base_drawn_before_objects(
    std::int32_t trigger) noexcept {
    return trigger != -1 && (trigger & 0xff) == 4;
}

struct ColorBarrierFrame final {
    int composition = -1;
    std::uint8_t palette = 0;

    constexpr bool operator==(const ColorBarrierFrame&) const = default;
};

// i.a_void_int_int_int_int_boolean()/cGame.method_150() cache the stable
// red/blue barrier composition before method_151() visits dynamic objects.
[[nodiscard]] constexpr ColorBarrierFrame color_barrier_cached_frame(
    std::uint8_t base,
    std::int32_t trigger,
    std::uint8_t progress) noexcept {
    const auto trigger_code = static_cast<std::uint8_t>(trigger & 0xff);
    if (trigger_code == 15 && progress == 0) {
        return {0, 1};
    }
    if (trigger_code == 16 && progress == 9) {
        return {0, 0};
    }
    if (base == 34 && progress == 9) {
        return {4, 1};
    }
    if (base == 35 && progress == 0) {
        return {4, 0};
    }
    return {};
}

// method_150() leaves the transition frames to method_151(). The strict
// inequalities below prevent a stable frame from being painted twice.
[[nodiscard]] constexpr ColorBarrierFrame color_barrier_dynamic_frame(
    std::uint8_t base,
    std::int32_t trigger,
    std::uint8_t progress) noexcept {
    const auto trigger_code = static_cast<std::uint8_t>(trigger & 0xff);
    if (trigger_code == 15 && progress >= 1 && progress <= 5) {
        return {static_cast<int>(progress * 5u / 10u), 1};
    }
    if (trigger_code == 16 && progress >= 5 && progress <= 8) {
        return {std::max(0, 4 - static_cast<int>(progress * 5u / 10u)), 0};
    }
    if (base == 34 && progress >= 5 && progress <= 8) {
        return {static_cast<int>(progress * 5u / 10u), 1};
    }
    if (base == 35 && progress >= 1 && progress <= 5) {
        return {std::max(0, 4 - static_cast<int>(progress * 5u / 10u)), 0};
    }
    return {};
}

[[nodiscard]] constexpr bool chest_reward_visible(
    bool player_searching_chest,
    bool player_displaying_chest_reward,
    bool has_reward) noexcept {
    return has_reward &&
        (player_searching_chest || player_displaying_chest_reward);
}

// cGame.method_195() maps the remaining 18-pixel movement counter onto the
// pressure plate's 12-pixel travel at the original six-pixel fixed step.
[[nodiscard]] inline int pressure_switch_press_offset(
    std::uint8_t motion_ticks) noexcept {
    return motion_ticks <= 12
        ? 12 - static_cast<int>(motion_ticks)
        : 0;
}

[[nodiscard]] inline int pressure_switch_release_offset(
    std::uint8_t motion_ticks) noexcept {
    return motion_ticks > 12
        ? static_cast<int>(motion_ticks) - 12
        : 0;
}

}  // namespace dr
