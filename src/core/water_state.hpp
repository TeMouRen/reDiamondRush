#pragma once

#include <cstdint>

namespace dr {

// Java evaluates this as `(byte)(base - 80) < 0`. Narrowing after the
// subtraction matters for archive values 128..207; casting base itself to a
// signed byte is not equivalent.
[[nodiscard]] constexpr bool water_base_precedes_barrier(
    std::uint8_t base) noexcept {
    return static_cast<std::int8_t>(
               static_cast<std::uint8_t>(base - std::uint8_t{80})) < 0;
}

[[nodiscard]] constexpr bool water_base_is_flowable(
    std::uint8_t base) noexcept {
    return water_base_precedes_barrier(base) &&
        base != 10 && base != 37 && base != 34 && base != 35;
}

// cGame.field_500 stores three independent 9-bit water segments per tile:
// flow id (0..7), visual state (3..6), and horizontal phase (7..8).
struct WaterSegmentState final {
    std::uint8_t flow_id = 0;
    std::uint8_t visual_state = 0;
    std::uint8_t phase = 0;

    constexpr bool operator==(const WaterSegmentState&) const = default;
};

[[nodiscard]] constexpr WaterSegmentState water_segment_state(
    std::int32_t cell,
    std::uint8_t segment) noexcept {
    const auto shift = static_cast<unsigned>(segment % 3u) * 9u;
    const auto bits = static_cast<std::uint32_t>(cell) >> shift;
    return WaterSegmentState{
        static_cast<std::uint8_t>(bits & 7u),
        static_cast<std::uint8_t>((bits >> 3u) & 0x0fu),
        static_cast<std::uint8_t>((bits >> 7u) & 3u)};
}

[[nodiscard]] constexpr std::int32_t water_pack_segment(
    std::int32_t cell,
    std::uint8_t segment,
    WaterSegmentState state) noexcept {
    const auto shift = static_cast<unsigned>(segment % 3u) * 9u;
    const auto mask = static_cast<std::uint32_t>(0x1ffu) << shift;
    auto bits = static_cast<std::uint32_t>(cell);
    bits = (bits & ~mask) |
        ((static_cast<std::uint32_t>(state.flow_id & 7u)) << shift) |
        ((static_cast<std::uint32_t>(state.visual_state & 0x0fu)) << (shift + 3u)) |
        ((static_cast<std::uint32_t>(state.phase & 3u)) << (shift + 7u));
    return static_cast<std::int32_t>(bits);
}

[[nodiscard]] constexpr std::uint8_t water_segment_field(
    std::int32_t cell,
    std::uint8_t segment,
    std::uint8_t offset,
    std::uint8_t width) noexcept {
    const auto shift = static_cast<unsigned>(segment % 3u) * 9u + offset;
    const auto mask = (std::uint32_t{1} << width) - 1u;
    return static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(cell) >> shift) & mask);
}

[[nodiscard]] constexpr std::int32_t water_write_segment_field(
    std::int32_t cell,
    std::uint8_t segment,
    std::uint8_t offset,
    std::uint8_t width,
    std::uint8_t value) noexcept {
    const auto shift = static_cast<unsigned>(segment % 3u) * 9u + offset;
    const auto field_mask = ((std::uint32_t{1} << width) - 1u) << shift;
    auto bits = static_cast<std::uint32_t>(cell);
    bits &= ~field_mask;
    // method_374() does not mask the incoming byte before ORing it. All
    // ordinary values fit their fields; retaining that detail keeps the slot
    // layout faithful if a high flow id is ever allocated.
    bits |= static_cast<std::uint32_t>(value) << shift;
    return static_cast<std::int32_t>(bits);
}

[[nodiscard]] constexpr std::int32_t water_clear_segment(
    std::int32_t cell,
    std::uint8_t segment) noexcept {
    const auto shift = static_cast<unsigned>(segment % 3u) * 9u;
    const auto mask = std::uint32_t{0x1ffu} << shift;
    return static_cast<std::int32_t>(
        static_cast<std::uint32_t>(cell) & ~mask);
}

[[nodiscard]] constexpr int water_segment_composition(
    std::int32_t cell,
    std::uint8_t segment,
    std::uint64_t visual_tick) noexcept {
    const auto state = water_segment_state(cell, segment);
    if (state.flow_id == 0) {
        return -1;
    }
    // method_396() remaps visual states 4/5 to the short lateral frames.
    const auto base_state = state.visual_state == 4 ? 1u :
        state.visual_state == 5 ? 2u : state.visual_state;
    const auto parity = state.visual_state == 7
        ? static_cast<unsigned>((visual_tick >> 3u) & 1u)
        : static_cast<unsigned>(visual_tick & 1u);
    return static_cast<int>(base_state * 2u + parity);
}

// Compatibility helper for callers that still pass the old one-state probe
// cell. New rendering and gameplay code must use the segment overload above.
[[nodiscard]] constexpr int water_segment_composition(
    std::int32_t legacy_cell,
    std::uint64_t visual_tick) noexcept {
    const auto state = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(legacy_cell) >> 3u) & 0x0fu);
    if (state != 7 && state != 8) {
        return -1;
    }
    const auto parity = state == 7
        ? static_cast<unsigned>((visual_tick >> 3u) & 1u)
        : static_cast<unsigned>(visual_tick & 1u);
    return static_cast<int>(state * 2u + parity);
}

}  // namespace dr
