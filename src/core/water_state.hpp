#pragma once

#include <array>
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

// i.a(BIIBBBZ)B returns the caller's signed-byte lateral delta when the
// target player-layer cell is open, and -2 before it writes any flow/cell
// state when the target is blocked. Keep that sentinel separate from the
// structured C++ bool used by the still-unmapped bq() support branch.
[[nodiscard]] constexpr std::int8_t water_lateral_result(
    std::uint8_t base,
    std::int8_t delta) noexcept {
    return water_base_is_flowable(base) ? delta : std::int8_t{-2};
}

// The direction-nonzero branch of i.a(III)Z evaluates one scan cell at a
// time: an open cell below stops the basin scan as open, a blocked current
// cell seals it, and an open current cell keeps the x -= direction loop alive.
// Keep this tri-state separate from the caller's bounds adaptation and from
// the unresolved direction-zero bytecode back-edge.
enum class WaterBasinScanResult : std::uint8_t {
    Continue,
    Open,
    Sealed,
};

[[nodiscard]] constexpr WaterBasinScanResult water_basin_scan_step(
    bool below_open,
    bool current_open) noexcept {
    if (below_open) {
        return WaterBasinScanResult::Open;
    }
    if (!current_open) {
        return WaterBasinScanResult::Sealed;
    }
    return WaterBasinScanResult::Continue;
}

[[nodiscard]] constexpr bool water_state_supports_pool(
    std::int32_t state) noexcept {
    return state != -1 && (state & 0x40) != 0;
}

[[nodiscard]] constexpr std::uint8_t water_pool_capacity(
    std::int32_t state) noexcept {
    return water_state_supports_pool(state)
        ? static_cast<std::uint8_t>(state & 0x3f)
        : std::uint8_t{0};
}

// method_389()/a_boolean_int_int_int() keeps its initial true result for the
// direction-zero branch even when the OR-heavy tile condition is false. The
// branch is only reached after lateral movement failed, but preserving this
// result is still important for the reference's basin predicate.
[[nodiscard]] constexpr bool water_direction_zero_basin_sealed_reference(
    bool left_blocked,
    bool right_blocked) noexcept {
    static_cast<void>(left_blocked);
    static_cast<void>(right_blocked);
    return true;
}

// cGame.field_500 stores three independent 9-bit water segments per tile:
// flow id (0..7), visual state (3..6), and horizontal phase (7..8).
struct WaterSegmentState final {
    std::uint8_t flow_id = 0;
    std::uint8_t visual_state = 0;
    std::uint8_t phase = 0;

    constexpr bool operator==(const WaterSegmentState&) const = default;
};

struct WaterSegmentDrawPlan final {
    int composition = -1;
    int x_offset = 0;
    int y_offset = 0;
    bool clip_to_segment = false;
    bool skip_remaining_segments = false;
    bool advance_splash_phase = false;

    constexpr bool operator==(const WaterSegmentDrawPlan&) const = default;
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

// Target i.a(int,byte,byte)I reads one field from a 1-based packed a:[J]
// flow record. Java long shifts use only the low six bits of the distance;
// keep that behavior explicit while leaving the packed record unconnected to
// the structured WaterFlowState lifecycle.
[[nodiscard]] constexpr std::int32_t water_flow_record_field(
    std::uint64_t packed,
    std::uint8_t offset,
    std::uint8_t width) noexcept {
    const auto shift = static_cast<unsigned>(offset) & 63u;
    const auto width_shift = static_cast<unsigned>(width) & 63u;
    const auto mask = width_shift == 0u
        ? std::uint64_t{0}
        : (std::uint64_t{1} << width_shift) - 1u;
    return static_cast<std::int32_t>((packed >> shift) & mask);
}

// Target i.b(int,int) scans the independent b:[J] source table in slot order
// and returns the first record whose packed x/y fields match. Keep the fixed
// 15-slot table explicit while leaving source-record ownership unmapped.
[[nodiscard]] constexpr std::int8_t water_find_source_record(
    const std::array<std::uint64_t, 15>& records,
    std::int32_t x,
    std::int32_t y) noexcept {
    for (std::size_t index = 0; index < records.size(); ++index) {
        if (water_flow_record_field(records[index], 13, 7) == x &&
            water_flow_record_field(records[index], 20, 7) == y) {
            return static_cast<std::int8_t>(index);
        }
    }
    return static_cast<std::int8_t>(-1);
}

// Target i.f(byte) clears exactly one 1-based a:[J] flow slot. Returning the
// updated fixed table keeps the mutation pure and makes neighboring slots
// observable in tests; valid Java callers provide slot values 1..15.
[[nodiscard]] constexpr std::array<std::uint64_t, 15>
water_clear_flow_record_slot(
    std::array<std::uint64_t, 15> records,
    std::uint8_t slot) noexcept {
    records[static_cast<std::size_t>(slot) - 1u] = 0;
    return records;
}

// Target i.a(int,byte,byte,byte)V clears one packed a:[J] field with the
// value returned by the reader, then ORs the sign-extended Java byte into the
// same shift. Keep this helper pure: the target's 1-based slot lookup and
// flow lifecycle are still separate from WaterFlowState.
[[nodiscard]] constexpr std::uint64_t water_write_flow_record_field(
    std::uint64_t packed,
    std::int8_t value,
    std::int8_t offset,
    std::int8_t width) noexcept {
    const auto shift = static_cast<unsigned>(
        static_cast<std::uint8_t>(offset)) & 63u;
    const auto previous_field = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(water_flow_record_field(
            packed,
            static_cast<std::uint8_t>(offset),
            static_cast<std::uint8_t>(width))));
    const auto previous_shifted = previous_field << shift;
    const auto value_shifted = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(value)) << shift;
    return (packed ^ previous_shifted) | value_shifted;
}

