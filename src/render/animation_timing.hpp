#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "core/sprite_decoder.hpp"

namespace dr {

[[nodiscard]] inline std::size_t timed_animation_frame(
    const SpriteAnimation& animation,
    std::uint64_t tick) noexcept {
    std::uint64_t total_duration = 0;
    for (const auto& frame : animation.frames) {
        total_duration += std::max<std::uint8_t>(1, frame.duration);
    }
    if (total_duration == 0) {
        return 0;
    }

    auto remaining = tick % total_duration;
    for (std::size_t index = 0; index < animation.frames.size(); ++index) {
        const auto duration = std::max<std::uint8_t>(
            1,
            animation.frames[index].duration);
        if (remaining < duration) {
            return index;
        }
        remaining -= duration;
    }
    return 0;
}

[[nodiscard]] inline std::size_t source_timed_animation_frame(
    const SpriteAnimation& animation,
    std::uint64_t tick) noexcept {
    std::uint64_t total_duration = 0;
    for (const auto& frame : animation.frames) {
        total_duration += std::max<std::uint8_t>(1, frame.duration);
    }
    if (total_duration == 0 || tick == 0) {
        return 0;
    }

    auto remaining = (tick - 1u) % total_duration + 1u;
    for (std::size_t index = 0; index < animation.frames.size(); ++index) {
        const auto duration = std::max<std::uint8_t>(
            1,
            animation.frames[index].duration);
        if (remaining <= duration) {
            return index;
        }
        remaining -= duration;
    }
    return animation.frames.size() - 1u;
}

[[nodiscard]] inline std::size_t post_update_animation_frame(
    const SpriteAnimation& animation,
    std::uint64_t elapsed_ticks) noexcept {
    return timed_animation_frame(animation, elapsed_ticks + 1u);
}

[[nodiscard]] inline std::size_t non_looping_animation_frame(
    const SpriteAnimation& animation,
    std::uint64_t tick) noexcept {
    std::uint64_t total_duration = 0;
    for (const auto& frame : animation.frames) {
        total_duration += std::max<std::uint8_t>(1, frame.duration);
    }
    if (total_duration == 0) {
        return 0;
    }
    return timed_animation_frame(animation, std::min(tick, total_duration - 1u));
}

[[nodiscard]] inline std::size_t player_animation_frame(
    const SpriteAnimation& animation,
    std::uint8_t animation_index,
    std::uint64_t elapsed_animation_ticks,
    std::uint8_t action_ticks,
    std::uint8_t chest_ticks,
    bool burning) noexcept {
    if (burning) {
        return post_update_animation_frame(animation, elapsed_animation_ticks);
    }
    if (animation_index == 40 || animation_index == 47 || animation_index == 48) {
        return timed_animation_frame(animation, chest_ticks);
    }
    if (animation_index == 19) {
        return post_update_animation_frame(animation, elapsed_animation_ticks);
    }
    if (animation_index >= 13 && animation_index <= 23) {
        if (animation_index >= 20) {
            return non_looping_animation_frame(animation, action_ticks);
        }
        return timed_animation_frame(animation, action_ticks);
    }
    return post_update_animation_frame(animation, elapsed_animation_ticks);
}

}  // namespace dr
