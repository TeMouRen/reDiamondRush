#include <algorithm>
#include <array>
#include <limits>
#include <utility>
#include <vector>

#include "core/gameplay_session.hpp"
#include "core/gameplay_systems.hpp"
#include "core/water_state.hpp"

namespace dr {
namespace {

constexpr std::uint8_t kEmpty = 0xff;
constexpr std::uint8_t kObjectActivityTicks = 24;

}  // namespace

void GameplaySession::begin_water_reflow_at(
    std::uint16_t x,
    std::uint16_t y) {
    if (level_.environment_tiles.size() != level_.tile_count() ||
        x == 0 || y == 0 || x + 1 >= level_.width) {
        return;
    }

    // i.t_void_int_int()/cGame.method_397() has a strict priority: water on
    // the left, then the right, then directly above the newly emptied cell.
    std::int8_t direction = 0;
    if (level_.environment_tiles[index(
            static_cast<std::uint16_t>(x - 1), y)] != 0) {
        direction = -1;
    } else if (level_.environment_tiles[index(
                   static_cast<std::uint16_t>(x + 1), y)] != 0) {
        direction = 1;
    } else if (level_.environment_tiles[index(
                   x, static_cast<std::uint16_t>(y - 1))] != 0) {
        direction = 2;
    }
    if (direction == 0) {
        return;
    }

    // i.lVoid()/cGame.method_433(SOUND_SFX_WATER) emits the water SFX at the
    // moment a settled pool is reflowed into the newly opened cell.
    pending_events_.push_back(GameplayEvent::Water);
    const auto opening_tile = index(x, y);
    const auto current_touch_matches =
        water_controller_.touch_x == static_cast<std::int16_t>(x) &&
        water_controller_.touch_y == static_cast<std::int16_t>(y) &&
        level_.base_tiles[opening_tile] == kEmpty &&
        level_.state_tiles[opening_tile] <= 0;
    const auto active_reflow_head_matches = std::any_of(
        water_flows_.begin(),
        water_flows_.end(),
        [x, y](const WaterFlowState& flow) {
            return flow.active && flow.mode == 6 && flow.x == x && flow.y == y;
        });
    if (current_touch_matches || active_reflow_head_matches) {
        return;
    }
    const auto reflow_busy = water_controller_.dispatcher_mode == 5 ||
        water_controller_.dispatcher_mode == 4 ||
        water_controller_.dispatcher_mode == 1 ||
        water_controller_.reflow_flow != 0 ||
        water_controller_.pool_tick >= 0 ||
        water_controller_.activate_sources ||
        std::any_of(
            water_flows_.begin(),
            water_flows_.end(),
            [](const WaterFlowState& flow) {
                return flow.active &&
                    (flow.mode == 1 || flow.mode == 2 || flow.mode == 3 ||
                     flow.mode == 6 || flow.mode == 7);
            });
    if (reflow_busy || !water_reflow_queue_.empty()) {
        const auto duplicate = std::find_if(
            water_reflow_queue_.begin(),
            water_reflow_queue_.end(),
            [x, y](const WaterReflowRequest& request) {
                return request.x == x && request.y == y;
            });
        if (duplicate == water_reflow_queue_.end()) {
            water_reflow_queue_.push_back(
                WaterReflowRequest{x, y, direction});
        }
        return;
    }
    water_controller_.touch_x = static_cast<std::int16_t>(x);
    water_controller_.touch_y = static_cast<std::int16_t>(y);
    water_controller_.touch_direction = direction;
    water_controller_.dispatcher_mode = 5;
}

bool GameplaySession::step_water() {
    if (level_.environment_tiles.size() != level_.tile_count()) {
        return false;
    }

    const auto can_flow_into = [this](std::size_t tile) noexcept {
        // method_390()/h_void_byte() use (byte)(base - 80), not a signed cast
        // of base itself. This preserves the Java wraparound at 128..207.
        return water_base_is_flowable(level_.base_tiles[tile]);
    };
    const auto set_segment = [&](std::size_t tile,
                                 std::uint8_t segment,
                                 WaterSegmentState state) {
        level_.environment_tiles[tile] = water_pack_segment(
            level_.environment_tiles[tile], segment, state);
        // method_374() marks both the written cell and the cell below active.
        // Objects are dispatched before water, so they observe this wake on
        // the following gameplay tick just as in the Java main loop.
        object_activity_ticks_[tile] = kObjectActivityTicks;
        if (tile / level_.width + 1u < level_.height) {
            object_activity_ticks_[tile + level_.width] = kObjectActivityTicks;
        }
    };
    const auto clear_segment = [&](std::size_t tile,
                                   std::uint8_t segment) {
        level_.environment_tiles[tile] = water_clear_segment(
            level_.environment_tiles[tile], segment);
        // method_394() only wakes the cell whose complete 9-bit segment was
        // cleared; unlike method_374(), it does not wake the row below.
        object_activity_ticks_[tile] = kObjectActivityTicks;
    };
    const auto clear_visual6_for_flow = [&](std::uint8_t id) {
        // cGame.method_396() clears every visual-6 segment whose flow slot is
        // no longer the current mode-7 head. A slot that method_382() releases
        // has no drawable coordinates, so perform that renderer-side cleanup
        // while the packed segment still carries the old flow id.
        for (std::uint16_t y = 0; y < level_.height; ++y) {
            for (std::uint16_t x = 0; x < level_.width; ++x) {
                const auto tile = index(x, y);
                for (std::uint8_t segment = 0; segment < 3; ++segment) {
                    const auto state = water_segment_state(
                        level_.environment_tiles[tile], segment);
                    if (state.flow_id == id && state.visual_state == 6) {
                        clear_segment(tile, segment);
                    }
                }
            }
        }
    };
    const auto clear_segments_for_flow = [&](std::uint8_t id) {
        // This C++ cleanup removes outgoing ownership before its slot can be
        // reused. Retained lower water must first acquire a separate pool
        // owner, including its upper segments.
        bool cleared = false;
        for (std::uint16_t y = 0; y < level_.height; ++y) {
            for (std::uint16_t x = 0; x < level_.width; ++x) {
                const auto tile = index(x, y);
                for (std::uint8_t segment = 0; segment < 3; ++segment) {
                    const auto state = water_segment_state(
                        level_.environment_tiles[tile], segment);
                    if (state.flow_id != id) {
                        continue;
                    }
                    clear_segment(tile, segment);
                    cleared = true;
                }
            }
        }
        return cleared;
    };
    const auto clear_stale_visual6 = [&]() {
        bool cleared = false;
        for (std::uint16_t y = 0; y < level_.height; ++y) {
            for (std::uint16_t x = 0; x < level_.width; ++x) {
                const auto tile = index(x, y);
                for (std::uint8_t segment = 0; segment < 3; ++segment) {
                    const auto state = water_segment_state(
                        level_.environment_tiles[tile], segment);
                    if (state.visual_state != 6) {
                        continue;
                    }
                    if (state.flow_id == 0 ||
                        state.flow_id >= water_flows_.size() ||
                        !water_flows_[state.flow_id].active) {
                        continue;
                    }
                    const auto& flow = water_flows_[state.flow_id];
                    const auto current = flow.mode == 7 &&
                        flow.x == x && flow.y == y && flow.segment == segment;
                    if (!current) {
                        clear_segment(tile, segment);
                        cleared = true;
                    }
                }
            }
        }
        return cleared;
    };
    const auto finish_step = [&](bool changed) {
        return clear_stale_visual6() || changed;
    };
    const auto allocate_flow = [&]() -> std::uint8_t {
        for (std::uint8_t id = 1; id < water_flows_.size() && id < 8; ++id) {
            if (!water_flows_[id].active) {
                water_flows_[id] = WaterFlowState{};
                water_flows_[id].active = true;
                water_flows_[id].mode = 1;
                water_flow_directions_[id] = 0;
                return id;
            }
        }
        return 0;
    };
    const auto allocate_source = [&]() -> std::uint8_t {
        for (std::uint8_t slot = 0; slot < water_sources_.size(); ++slot) {
            if (water_sources_[slot].mode == 0) {
                return slot;
            }
        }
        return static_cast<std::uint8_t>(water_sources_.size());
    };

    const auto flow_source = [this](const WaterFlowState& flow) -> WaterSourceState* {
        if (flow.source_slot >= water_sources_.size()) {
            return nullptr;
        }
        return &water_sources_[flow.source_slot];
    };

    const auto settle_retained_pool = [&]() {
        const auto id = water_controller_.retained_pool_flow;
        if (id == 0 || id >= water_flows_.size() ||
            !water_flows_[id].active || water_flows_[id].mode != 5) {
            return;
        }
        // Ownership changes when the opening is made; appearance changes
        // only once the descending surface reaches this retained water.
        for (std::uint16_t y = 0; y < level_.height; ++y) {
            for (std::uint16_t x = 0; x < level_.width; ++x) {
                const auto tile = index(x, y);
                for (std::uint8_t segment = 0; segment < 3; ++segment) {
                    auto state = water_segment_state(
                        level_.environment_tiles[tile], segment);
                    if (state.flow_id != id ||
                        (state.visual_state != 7 && state.visual_state != 8)) {
                        continue;
                    }
                    const auto above = segment > 0
                        ? water_segment_state(level_.environment_tiles[tile],
                              static_cast<std::uint8_t>(segment - 1))
                        : y > 0
                            ? water_segment_state(
                                  level_.environment_tiles[tile - level_.width], 2)
                            : WaterSegmentState{};
                    state.visual_state = above.flow_id == id ? 8 : 7;
                    state.phase = 0;
                    set_segment(tile, segment, state);
                }
            }
        }
        water_flows_[id].direction = 0;
        water_flow_directions_[id] = 0;
    };

    const auto begin_pool_fill = [&](std::uint8_t flow_id,
                                     WaterFlowState& flow,
                                     std::uint8_t capacity) {
        auto* source = flow_source(flow);
        flow.mode = 2;
        flow.volume_capacity = capacity;
        flow.volume_filled = 0;
        flow.pool_y = static_cast<std::uint16_t>(flow.y + 1);
        flow.pool_right_x = flow.x;
        flow.fill_segment = 2;
        flow.fill_phase = 0;
        flow.run_width = 0;
        flow.partial_segment = 0;
        flow.overflow = false;
        if (source != nullptr) {
            source->mode = 2;
        }
        water_controller_.filled_rows = 0;
        water_controller_.partial_segment = 0;
        water_controller_.fill_tick = 0;
        water_controller_.active_pool_flow = flow_id;
    };

    const auto basin_is_sealed = [&](const WaterFlowState& flow) {
        if (flow.y + 1 >= level_.height) {
            return false;
        }
        const auto blocked = [&](int x, int y) {
            return !in_bounds(x, y) || !can_flow_into(index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(y)));
        };
        if (flow.direction == 0) {
            return water_direction_zero_basin_sealed_reference(
                blocked(static_cast<int>(flow.x) - 1, flow.y),
                blocked(static_cast<int>(flow.x) + 1, flow.y));
        }
        auto scan_x = static_cast<int>(flow.x);
        while (true) {
            scan_x -= flow.direction;
            if (!in_bounds(scan_x, flow.y)) {
                return false;
            }
            const auto scan_result = water_basin_scan_step(
                !blocked(scan_x, static_cast<int>(flow.y) + 1),
                !blocked(scan_x, flow.y));
            if (scan_result == WaterBasinScanResult::Open) {
                return false;
            }
            if (scan_result == WaterBasinScanResult::Sealed) {
                return true;
            }
        }
    };