// Target i.a(byte,byte,byte,byte)V writes a b:[J] source record. Unlike the
// a:[J] writer above, the target shifts the byte value as an int first and
// widens that shifted int to long; retain the low-five-bit int shift and its
// sign extension explicitly.
[[nodiscard]] constexpr std::uint64_t water_write_source_record_field(
    std::uint64_t packed,
    std::int8_t value,
    std::int8_t offset,
    std::int8_t width) noexcept {
    const auto long_shift = static_cast<unsigned>(
        static_cast<std::uint8_t>(offset)) & 63u;
    const auto previous_field = static_cast<std::uint64_t>(
        static_cast<std::int64_t>(water_flow_record_field(
            packed,
            static_cast<std::uint8_t>(offset),
            static_cast<std::uint8_t>(width))));
    const auto previous_shifted = previous_field << long_shift;
    const auto int_shift = static_cast<unsigned>(
        static_cast<std::uint8_t>(offset)) & 31u;
    const auto shifted_value_bits = static_cast<std::uint32_t>(
        static_cast<std::int32_t>(value)) << int_shift;
    const auto shifted_value = static_cast<std::uint64_t>(shifted_value_bits) |
        ((shifted_value_bits & UINT32_C(0x80000000)) != 0
            ? UINT64_C(0xffffffff00000000)
            : UINT64_C(0));
    return (packed ^ previous_shifted) | shifted_value;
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

// cGame.method_163() has several placement rules that cannot be represented
// by a composition index alone. direction uses the C++ runtime encoding
// (-1 left, 0 down, 1 right), rather than Java field_501 bits 45..46.
[[nodiscard]] constexpr WaterSegmentDrawPlan water_segment_draw_plan(
    std::int32_t cell,
    std::uint8_t segment,
    std::int8_t direction,
    bool current_flow_segment,
    bool current_mode7_cleanup_segment,
    std::uint64_t visual_tick,
    bool water_above,
    std::uint8_t splash_phase) noexcept {
    const auto state = water_segment_state(cell, segment);
    if (state.flow_id == 0) {
        return {};
    }
    // method_396() only draws visual-6 at the active mode-7 head. Cleanup
    // advances retain the old packed flow id while moving the transient head;
    // an id/coordinate mismatch is renderer-side residue, not a water trail.
    if (state.visual_state == 6 && !current_mode7_cleanup_segment) {
        return {};
    }

    WaterSegmentDrawPlan plan;
    const auto phase_pixels = static_cast<int>(state.phase) * 8;
    if (phase_pixels > 0) {
        plan.clip_to_segment = true;
        plan.x_offset = direction < 0
            ? 24 - phase_pixels
            : phase_pixels - 24;
    }

    // method_396() remaps 4/5 only at the flow slot's current x/y/segment.
    // Once the head advances, the same packed states are trail frames 8/9
    // and 10/11 rather than the short head frames 2/3 and 4/5.
    const auto visual_state = current_flow_segment && state.visual_state == 4
        ? std::uint8_t{1}
        : current_flow_segment && state.visual_state == 5
            ? std::uint8_t{2}
            : state.visual_state;
    const auto base_composition = static_cast<int>(visual_state) * 2;
    if (visual_state == 15) {
        plan.composition = base_composition + splash_phase % 3u;
        plan.x_offset -= 8;
        plan.y_offset = static_cast<int>(segment) * 8 + 8;
        plan.advance_splash_phase = true;
        return plan;
    }
    if (visual_state == 8 && segment == 0 && water_above) {
        plan.composition = 33;
        plan.skip_remaining_segments = true;
        return plan;
    }

    const auto parity = visual_state == 7
        ? static_cast<int>((visual_tick >> 3u) & 1u)
        : static_cast<int>(visual_tick & 1u);
    plan.composition = base_composition + parity;
    plan.y_offset = visual_state == 11 || visual_state == 14
        ? 0
        : static_cast<int>(segment) * 8;
    return plan;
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
