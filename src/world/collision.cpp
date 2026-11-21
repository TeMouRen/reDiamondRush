#include "world/level_session.hpp"

#include <array>
#include <cstdlib>

#include "world/level_detail.hpp"

namespace dr {

using namespace detail;

bool GameplaySession::can_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    if (is_closed_door(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto base = level_.base_tiles[tile];

    if (base == kEmpty) {
        return true;
    }
    switch (base) {
    case 1:
    case 2:
    case 4:
    case 5:
    case 6:
    case 7:
    case 10:
    case 11:
    case 14:
    case 19:
    case 24:
    case 26:
    case 27:
    case 33:
    case 40:
    case 41:
    case 42:
    case 43:
    case 45:
    case 50:
    case 51:
    case 52:
    case 53:
        return true;
    default:
        return false;
    }
}

bool GameplaySession::can_occupy_empty_tile(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    const auto trigger_value = level_.trigger_tiles[tile];
    const auto trigger = static_cast<std::uint8_t>(trigger_value & 0xff);
    // Movable objects and patrollers share cGame.method_310().
    // Rocks use the separate destination test below.
    return trigger != 14 && trigger != 33 && trigger != 4 && trigger != 32 &&
        (trigger != 7 || ((trigger_value >> 8) & 0xf0) != 0);
}

bool GameplaySession::can_rock_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    // cGame.method_309() is the rock/diamond destination test. It is
    // deliberately different from method_310(), which is used by the
    // player's movable-object interactions: ordinary rocks may enter a
    // normal empty tile even when its linked door state is still closed.
    const auto trigger_code = static_cast<std::uint8_t>(
        level_.trigger_tiles[tile] & 0xff);
    return trigger_code != 14 && trigger_code != 33 &&
        trigger_code != 5 && trigger_code != 28;
}

bool GameplaySession::can_special_object_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto base = level_.base_tiles[tile];
    const auto signed_base = static_cast<std::int8_t>(base);
    const auto trigger = static_cast<std::uint8_t>(
        level_.trigger_tiles[tile] & 0xff);
    // cGame.method_308(): this is the broad destination predicate used by
    // the base-47 post-dispatch, not the empty-tile predicates 309/310.
    return signed_base < 80 && signed_base != 30 && signed_base != 10 &&
        signed_base != 37 && signed_base != 34 && signed_base != 35 &&
        trigger != 14 && trigger != 33 &&
        trigger != 15 && trigger != 4 && trigger != 16;
}

bool GameplaySession::moving_object_overlaps_tile(
    int tile_x,
    int tile_y,
    int object_x,
    int object_y) const noexcept {
    if (std::abs(tile_x - object_x) > 1 || std::abs(tile_y - object_y) > 1 ||
        !in_bounds(object_x, object_y)) {
        return false;
    }
    const auto object = index(
        static_cast<std::uint16_t>(object_x),
        static_cast<std::uint16_t>(object_y));
    const auto direction = static_cast<std::uint8_t>(level_.state_tiles[object] & 7);
    const auto progress = direction == 0 ? 0 : object_motions_[object].progress;
    const auto [move_x, move_y] = ice_direction_delta(direction);
    const auto tile_pixel_x = tile_x * 24;
    const auto tile_pixel_y = tile_y * 24;
    const auto object_pixel_x = object_x * 24 - move_x * progress;
    const auto object_pixel_y = object_y * 24 - move_y * progress;
    return std::abs(tile_pixel_x - object_pixel_x) < 24 &&
        std::abs(tile_pixel_y - object_pixel_y) < 24;
}

bool GameplaySession::patroller_overlaps_player(
    int object_x,
    int object_y,
    std::int32_t object_state,
    std::uint8_t object_progress) const noexcept {
    if (!in_bounds(object_x, object_y) ||
        std::abs(object_x - static_cast<int>(player_x_)) > 1 ||
        std::abs(object_y - static_cast<int>(player_y_)) > 1) {
        return false;
    }

    constexpr std::array<int, 5> direction_x{0, 0, -1, 0, 1};
    constexpr std::array<int, 5> direction_y{0, 1, 0, -1, 0};
    const auto object_direction = static_cast<std::uint8_t>(object_state & 7);
    const auto player_direction = player_turning_
        ? 0u
        : direction_code(player_motion_direction_);
    const auto player_progress = player_turning_ ? 0 : player_motion_ticks_;
    const auto object_dx = object_direction < direction_x.size()
        ? direction_x[object_direction]
        : 0;
    const auto object_dy = object_direction < direction_y.size()
        ? direction_y[object_direction]
        : 0;
    const auto player_dx = player_direction < direction_x.size()
        ? direction_x[player_direction]
        : 0;
    const auto player_dy = player_direction < direction_y.size()
        ? direction_y[player_direction]
        : 0;
    const auto object_pixel_x = object_x * kTileSize +
        object_dx * static_cast<int>(object_progress);
    const auto object_pixel_y = object_y * kTileSize +
        object_dy * static_cast<int>(object_progress);
    const auto player_pixel_x = static_cast<int>(player_x_) * kTileSize +
        player_dx * static_cast<int>(player_progress);
    const auto player_pixel_y = static_cast<int>(player_y_) * kTileSize +
        player_dy * static_cast<int>(player_progress);
    return std::abs(object_pixel_x - player_pixel_x) < kTileSize &&
        std::abs(object_pixel_y - player_pixel_y) < kTileSize;
}

}  // namespace dr