    const auto step_pool_fill = [&](std::uint8_t id,
                                    WaterFlowState& flow) -> bool {
        auto* source = flow_source(flow);
        if (source == nullptr) {
            flow.active = false;
            flow.mode = 3;
            return false;
        }
        if (flow.fill_phase == 0) {
            if (flow.pool_y == 0) {
                source->mode = 3;
                flow.mode = 3;
                return true;
            }
            --flow.pool_y;
            auto right = static_cast<int>(flow.pool_right_x);
            if (!in_bounds(right, flow.pool_y)) {
                flow.mode = 3;
                return true;
            }
            if (can_flow_into(index(
                    static_cast<std::uint16_t>(right), flow.pool_y))) {
                while (right + 1 < static_cast<int>(level_.width) &&
                       can_flow_into(index(
                           static_cast<std::uint16_t>(right + 1),
                           flow.pool_y))) {
                    ++right;
                }
            } else {
                while (right >= 0 && !can_flow_into(index(
                           static_cast<std::uint16_t>(right), flow.pool_y))) {
                    --right;
                }
            }
            if (right < 0) {
                flow.mode = 3;
                return true;
            }
            auto width = 1;
            while (right - width >= 0 && can_flow_into(index(
                       static_cast<std::uint16_t>(right - width),
                       flow.pool_y))) {
                ++width;
            }
            flow.pool_right_x = static_cast<std::uint16_t>(right);
            flow.run_width = static_cast<std::uint8_t>(
                std::min(width, 31));

            auto remaining = static_cast<int>(source->remaining) - width;
            auto missing = 0;
            flow.partial_segment = 0;
            flow.overflow = false;
            if (remaining < 0) {
                const auto deficit = -remaining;
                auto rounding_test = (width + remaining) * 3 - width;
                auto rounding = 0;
                if (rounding_test != 0 &&
                    rounding_test * 3 <= width * 3 / 2) {
                    rounding = 1;
                }
                flow.partial_segment = static_cast<std::uint8_t>(
                    deficit * 3 / width + rounding);
                flow.overflow = flow.partial_segment > 2;
                missing = deficit;
                remaining = 0;
            }

            auto filled = static_cast<int>(flow.volume_filled) + width - missing;
            if (filled > flow.volume_capacity) {
                const auto correction = static_cast<int>(flow.volume_capacity) - filled;
                filled += correction;
                remaining -= correction;
            }
            flow.volume_filled = static_cast<std::uint8_t>(
                std::clamp(filled, 0, 127));
            source->remaining = static_cast<std::uint8_t>(
                std::clamp(remaining, 0, 127));
            water_controller_.partial_segment = flow.partial_segment;
            flow.fill_phase = 1;
            return true;
        }

        const auto width = static_cast<int>(flow.run_width);
        if (width == 0 || water_controller_.fill_tick == 0 ||
            water_controller_.fill_tick % width != 0) {
            return false;
        }
        water_controller_.fill_tick = 0;
        const auto segment = flow.fill_segment;
        // cGame.method_385() writes field_43 for every completed fill tick;
        // keep the public flow snapshot on the segment being materialized.
        flow.segment = segment;
        if (!flow.overflow) {
            for (auto offset = 0; offset < width; ++offset) {
                const auto x = static_cast<int>(flow.pool_right_x) - offset;
                if (!in_bounds(x, flow.pool_y)) {
                    continue;
                }
                if (water_controller_.filled_rows > 0) {
                    auto next_segment = static_cast<std::uint8_t>(segment + 1);
                    auto next_y = static_cast<int>(flow.pool_y);
                    if (next_segment > 2) {
                        next_segment = 0;
                        ++next_y;
                    }
                    if (in_bounds(x, next_y)) {
                        const auto next_tile = index(
                            static_cast<std::uint16_t>(x),
                            static_cast<std::uint16_t>(next_y));
                        if (can_flow_into(next_tile)) {
                            auto next_state = water_segment_state(
                                level_.environment_tiles[next_tile],
                                next_segment);
                            next_state.visual_state = 8;
                            set_segment(next_tile, next_segment, next_state);
                        }
                    }
                }
                const auto tile = index(
                    static_cast<std::uint16_t>(x), flow.pool_y);
                auto current = water_segment_state(
                    level_.environment_tiles[tile], segment);
                current.flow_id = id;
                current.visual_state = 7;
                set_segment(tile, segment, current);
            }
            ++water_controller_.filled_rows;
        }

        if (flow.overflow ||
            ((flow.volume_filled >= flow.volume_capacity ||
              source->remaining == 0) &&
             segment == flow.partial_segment)) {
            flow.overflow = false;
            flow.mode = source->remaining == 0 ? 5 : 3;
            if (source->remaining == 0) {
                source->mode = 3;
                if (water_controller_.pool_tick < 0) {
                    water_controller_.fill_tick = -1;
                    // method_385() only enters dispatcher mode 4 when no
                    // method_384() reflow is coupled to this fill. Otherwise
                    // the old pool must finish descending first and performs
                    // this transition itself at pool_target_y.
                    water_controller_.dispatcher_mode = 4;
                }
            }
            return true;
        }

        if (segment == 0) {
            flow.fill_phase = 0;
            flow.fill_segment = 2;
        } else {
            --flow.fill_segment;
        }
        return true;
    };

