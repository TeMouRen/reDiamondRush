#include "world/level_session.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

#include "world/chest_rules.hpp"
#include "world/level_detail.hpp"
#include "player/animation_rules.hpp"

namespace dr {
using namespace detail;

bool GameplaySession::is_closed_door(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto trigger = level_.trigger_tiles[index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y))];
    return (trigger & 0xff) == kDoorTrigger && ((trigger >> 8) & 0xf0) < 0x20;
}

bool GameplaySession::try_unlock_adjacent_lock() {
    if (action_active_) {
        return false;
    }
    for (const int dx : {-1, 1}) {
        const auto lock_x = static_cast<int>(player_x_) + dx;
        if (!in_bounds(lock_x, player_y_)) {
            continue;
        }
        const auto tile = index(static_cast<std::uint16_t>(lock_x), player_y_);
        auto& trigger = level_.trigger_tiles[tile];
        const auto code = static_cast<std::uint8_t>(trigger & 0xff);
        if (code != 8 && code != 9) {
            continue;
        }
        auto state = trigger >> 8;
        if ((state & 0x100) != 0) {
            continue;
        }
        auto& keys = code == 9 ? gold_keys_ : silver_keys_;
        if (keys == 0) {
            continue;
        }
        action_kind_ = ActionKind::Unlock;
        action_active_ = true;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_direction_ = dx > 0 ? MoveDirection::Right : MoveDirection::Left;
        action_animation_ = dx > 0 ? 18u : 17u;
        unlock_tile_ = tile;
        return true;
    }
    return false;
}

std::optional<std::uint8_t> GameplaySession::held_unlock_key() const noexcept {
    if (!unlock_tile_ || action_ticks_ >= kUnlockRaiseSteps) {
        return std::nullopt;
    }
    switch (level_.trigger_tiles[*unlock_tile_] & 0xff) {
    case 9: return std::uint8_t{4}; // Gold key item.
    case 8: return std::uint8_t{5}; // Silver key item.
    default: return std::nullopt;
    }
}

bool GameplaySession::commit_unlock_action() {
    if (!unlock_tile_ || *unlock_tile_ >= level_.tile_count()) {
        return false;
    }
    auto& trigger = level_.trigger_tiles[*unlock_tile_];
    const auto code = static_cast<std::uint8_t>(trigger & 0xff);
    if (code != 8 && code != 9) {
        return false;
    }
    auto state = trigger >> 8;
    if (state < 0 || (state & 0x100) != 0) {
        return false;
    }
    auto& keys = code == 9 ? gold_keys_ : silver_keys_;
    if (keys == 0) {
        return false;
    }
    --keys;
    const auto lock_id = static_cast<std::uint8_t>(state & 0xff);
    state |= 0x100;
    trigger = (state << 8) | code;
    refresh_linked_doors(lock_id);
    return true;
}

void GameplaySession::refresh_linked_doors(std::uint8_t lock_id) {
    std::uint8_t remaining = 0;
    for (const auto trigger : level_.trigger_tiles) {
        const auto code = static_cast<std::uint8_t>(trigger & 0xff);
        const auto state = trigger >> 8;
        if ((code != 6 && code != 8 && code != 9) || state < 0 ||
            static_cast<std::uint8_t>(state & 0xff) != lock_id ||
            (state & 0x100) != 0) {
            continue;
        }
        if (remaining < 15) {
            ++remaining;
        }
    }

    for (auto& trigger : level_.trigger_tiles) {
        if ((trigger & 0xff) != kDoorTrigger) {
            continue;
        }
        auto state = trigger >> 8;
        if (state < 0 ||
            static_cast<std::uint8_t>((state >> 8) & 0xff) != lock_id) {
            continue;
        }
        const auto old_remaining = static_cast<std::uint8_t>(state & 0x0f);
        auto phase = static_cast<std::int32_t>(state & 0xf0);
        if (remaining < old_remaining && phase == 0) {
            pending_events_.push_back(GameplayEvent::Working);
        }
        if (remaining == 0) {
            if (phase == 0) {
                phase = 0x10;
                set_linked_lock_animation(lock_id, true);
            }
        } else if (remaining > old_remaining && phase != 0) {
            phase = 0;
            set_linked_lock_animation(lock_id, false);
            pending_events_.push_back(GameplayEvent::DoorClose);
        }
        state = kRuntimeDoorState |
            (static_cast<std::int32_t>(lock_id) << 8) |
            phase |
            remaining;
        trigger = (state << 8) | kDoorTrigger;
    }
}

bool GameplaySession::step_linked_doors() {
    if (world_ticks_ % 3u != 0) {
        return false;
    }
    bool changed = false;
    for (auto& trigger : level_.trigger_tiles) {
        if ((trigger & 0xff) != kDoorTrigger) {
            continue;
        }
        auto state = trigger >> 8;
        const auto phase = state & 0xf0;
        if (phase != 0x10 && phase != 0x20) {
            continue;
        }
        const auto next_phase = phase + 0x10;
        state = (state & ~0xf0) | next_phase;
        trigger = (state << 8) | kDoorTrigger;
        if (next_phase == 0x30 && (state & kCombatDoorState) == 0) {
            set_linked_lock_animation(
                static_cast<std::uint8_t>((state >> 8) & 0xff),
                false);
        }
        changed = true;
    }
    return changed;
}

void GameplaySession::set_linked_lock_animation(
    std::uint8_t lock_id,
    bool active) {
    for (auto& trigger : level_.trigger_tiles) {
        const auto code = static_cast<std::uint8_t>(trigger & 0xff);
        if (code != 8 && code != 9) {
            continue;
        }
        auto state = trigger >> 8;
        if (state < 0 || static_cast<std::uint8_t>(state & 0xff) != lock_id) {
            continue;
        }
        state = active ? state | 0x200 : state & ~0x200;
        trigger = (state << 8) | code;
    }
}

void GameplaySession::close_door(std::uint16_t x, std::uint16_t y) {
    if (x >= level_.width || y >= level_.height) {
        return;
    }
    auto& trigger = level_.trigger_tiles[index(x, y)];
    if ((trigger & 0xff) == kDoorTrigger) {
        const auto state = trigger >> 8;
        if ((state & 0xf0) == 0) {
            return;
        }
        trigger = ((state & ~0xf0) << 8) | kDoorTrigger;
        if ((state & kRuntimeDoorState) != 0 &&
            (state & kCombatDoorState) == 0) {
            set_linked_lock_animation(
                static_cast<std::uint8_t>((state >> 8) & 0xff),
                false);
        }
        pending_events_.push_back(GameplayEvent::DoorClose);
    }
}

}  // namespace dr