    // Detach existing settled water below a side opening before converting
    // the outgoing volume to a source. Keep every occupied segment together
    // so cleanup, drawing and a later opening see the same retained pool.
    const auto transfer_lower_reflow_water = [&](int start_x,
                                                  int start_y,
                                                  int direction,
                                                  std::uint8_t old_flow_id) -> int {
        if (direction == 0) {
            return 0;
        }
        int x = start_x;
        int y = start_y;
        int total = 0;
        std::uint8_t pool_id = 0;

        const auto finish = [&](int volume) {
            if (pool_id != 0 && pool_id < water_flows_.size()) {
                auto& pool = water_flows_[pool_id];
                pool.volume_filled = static_cast<std::uint8_t>(
                    std::clamp(volume, 0, 127));
                int top_band = static_cast<int>(level_.height) * 3;
                int right = 0;
                for (std::uint16_t row = 0; row < level_.height; ++row) {
                    for (std::uint16_t column = 0; column < level_.width; ++column) {
                        const auto tile = index(column, row);
                        for (std::uint8_t segment = 0; segment < 3; ++segment) {
                            auto state = water_segment_state(
                                level_.environment_tiles[tile], segment);
                            if (state.flow_id != pool_id) {
                                continue;
                            }
                            const auto band = static_cast<int>(row) * 3 + segment;
                            if (band < top_band) {
                                top_band = band;
                                right = column;
                            } else if (band == top_band) {
                                right = std::max(right, static_cast<int>(column));
                            }
                        }
                    }
                }
                // Reflow begins at the actual surface, including partial
                // tiles, rather than always beginning at segment 2.
                pool.pool_y = static_cast<std::uint16_t>(top_band / 3);
                pool.fill_segment = static_cast<std::uint8_t>(top_band % 3);
                pool.pool_right_x = static_cast<std::uint16_t>(right);
                pool.x = pool.pool_right_x;
                pool.y = pool.pool_y;
                pool.segment = pool.fill_segment;
                int width = 0;
                while (right - width >= 0 && width < 31 &&
                       water_segment_state(level_.environment_tiles[index(
                           static_cast<std::uint16_t>(right - width), pool.pool_y)],
                           pool.fill_segment).flow_id == pool_id) {
                    ++width;
                }
                pool.run_width = static_cast<std::uint8_t>(width);
            }
            return volume;
        };

        for (std::size_t guard = 0; guard < level_.tile_count(); ++guard) {
            int crossed = 0;
            const auto crosses_supported_barrier = [&]() {
                if (!in_bounds(x + direction, y - 1) || !in_bounds(x, y)) {
                    return false;
                }
                const auto tile = index(
                    static_cast<std::uint16_t>(x),
                    static_cast<std::uint16_t>(y));
                const auto base = level_.base_tiles[tile];
                const auto special_barrier =
                    base == 10 || base == 37 || base == 34 || base == 35;
                const auto water_above_next =
                    level_.environment_tiles[index(
                        static_cast<std::uint16_t>(x + direction),
                        static_cast<std::uint16_t>(y - 1))] != 0;
                return special_barrier ||
                    (water_above_next && !water_base_precedes_barrier(base));
            };
            while (crosses_supported_barrier()) {
                x += direction;
            }
            if (!in_bounds(x, y)) {
                return finish(total);
            }

            int offset = 0;
            int moved_tiles = 0;
            while (in_bounds(x + offset, y) &&
                   can_flow_into(index(
                       static_cast<std::uint16_t>(x + offset),
                       static_cast<std::uint16_t>(y)))) {
                const auto tile = index(
                    static_cast<std::uint16_t>(x + offset),
                    static_cast<std::uint16_t>(y));
                bool moved_tile = false;
                for (std::uint8_t segment = 0; segment < 3; ++segment) {
                    auto state = water_segment_state(
                        level_.environment_tiles[tile], segment);
                    if (state.flow_id != old_flow_id ||
                        (state.visual_state != 7 && state.visual_state != 8)) {
                        continue;
                    }
                    if (pool_id == 0) {
                        pool_id = allocate_flow();
                        if (pool_id == 0) {
                            return finish(total);
                        }
                        auto& pool = water_flows_[pool_id];
                        pool.mode = 5;
                        pool.direction = water_flows_[old_flow_id].direction;
                        pool.source_slot = 0;
                        water_flow_directions_[pool_id] =
                            water_flow_directions_[old_flow_id];
                        water_controller_.retained_pool_flow = pool_id;
                    }
                    state.flow_id = pool_id;
                    set_segment(tile, segment, state);
                    moved_tile = true;
                }
                moved_tiles += moved_tile ? 1 : 0;
                offset += direction;
            }

            const auto width = std::abs(offset);
            if (width == 0) {
                return finish(total);
            }
            // Source volume uses tile units, even for a partially filled tile.
            total += moved_tiles;
            ++y;
            while (in_bounds(x, y) &&
                   level_.environment_tiles[index(
                       static_cast<std::uint16_t>(x),
                       static_cast<std::uint16_t>(y))] == 0) {
                x += direction;
                if (crossed >= width || !in_bounds(x, y)) {
                    return finish(total);
                }
                ++crossed;
            }
            if (!in_bounds(x, y)) {
                return finish(total);
            }
        }
        return finish(total);
    };

    // Dispatcher mode 5 is i.u_void_int_int()/cGame.method_399(). It turns
    // the settled pool volume next to a newly empty tile into a temporary
    // source and emits the mode-6 head that enters that opening.
    const auto start_water_reflow = [&]() -> bool {
        water_controller_.retained_pool_flow = 0;
        const auto touch_x = static_cast<int>(water_controller_.touch_x);
        const auto touch_y = static_cast<int>(water_controller_.touch_y);
        const auto detected_direction = water_controller_.touch_direction;
        const auto neighbor_x = detected_direction == 2
            ? touch_x
            : touch_x + detected_direction;
        const auto neighbor_y = detected_direction == 2
            ? touch_y - 1
            : touch_y;
        if (!in_bounds(neighbor_x, neighbor_y)) {
            water_controller_.dispatcher_mode = 3;
            water_controller_.touch_direction = 0;
            return false;
        }

        const auto neighbor = index(
            static_cast<std::uint16_t>(neighbor_x),
            static_cast<std::uint16_t>(neighbor_y));
        const auto settled = water_segment_state(
            level_.environment_tiles[neighbor], 2);
        const auto old_flow_id = settled.flow_id;
        if (old_flow_id == 0 || old_flow_id >= water_flows_.size()) {
            water_controller_.dispatcher_mode = 3;
            water_controller_.touch_direction = 0;
            return false;
        }

        auto& old_flow = water_flows_[old_flow_id];
        old_flow.active = true;
        old_flow.fill_phase = 0;
        const auto existing_volume = static_cast<int>(old_flow.volume_filled);

        int source_x = touch_x;
        int source_y = touch_y - 1;
        int target_y = touch_y;
        int moved_volume = 0;
        std::uint8_t source_direction = 0;
        std::int8_t old_direction = 0;
        if (detected_direction != 2) {
            // method-399 encodes field_483 (-1/+1) as packed field45 (1/2),
            // and method-390 decodes that value to the signed runtime
            // direction. The old pool therefore drains toward the opening.
            old_direction = static_cast<std::int8_t>(-detected_direction);
            source_x = touch_x + detected_direction;
            source_y = touch_y;
            target_y = touch_y + 1;
            moved_volume = transfer_lower_reflow_water(
                source_x, target_y, detected_direction, old_flow_id);
            source_direction = detected_direction < 0 ? 1u : 2u;
        }
        old_flow.direction = old_direction;
        water_flow_directions_[old_flow_id] = old_direction;

        const auto source_slot = allocate_source();
        if (source_slot >= water_sources_.size()) {
            water_controller_.dispatcher_mode = 3;
            water_controller_.touch_direction = 0;
            water_controller_.retained_pool_flow = 0;
            return false;
        }
        const auto amount = static_cast<std::uint8_t>(std::clamp(
            existing_volume - moved_volume, 0, 127));
        water_sources_[source_slot] = WaterSourceState{
            2,
            source_direction,
            amount,
            amount,
            static_cast<std::uint16_t>(source_x),
            static_cast<std::uint16_t>(source_y)};

        const auto flow_id = allocate_flow();
        if (flow_id == 0 || !in_bounds(touch_x, touch_y)) {
            water_sources_[source_slot] = WaterSourceState{};
            water_controller_.dispatcher_mode = 3;
            water_controller_.touch_direction = 0;
            water_controller_.retained_pool_flow = 0;
            return false;
        }

        std::uint8_t segment = 0;
        std::uint8_t visual_state = 3;
        std::int8_t flow_direction = 0;
        if (detected_direction < 0) {
            segment = 2;
            visual_state = 11;
            flow_direction = 1;
        } else if (detected_direction == 1) {
            segment = 2;
            visual_state = 14;
            flow_direction = -1;
        }
        auto& flow = water_flows_[flow_id];
        flow.active = true;
        flow.mode = 6;
        flow.x = static_cast<std::uint16_t>(touch_x);
        flow.y = static_cast<std::uint16_t>(touch_y);
        flow.segment = segment;
        flow.direction = flow_direction;
        flow.source_slot = source_slot;
        flow.volume_capacity = amount;
        water_flow_directions_[flow_id] = flow_direction;
        set_segment(
            index(flow.x, flow.y),
            segment,
            WaterSegmentState{flow_id, visual_state, 0});

        water_controller_.pool_tick = 0;
        water_controller_.reflow_flow = old_flow_id;
        water_controller_.pool_target_y = static_cast<std::int16_t>(target_y);
        water_controller_.fill_tick = -1;
        water_controller_.dispatcher_mode = 1;
        water_controller_.touch_direction = 0;
        if (detected_direction == 2) {
            // method_399() clears field_481/field_482 for a vertical opening;
            // method_384() must not reuse that cell as a lateral span bound.
            water_controller_.touch_x = -1;
            water_controller_.touch_y = -1;
        }
        return true;
    };

    // Once the mode-6 stream begins filling below, method_384() drains the
    // old pool at the same width cadence. Every cleared surface segment is
    // moved one segment downward until the vacated obstacle row is reached.
    const auto step_water_reflow = [&]() -> bool {
        const auto flow_id = water_controller_.reflow_flow;
        if (flow_id == 0 || flow_id >= water_flows_.size()) {
            water_controller_.pool_tick = -1;
            water_controller_.retained_pool_flow = 0;
            return false;
        }
        auto& flow = water_flows_[flow_id];
        if (!flow.active || flow.pool_y >= level_.height) {
            water_controller_.pool_tick = -1;
            water_controller_.retained_pool_flow = 0;
            return false;
        }

        if (flow.fill_phase == 0) {
            flow.fill_phase = 1;
            auto right = static_cast<int>(flow.pool_right_x);
            const auto row = static_cast<int>(flow.pool_y);
            const auto old_width = static_cast<int>(flow.run_width);
            const auto flowable_at = [&](int x) {
                return in_bounds(x, row) && can_flow_into(index(
                    static_cast<std::uint16_t>(x),
                    static_cast<std::uint16_t>(row)));
            };

            if (flow.direction != 0) {
                if (flow.direction < 0) {
                    // raw field45=2 is decoded to runtime direction -1;
                    // method-384 uses the >= touch bound for that encoding.
                    while (right >= water_controller_.touch_x &&
                           flowable_at(right + 1)) {
                        ++right;
                    }
                } else {
                    while (right <= water_controller_.touch_x &&
                           flowable_at(right + 1)) {
                        ++right;
                    }
                }
            } else if (flowable_at(right + 1)) {
                while (flowable_at(right + 1)) {
                    ++right;
                }
            } else {
                auto scanned = 0;
                while (scanned < old_width) {
                    ++scanned;
                    if (flowable_at(right)) {
                        scanned = old_width;
                    } else {
                        --right;
                    }
                }
            }

            if (water_controller_.touch_direction != 2 &&
                right <= water_controller_.touch_x) {
                while (flowable_at(right + 1)) {
                    ++right;
                }
            }
            flow.pool_right_x = static_cast<std::uint16_t>(
                std::clamp(right, 0, static_cast<int>(level_.width) - 1));
            std::uint8_t width = 1;
            while (width < 31 && flowable_at(right - width)) {
                ++width;
            }
            flow.run_width = width;
            // method_384() case 0 only records the recomputed right edge and
            // width. Segment draining starts when case 1 runs on the next tick.
            return true;
        }

        if (flow.pool_y == water_controller_.pool_target_y) {
            water_controller_.pool_tick = -1;
            water_controller_.fill_tick = -1;
            clear_segments_for_flow(flow_id);
            settle_retained_pool();
            water_controller_.retained_pool_flow = 0;
            flow = WaterFlowState{};
            water_flow_directions_[flow_id] = 0;
            water_controller_.reflow_flow = 0;
            water_controller_.dispatcher_mode = 4;
            return true;
        }

        const auto width = static_cast<int>(flow.run_width);
        if (width <= 0 || water_controller_.pool_tick == 0 ||
            water_controller_.pool_tick % width != 0) {
            return false;
        }
        water_controller_.pool_tick = 0;
        const auto segment = flow.fill_segment;
        const auto belongs_to_retained_pool = [&](WaterSegmentState state) {
            const auto retained_id = water_controller_.retained_pool_flow;
            return retained_id != 0 && state.flow_id == retained_id &&
                retained_id < water_flows_.size() &&
                water_flows_[retained_id].active;
        };
        for (auto offset = 0; offset < width; ++offset) {
            const auto x = static_cast<int>(flow.pool_right_x) - offset;
            if (!in_bounds(x, flow.pool_y)) {
                continue;
            }
            const auto tile = index(
                static_cast<std::uint16_t>(x), flow.pool_y);
            // The scan follows the old basin geometry. A lower segment may
            // already belong to the stable pool detached at the opening.
            if (!belongs_to_retained_pool(water_segment_state(
                    level_.environment_tiles[tile], segment))) {
                clear_segment(tile, segment);
            }

            auto next_segment = static_cast<std::uint8_t>(segment + 1u);
            auto next_y = static_cast<int>(flow.pool_y);
            if (next_segment > 2) {
                next_segment = 0;
                ++next_y;
            }
            if (!in_bounds(x, next_y)) {
                continue;
            }
            const auto next_tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(next_y));
            auto next = water_segment_state(
                level_.environment_tiles[next_tile], next_segment);
            // Keep the retained pool's owner and phase while its surface
            // inherits the descending wave in this same reflow step.
            const auto keep_existing =
                (next_y == water_controller_.pool_target_y && segment == 2)
                    ? next.visual_state == 0 || next.visual_state == 3
                    : next.visual_state == 9 || next.visual_state == 12;
            if (!keep_existing) {
                next.visual_state = 7;
                set_segment(next_tile, next_segment, next);
            }
        }

        if (segment == 2) {
            flow.fill_phase = 0;
            flow.fill_segment = 0;
            ++flow.pool_y;
        } else {
            ++flow.fill_segment;
        }
        return true;
    };

    bool changed = false;
    bool queued_reflow_loaded = false;
    auto queued_reflow_it = water_reflow_queue_.end();
    bool retired_mode3_this_frame = false;

    // A failed mode-5 start can return the dispatcher to idle while leaving
    // a mode-3 record for the normal retirement scan. Retire that record here
    // before the idle early return; defer queue ownership for one frame so a
    // newly freed slot cannot be reused in the same dispatch.
    if (water_controller_.dispatcher_mode == 3) {
        for (std::uint8_t id = 1; id < water_flows_.size(); ++id) {
            auto& flow = water_flows_[id];
            if (!flow.active || flow.mode != 3) {
                continue;
            }
            clear_visual6_for_flow(id);
            flow = WaterFlowState{};
            water_flow_directions_[id] = 0;
            retired_mode3_this_frame = true;
            changed = true;
        }
    }

    // Java keeps one lVoid() touch coordinate, but the C++ object scan can
    // open several water blockers in one pass. Retain later openings until
    // the mode-1/2/4/5 controller lifecycle and mode-1/2/3/6/7 flow
    // ownership have released the shared controller. Mode 3 is retired by
    // the dispatcher scan below, so it must not be reused in this frame.
    const auto has_cleanup_or_pool_flow = std::any_of(
        water_flows_.begin(),
        water_flows_.end(),
        [](const WaterFlowState& flow) {
            return flow.active &&
                (flow.mode == 1 || flow.mode == 2 || flow.mode == 3 ||
                 flow.mode == 6 || flow.mode == 7);
        });
    const auto reflow_busy = water_controller_.dispatcher_mode == 5 ||
        water_controller_.dispatcher_mode == 4 ||
        water_controller_.dispatcher_mode == 1 ||
        water_controller_.reflow_flow != 0 ||
        water_controller_.pool_tick >= 0 ||
        has_cleanup_or_pool_flow;
    if (!water_reflow_queue_.empty() && !reflow_busy &&
        !retired_mode3_this_frame &&
        !water_controller_.activate_sources) {
        // The preceding reflow can move the neighbor that was selected when
        // the request was queued. Re-read the current water surface before
        // claiming the shared touch controller; requests with no source stay
        // pending instead of being consumed as an invalid mode-5 start.
        const auto detect_direction = [this](
            std::uint16_t x,
            std::uint16_t y) -> std::int8_t {
            if (x == 0 || y == 0 || x + 1 >= level_.width) {
                return 0;
            }
            const auto has_active_source = [this](
                std::uint16_t neighbor_x,
                std::uint16_t neighbor_y) {
                const auto neighbor = index(neighbor_x, neighbor_y);
                const auto source = water_segment_state(
                    level_.environment_tiles[neighbor], 2);
                return source.flow_id != 0 &&
                    source.flow_id < water_flows_.size() &&
                    water_flows_[source.flow_id].active;
            };
            if (level_.environment_tiles[index(
                    static_cast<std::uint16_t>(x - 1), y)] != 0 &&
                has_active_source(
                    static_cast<std::uint16_t>(x - 1), y)) {
                return -1;
            }
            if (level_.environment_tiles[index(
                    static_cast<std::uint16_t>(x + 1), y)] != 0 &&
                has_active_source(
                    static_cast<std::uint16_t>(x + 1), y)) {
                return 1;
            }
            if (level_.environment_tiles[index(
                    x, static_cast<std::uint16_t>(y - 1))] != 0 &&
                has_active_source(
                    x, static_cast<std::uint16_t>(y - 1))) {
                return 2;
            }
            return 0;
        };
        for (auto it = water_reflow_queue_.begin();
             it != water_reflow_queue_.end();
             ++it) {
            const auto direction = detect_direction(it->x, it->y);
            if (direction == 0) {
                continue;
            }
            it->direction = direction;
            queued_reflow_it = it;
            water_controller_.touch_x = static_cast<std::int16_t>(it->x);
            water_controller_.touch_y = static_cast<std::int16_t>(it->y);
            water_controller_.touch_direction = direction;
            water_controller_.dispatcher_mode = 5;
            queued_reflow_loaded = true;
            changed = true;
            break;
        }
    }

    // cGame.method_236() consumes field_474 before method_381() scans flow
    // slots. Only one registered source is converted from base 38 to a live
    // flow per activation pulse; method_393() then arms the dispatcher gate.
    const auto activate_next_source = [&]() {
        if (!water_controller_.activate_sources) {
            return;
        }
        water_controller_.activate_sources = false;
        if (water_controller_.source_cursor >= water_controller_.source_count) {
            water_controller_.source_cursor = 0;
            water_controller_.source_count = 0;
            return;
        }

        const auto source_slot = water_controller_.source_cursor++;
        if (source_slot >= water_sources_.size()) {
            return;
        }
        auto& source = water_sources_[source_slot];
        if (source.mode != 1 || source.x >= level_.width ||
            source.y >= level_.height) {
            return;
        }
        source.mode = 2;
        const auto source_tile = index(source.x, source.y);
        level_.base_tiles[source_tile] = kEmpty;
        if (source.y + 1 >= level_.height) {
            source.mode = 3;
            return;
        }
        const auto flow_id = allocate_flow();
        if (flow_id == 0) {
            source.mode = 3;
            return;
        }
        const auto below = index(
            source.x,
            static_cast<std::uint16_t>(source.y + 1));
        set_segment(below, 0, WaterSegmentState{flow_id, 0, 0});
        auto& flow = water_flows_[flow_id];
        flow.x = source.x;
        flow.y = static_cast<std::uint16_t>(source.y + 1);
        flow.segment = 0;
        flow.direction = 0;
        flow.source_slot = source_slot;
        flow.volume_capacity = source.remaining;
        water_flow_directions_[flow_id] = 0;
        water_controller_.dispatcher_mode = 1;
        changed = true;
    };

    // method_383() is entered through dispatcher mode 4 after a source is
    // exhausted. It clears the source record and emits a mode-7 flow that
    // walks the old trail back toward the last water surface. The next source
    // is not released until that cleanup flow reaches visual state 7.
    const auto start_source_cleanup = [&]() {
        for (std::uint8_t source_slot = 0;
             source_slot < water_sources_.size();
             ++source_slot) {
            auto& source = water_sources_[source_slot];
            if (source.mode != 3) {
                continue;
            }
            const auto source_x = source.x;
            const auto source_y = source.y;
            const auto source_direction = source.direction;
            source = WaterSourceState{};

            int start_x = static_cast<int>(source_x);
            int start_y = static_cast<int>(source_y);
            std::uint8_t start_segment = 0;
            std::int8_t direction = 0;
            if (source_direction == 0) {
                ++start_y;
            } else if (source_direction == 1) {
                ++start_x;
                start_segment = 2;
                direction = 1;
            } else if (source_direction == 2) {
                --start_x;
                start_segment = 2;
                direction = -1;
            }
            if (!in_bounds(start_x, start_y)) {
                continue;
            }
            const auto flow_id = allocate_flow();
            if (flow_id == 0) {
                continue;
            }
            // i.a(IIBBBB)B with visual=7 calls c(x,y,segment) before the
            // allocator writes the new mode-7 flow record. Keep that order
            // explicit even though the structured slot is not packed yet.
            const auto cleanup_tile = index(
                static_cast<std::uint16_t>(start_x),
                static_cast<std::uint16_t>(start_y));
            clear_segment(cleanup_tile, start_segment);
            auto& cleanup = water_flows_[flow_id];
            cleanup.active = true;
            cleanup.mode = 7;
            cleanup.x = static_cast<std::uint16_t>(start_x);
            cleanup.y = static_cast<std::uint16_t>(start_y);
            cleanup.segment = start_segment;
            cleanup.direction = direction;
            cleanup.source_slot = 0xff;
            water_flow_directions_[flow_id] = direction;
        }
        water_controller_.dispatcher_mode = 2;
    };

    activate_next_source();
    if (water_controller_.pool_tick >= 0 &&
        water_controller_.fill_tick >= 0) {
        ++water_controller_.pool_tick;
        changed = step_water_reflow() || changed;
    }
    if (water_controller_.dispatcher_mode == 5) {
        const auto started = start_water_reflow();
        if (started && queued_reflow_loaded) {
            water_reflow_queue_.erase(queued_reflow_it);
        }
        changed = started || changed;
        return finish_step(changed);
    }
    if (water_controller_.dispatcher_mode == 1) {
        // method_381() case 1 is an intentional one-frame gate. The source
        // head written above remains segment 0 until the next tick.
        water_controller_.dispatcher_mode = 2;
        return finish_step(changed);
    }
    if (water_controller_.dispatcher_mode == 4) {
        start_source_cleanup();
        return finish_step(true);
    }
    // cGame.method_381() case 3/default is an idle dispatcher gate. The
    // preceding method_384() reflow block has already run when applicable,
    // but an idle mode must not advance any active flow slots.
    if (water_controller_.dispatcher_mode != 2) {
        return finish_step(changed);
    }

    // DiamondRushSource/i.java:16067-16078 scans dispatcher slots 1..15.
    // High slots may not fit the packed 3-bit cell id, but their mode-3
    // records still have to be retired by the structured dispatcher.
    for (std::uint8_t id = 1; id < water_flows_.size(); ++id) {
        auto& flow = water_flows_[id];
        if (flow.active && flow.mode == 3) {
            clear_visual6_for_flow(id);
            flow = WaterFlowState{};
            water_flow_directions_[id] = 0;
            changed = true;
            continue;
        }
        if (!flow.active || flow.x >= level_.width || flow.y >= level_.height) {
            continue;
        }
        if (flow.mode == 2) {
            if (water_controller_.fill_tick >= 0) {
                ++water_controller_.fill_tick;
            }
            changed = step_pool_fill(id, flow) || changed;
            continue;
        }
        if (flow.mode != 1 && flow.mode != 6 && flow.mode != 7) {
            continue;
        }
        const auto tile = index(flow.x, flow.y);
        auto state = water_segment_state(level_.environment_tiles[tile], flow.segment);
        if (flow.mode == 7 && state.visual_state == 6) {
            // method_396() clears the previous mode-7 visual-6 head when the
            // cleanup flow has advanced past it. Rendering is side-effect
            // free here, so perform that deferred clear at the next update,
            // after the segment has remained drawable for one frame.
            clear_segment(tile, flow.segment);
            state = WaterSegmentState{};
            changed = true;
        }
        if (state.flow_id == 0 && flow.mode != 7) {
            state = WaterSegmentState{id, 0, 0};
            set_segment(tile, flow.segment, state);
            changed = true;
        }

        auto next_segment = static_cast<std::uint8_t>(flow.segment + 1u);
        auto next_y = flow.y;
        if (next_segment > 2) {
            next_segment = 0;
            ++next_y;
        }
        if (state.phase == 0 && next_y < level_.height) {
            const auto next_tile = index(flow.x, next_y);
            const auto next_state = water_segment_state(
                level_.environment_tiles[next_tile], next_segment);
            if (next_state.visual_state == 7 &&
                next_state.flow_id > 0 &&
                next_state.flow_id < water_flows_.size() &&
                next_state.flow_id != id) {
                if (flow.mode == 7) {
                    // method_390() sees the next water surface while walking
                    // a mode-7 cleanup trail: remove this cleanup slot and
                    // arm the source dispatcher for the following frame.
                    flow = WaterFlowState{};
                    water_flow_directions_[id] = 0;
                    water_controller_.dispatcher_mode = 3;
                    water_controller_.activate_sources = true;
                    changed = true;
                    continue;
                }
                auto& pool = water_flows_[next_state.flow_id];
                const auto source_slot = flow.source_slot;
                pool.active = true;
                pool.mode = 2;
                pool.pool_right_x = flow.x;
                pool.pool_y = next_y;
                pool.fill_segment = next_segment == 0
                    ? std::uint8_t{2}
                    : static_cast<std::uint8_t>(next_segment - 1u);
                pool.fill_phase = 0;
                pool.run_width = 0;
                pool.partial_segment = 0;
                pool.source_slot = source_slot;
                pool.overflow = false;
                if (source_slot < water_sources_.size()) {
                    auto& source = water_sources_[source_slot];
                    source.mode = 2;
                    pool.volume_capacity = static_cast<std::uint8_t>(
                        std::clamp(
                            static_cast<int>(pool.volume_filled) +
                                static_cast<int>(source.remaining),
                            0,
                            127));
                }
                water_controller_.filled_rows = 1;
                water_controller_.partial_segment = 0;
                water_controller_.fill_tick = 0;
                water_controller_.active_pool_flow = next_state.flow_id;
                flow = WaterFlowState{};
                water_flow_directions_[id] = 0;
                changed = true;
                continue;
            }
        }

        const auto advance_head = [&](std::size_t target,
                                      std::uint8_t target_segment,
                                      std::int8_t direction) {
            if (flow.mode == 7) {
                // method_392(..., var5=true) retains the old flow id/phase and
                // writes visual 6 into the next segment. Java's renderer
                // clears that transient head after drawing it; the next
                // update handles that deferred clear above.
                auto cleanup_head = water_segment_state(
                    level_.environment_tiles[target], target_segment);
                cleanup_head.visual_state = 6;
                set_segment(target, target_segment, cleanup_head);
            } else {
                auto trail = state;
                // method_392() writes visual 3 only for a plain state-0
                // falling head. A lateral state 4/5 that turns downward is
                // retained so it becomes the 8/10 transition composition
                // once this flow is no longer current at the old segment.
                if (trail.visual_state == 0) {
                    trail.visual_state = 3;
                }
                set_segment(tile, flow.segment, trail);
                auto next_head = water_segment_state(
                    level_.environment_tiles[target], target_segment);
                next_head.flow_id = id;
                next_head.visual_state = 0;
                set_segment(
                    target,
                    target_segment,
                    next_head);
            }
            flow.x = static_cast<std::uint16_t>(target % level_.width);
            flow.y = static_cast<std::uint16_t>(target / level_.width);
            flow.segment = target_segment;
            flow.direction = direction;
            water_flow_directions_[id] = direction;
            changed = true;
        };

        const auto advance_horizontal_phase = [&](std::size_t target,
                                                   std::uint8_t segment,
                                                   std::uint8_t old_phase) {
            auto target_state = water_segment_state(
                level_.environment_tiles[target], segment);
            target_state.phase = static_cast<std::uint8_t>(old_phase + 1u);
            if (target_state.phase > 2) {
                target_state.phase = 0;
            }
            set_segment(target, segment, target_state);
            changed = true;
        };

        if (flow.direction != 0 &&
            (flow.segment != 2 || state.phase != 0)) {
            advance_horizontal_phase(tile, flow.segment, state.phase);
            continue;
        }

        bool moved = false;
        if (flow.segment < 2) {
            advance_head(tile, static_cast<std::uint8_t>(flow.segment + 1), 0);
            moved = true;
        } else if (flow.segment == 2 && flow.y + 1 < level_.height) {
            const auto below = index(flow.x, static_cast<std::uint16_t>(flow.y + 1));
            if (can_flow_into(below)) {
                advance_head(below, 0, 0);
                moved = true;
            }
        }
        if (moved) {
            continue;
        }

        const auto origin_x = flow.x;
        const auto origin_y = flow.y;
        const auto source_slot = flow.source_slot;
        const auto horizontal_state = [&](int target_x, int dx) {
            const auto below_y = static_cast<int>(origin_y) + 1;
            const auto below_open = in_bounds(target_x, below_y) &&
                water_base_precedes_barrier(level_.base_tiles[index(
                    static_cast<std::uint16_t>(target_x),
                    static_cast<std::uint16_t>(below_y))]);
            // method_386() advances x before its second visual-state test:
            // both i.java and cGame.java then inspect x + direction. Keep
            // that ahead-tile gate separate from try_lateral()'s opening
            // predicate, which only validates the new head itself.
            auto ahead_open = true;
            const auto ahead_x = target_x + dx;
            if (in_bounds(ahead_x, origin_y)) {
                const auto ahead_base = level_.base_tiles[index(
                    static_cast<std::uint16_t>(ahead_x),
                    static_cast<std::uint16_t>(origin_y))];
                // method_386() only excludes the four special barriers here;
                // it does not repeat the target-cell flowability predicate.
                ahead_open = ahead_base != 10 && ahead_base != 37 &&
                    ahead_base != 34 && ahead_base != 35;
            }
            if (below_open && ahead_open) {
                return static_cast<std::uint8_t>(dx > 0 ? 9 : 12);
            }
            if (flow.mode == 6 &&
                water_controller_.touch_x == target_x &&
                water_controller_.touch_y == origin_y) {
                return static_cast<std::uint8_t>(dx > 0 ? 11 : 14);
            }
            return static_cast<std::uint8_t>(dx > 0 ? 4 : 5);
        };
        const auto try_lateral = [&](int dx) {
            const auto target_x = static_cast<int>(origin_x) + dx;
            if (!in_bounds(target_x, origin_y)) {
                return false;
            }
            const auto target = index(
                static_cast<std::uint16_t>(target_x), origin_y);
            if (water_lateral_result(
                    level_.base_tiles[target],
                    static_cast<std::int8_t>(dx)) == -2) {
                return false;
            }
            flow.x = static_cast<std::uint16_t>(target_x);
            flow.direction = static_cast<std::int8_t>(dx);
            water_flow_directions_[id] = flow.direction;
            if (flow.mode == 7) {
                set_segment(target, flow.segment, WaterSegmentState{});
            } else {
                auto target_state = water_segment_state(
                    level_.environment_tiles[target], flow.segment);
                target_state.flow_id = id;
                target_state.visual_state = horizontal_state(target_x, dx);
                set_segment(target, flow.segment, target_state);
            }
            advance_horizontal_phase(target, flow.segment, state.phase);
            return true;
        };

        bool branched = false;
        if (flow.direction == 0) {
            if (flow.mode == 7) {
                clear_segment(tile, flow.segment);
            } else {
                auto trail = state;
                trail.visual_state = 15;
                set_segment(tile, flow.segment, trail);
            }
            if (try_lateral(1)) {
                const auto left_x = static_cast<int>(origin_x) - 1;
                if (in_bounds(left_x, origin_y)) {
                    const auto left = index(
                        static_cast<std::uint16_t>(left_x), origin_y);
                    if (can_flow_into(left)) {
                        const auto branch_id = allocate_flow();
                        if (branch_id != 0) {
                            auto& branch = water_flows_[branch_id];
                            branch.x = static_cast<std::uint16_t>(left_x);
                            branch.y = origin_y;
                            branch.segment = 2;
                            branch.direction = -1;
                            branch.source_slot = source_slot;
                            if (flow.mode == 7) {
                                branch.mode = 7;
                                clear_segment(left, 2);
                            } else {
                                set_segment(left, 2, WaterSegmentState{
                                    branch_id,
                                    5,
                                    0});
                            }
                            water_flow_directions_[branch_id] = -1;
                            changed = true;
                        }
                    }
                }
                branched = true;
            } else {
                branched = try_lateral(-1);
            }
        } else {
            branched = try_lateral(flow.direction);
        }
        if (!branched) {
            flow.x = origin_x;
            flow.y = origin_y;
            const auto support = origin_y + 1 < level_.height
                ? index(origin_x, static_cast<std::uint16_t>(origin_y + 1))
                : level_.tile_count();
            const auto capacity = support < level_.state_tiles.size()
                ? water_pool_capacity(level_.state_tiles[support])
                : std::uint8_t{0};
            if (support < level_.state_tiles.size() &&
                water_state_supports_pool(level_.state_tiles[support]) &&
                basin_is_sealed(flow)) {
                begin_pool_fill(id, flow, capacity);
            } else {
                flow.mode = 3;
            }
            changed = true;
        }
    }
    return finish_step(changed);
}
void GameplaySession::initialize_water() {
    if (level_.environment_tiles.size() != level_.tile_count()) {
        level_.environment_tiles.assign(level_.tile_count(), 0);
    }
    water_flows_.fill(WaterFlowState{});
    water_sources_.fill(WaterSourceState{});
    water_controller_ = WaterControllerState{};
    water_flow_directions_.fill(0);

    const auto allocate_source = [&]() -> std::uint8_t {
        for (std::uint8_t slot = 0; slot < water_sources_.size(); ++slot) {
            if (water_sources_[slot].mode == 0) {
                return slot;
            }
        }
        return static_cast<std::uint8_t>(water_sources_.size());
    };
    const auto allocate_flow = [&]() -> std::uint8_t {
        for (std::uint8_t id = 1; id < water_flows_.size() && id < 8; ++id) {
            if (!water_flows_[id].active) {
                water_flows_[id] = WaterFlowState{};
                water_flows_[id].active = true;
                water_flows_[id].mode = 1;
                return id;
            }
        }
        return 0;
    };

    // Java's method_370()/bC_void() only registers sources. It scans x first
    // and y second, preserving the source cursor order used by method_236().
    // method_400()/method_393() are deliberately deferred until the first
    // gameplay dispatcher tick; a base-38 cell remains visible in the loaded
    // level until that source is actually activated.
    for (std::uint16_t x = 0; x < level_.width; ++x) {
        for (std::uint16_t y = 0; y < level_.height; ++y) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 38) {
                continue;
            }
            level_.trigger_tiles[tile] = 27;
            level_.environment_tiles[tile] = 0;
            const auto source_slot = allocate_source();
            if (source_slot >= water_sources_.size()) {
                continue;
            }
            const auto raw_amount = level_.state_tiles[tile];
            const auto amount = static_cast<std::uint8_t>(std::clamp(
                raw_amount, 0, 127));
            water_sources_[source_slot] = WaterSourceState{
                1, 0, amount, amount, x, y};
            ++water_controller_.source_count;
        }
    }
    // method_371() initializes field_474=true while the dispatcher itself is
    // idle (mode 3). The first call to step_water() consumes that flag, starts
    // only source_cursor, and then performs the mode-1 -> mode-2 gate.
    water_controller_.dispatcher_mode = 3;
    water_controller_.activate_sources = water_controller_.source_count > 0;

    // Preserve legacy water state in loaded levels. The old port encoded it
    // as kind 7/8 in bits 3..6; normalize that one-cell form into a real
    // segment so renderer and physics use the same storage.
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            const auto legacy = static_cast<std::uint8_t>(
                (static_cast<std::uint32_t>(level_.environment_tiles[tile]) >> 3u) & 0x0fu);
            if (legacy != 7 && legacy != 8 ||
                water_segment_state(level_.environment_tiles[tile], 0).flow_id != 0) {
                continue;
            }
            const auto id = allocate_flow();
            if (id == 0) {
                break;
            }
            level_.environment_tiles[tile] = water_pack_segment(
                0,
                0,
                WaterSegmentState{id, legacy, 0});
            water_flows_[id].x = x;
            water_flows_[id].y = y;
            water_flows_[id].segment = 0;
            water_flows_[id].direction = 0;
            water_flows_[id].source_slot = 0xff;
            water_flows_[id].volume_capacity = 0;
            water_flow_directions_[id] = 0;
            if (legacy == 7) {
                water_flows_[id].active = false;
                water_flows_[id].mode = 7;
            }
        }
    }

    // Rebuild slot coordinates when a checkpoint/save already contains
    // field_500 segments. Source-created slots above already have a live
    // coordinate and are left untouched.
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            for (std::uint8_t segment = 0; segment < 3; ++segment) {
                const auto state = water_segment_state(
                    level_.environment_tiles[tile], segment);
                if (state.flow_id == 0 || state.flow_id >= water_flows_.size() ||
                    water_flows_[state.flow_id].x != 0 ||
                    water_flows_[state.flow_id].y != 0 ||
                    water_flows_[state.flow_id].segment != 0 ||
                    water_flows_[state.flow_id].active) {
                    continue;
                }
                auto& flow = water_flows_[state.flow_id];
                flow.active = state.visual_state != 7;
                flow.mode = state.visual_state == 7 ? 7 : 1;
                flow.x = x;
                flow.y = y;
                flow.segment = segment;
                flow.direction = 0;
                flow.source_slot = 0xff;
                water_flow_directions_[state.flow_id] = 0;
            }
        }
    }
}

bool GameplayWaterSystem::step(GameplaySession& session) {
    return session.step_water();
}

}  // namespace dr
