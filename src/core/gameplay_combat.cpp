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

void GameplaySession::initialize_combat_gates() {
    combat_gate_remaining_.fill(0);
    combat_gate_message_text_by_group_.fill(57);
    for (auto& targets : combat_gate_door_targets_) {
        targets.clear();
    }
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto marker = index(x, y);
            auto& trigger = level_.trigger_tiles[marker];
            if ((trigger & 0xff) != 17) {
                continue;
            }
            const auto group_state = trigger >> 8;
            if (group_state < 0 || group_state > 255) {
                continue;
            }
            const auto group = static_cast<std::uint8_t>(group_state);
            const auto target = index(x, static_cast<std::uint16_t>(y - 1));
            const auto base = level_.base_tiles[target];
            if (base == 19 || base == 36 || base == 43 || base == 45 ||
                base == 46 || base == 49) {
                if (combat_gate_remaining_[group] < 255) {
                    ++combat_gate_remaining_[group];
                }
                auto& message = combat_gate_message_text_by_group_[group];
                if (base != 36) {
                    message = combat_gate_enemy_message(level_);
                } else if (message == 57) {
                    message = 58;
                }
                trigger = -1;
                continue;
            }

            auto& target_trigger = level_.trigger_tiles[target];
            const auto target_code = static_cast<std::uint8_t>(target_trigger & 0xff);
            if (target_code == kDoorTrigger) {
                auto& targets = combat_gate_door_targets_[group];
                if (std::find(targets.begin(), targets.end(), target) == targets.end()) {
                    targets.push_back(target);
                }
                const auto raw_state = target_trigger >> 8;
                bool has_matching_key_lock = false;
                if (raw_state >= 0) {
                    for (const auto lock_trigger : level_.trigger_tiles) {
                        const auto lock_code = static_cast<std::uint8_t>(
                            lock_trigger & 0xff);
                        const auto lock_state = lock_trigger >> 8;
                        if ((lock_code == 8 || lock_code == 9) &&
                            lock_state >= 0 &&
                            static_cast<std::uint8_t>(lock_state & 0xff) ==
                                static_cast<std::uint8_t>(raw_state & 0xff) &&
                            (lock_state & 0x100) == 0) {
                            has_matching_key_lock = true;
                            break;
                        }
                    }
                }
                // A combat marker can point at a door that is also linked to
                // a key lock. Preserve the key door state; overwriting it
                // would make the key requirement disappear.
                if (!has_matching_key_lock) {
                    const auto state = kRuntimeDoorState | kCombatDoorState |
                        (static_cast<std::int32_t>(group) << 8) | 0x30;
                    target_trigger = (state << 8) | kDoorTrigger;
                }
            } else if ((target_code == 14 || target_code == 33) &&
                       (target_trigger >> 8) == 0) {
                target_trigger = (0xff << 8) | target_code;
            }
        }
    }
}

void GameplaySession::activate_combat_gate(std::size_t tile) {
    auto& trigger = level_.trigger_tiles[tile];
    const auto group_state = trigger >> 8;

    // field_233 stores the remaining interpolation vector from the committed
    // destination back toward the source tile. Therefore a rightward move
    // closes x - 1 and a leftward move closes x + 1 in method_319().
    // Vertical entry still attempts the current tile because only directionX
    // participates in the source call.
    int entrance_dx = 0;
    if (player_motion_direction_ == MoveDirection::Left) {
        entrance_dx = 1;
    } else if (player_motion_direction_ == MoveDirection::Right) {
        entrance_dx = -1;
    }
    const auto entrance_x = static_cast<int>(player_x_) + entrance_dx;
    if (in_bounds(entrance_x, player_y_)) {
        close_door(
            static_cast<std::uint16_t>(entrance_x),
            player_y_);
    }

    if (group_state < 0 || group_state > 255) {
        trigger = -1;
        return;
    }

    const auto group = static_cast<std::uint8_t>(group_state);
    active_combat_gate_ = group;
    combat_gate_message_text_ = combat_gate_message_text_by_group_[group];
    combat_gate_message_ticks_ = 0;
    // i.aO() calls t(1), then i.n(group) calls t(1) again.
    pending_events_.push_back(GameplayEvent::Riddle);
    pending_events_.push_back(GameplayEvent::Riddle);

    combat_gate_cutscene_target_x_ = -1;
    combat_gate_cutscene_target_y_ = -1;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            const auto marker = index(x, y);
            const auto marker_trigger = level_.trigger_tiles[marker];
            if ((marker_trigger & 0xff) != 17 ||
                (marker_trigger >> 8) != group) {
                continue;
            }

            int target_y = -1;
            if (level_.base_tiles[marker] == 18) {
                target_y = y;
            } else {
                const auto above_y = static_cast<std::uint16_t>(y - 1);
                const auto target_trigger = level_.trigger_tiles[index(x, above_y)];
                const auto code = static_cast<std::uint8_t>(target_trigger & 0xff);
                const auto phase = (target_trigger >> 8) & 0xf0;
                if ((code == kDoorTrigger && phase != 0) ||
                    code == 14 || code == 33) {
                    target_y = above_y;
                }
            }
            if (target_y >= 0) {
                // i.n(int) keeps the last matching marker in scan order.
                combat_gate_cutscene_target_x_ = static_cast<std::int16_t>(x);
                combat_gate_cutscene_target_y_ = static_cast<std::int16_t>(target_y);
            }
        }
    }

    combat_camera_focus_x_ = static_cast<std::int32_t>(player_x_) * kTileSize;
    combat_camera_focus_y_ = static_cast<std::int32_t>(player_y_) * kTileSize;
    combat_camera_target_x_ = combat_camera_focus_x_;
    combat_camera_target_y_ = combat_camera_focus_y_;
    combat_gate_cutscene_phase_ = 1;
    combat_gate_cutscene_delay_ = 0;
    if (combat_gate_cutscene_target_x_ >= 0 && combat_gate_cutscene_target_y_ >= 0) {
        combat_camera_target_x_ =
            static_cast<std::int32_t>(combat_gate_cutscene_target_x_) * kTileSize;
        combat_camera_target_y_ =
            static_cast<std::int32_t>(combat_gate_cutscene_target_y_) * kTileSize;
    }

    trigger = -1;
}

MoveResult GameplaySession::step_combat_gate_cutscene() {
    const auto move_toward = [](std::int32_t& value,
                                std::int32_t target,
                                std::int32_t speed) {
        if (value < target) {
            value = std::min(value + speed, target);
        } else if (value > target) {
            value = std::max(value - speed, target);
        }
    };

    switch (combat_gate_cutscene_phase_) {
    case 1:
        move_toward(combat_camera_focus_x_, combat_camera_target_x_, 8);
        move_toward(combat_camera_focus_y_, combat_camera_target_y_, 8);
        if (combat_camera_focus_x_ == combat_camera_target_x_ &&
            combat_camera_focus_y_ == combat_camera_target_y_) {
            combat_gate_cutscene_phase_ = 2;
            combat_gate_cutscene_delay_ = 40;
        }
        break;
    case 2:
        if (combat_gate_cutscene_delay_ > 0) {
            --combat_gate_cutscene_delay_;
        }
        if (combat_gate_cutscene_delay_ == 30 &&
            combat_gate_cutscene_target_x_ >= 0 &&
            combat_gate_cutscene_target_y_ >= 0) {
            close_door(
                static_cast<std::uint16_t>(combat_gate_cutscene_target_x_),
                static_cast<std::uint16_t>(combat_gate_cutscene_target_y_));
        }
        if (combat_gate_cutscene_delay_ == 0) {
            combat_gate_cutscene_phase_ = 3;
            combat_camera_target_x_ = static_cast<std::int32_t>(player_x_) * kTileSize;
            combat_camera_target_y_ = static_cast<std::int32_t>(player_y_) * kTileSize;
            combat_gate_message_ticks_ = 80;
        }
        break;
    case 3:
        move_toward(combat_camera_focus_x_, combat_camera_target_x_, 5);
        move_toward(combat_camera_focus_y_, combat_camera_target_y_, 5);
        if (combat_camera_focus_x_ == combat_camera_target_x_ &&
            combat_camera_focus_y_ == combat_camera_target_y_) {
            combat_gate_cutscene_phase_ = 4;
            combat_gate_cutscene_delay_ = 20;
        }
        break;
    case 4:
        if (combat_gate_cutscene_delay_ > 0) {
            --combat_gate_cutscene_delay_;
        }
        if (combat_gate_cutscene_delay_ == 0) {
            combat_gate_cutscene_phase_ = 0;
            combat_gate_cutscene_target_x_ = -1;
            combat_gate_cutscene_target_y_ = -1;
        }
        break;
    default:
        combat_gate_cutscene_phase_ = 0;
        break;
    }
    return MoveResult::Moved;
}

void GameplaySession::set_combat_gate_targets(std::uint8_t group, bool open) {
    bool opened_target = false;
    const auto open_door = [&](std::size_t target) {
        if (target >= level_.trigger_tiles.size() ||
            (level_.trigger_tiles[target] & 0xff) != kDoorTrigger) {
            return;
        }
        auto state = level_.trigger_tiles[target] >> 8;
        // Mixed key/combat doors retain the key-lock count in the low nibble.
        // The combat clear may open the door only after every key lock is also
        // unlocked.
        if ((state & 0x0f) != 0 || (state & 0xf0) != 0) {
            return;
        }
        state = (state & ~0xf0) | 0x10;
        level_.trigger_tiles[target] = (state << 8) | kDoorTrigger;
        opened_target = true;
    };
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto marker = index(x, y);
            const auto marker_trigger = level_.trigger_tiles[marker];
            if ((marker_trigger & 0xff) != 17 ||
                (marker_trigger >> 8) != group) {
                continue;
            }
            const auto target = index(x, static_cast<std::uint16_t>(y - 1));
            auto& target_trigger = level_.trigger_tiles[target];
            const auto code = static_cast<std::uint8_t>(target_trigger & 0xff);
            if (code == kDoorTrigger) {
                if (!open) {
                    close_door(x, static_cast<std::uint16_t>(y - 1));
                    continue;
                }
                open_door(target);
            } else if (code == 14 || code == 33) {
                // A gate only changes closed chests. An already opened chest
                // (including one restored from the save) keeps its frame.
                if (open ? chest_is_locked(target_trigger) : (target_trigger >> 8) == 0) {
                    target_trigger = open ? code : (0xff << 8) | code;
                    opened_target = opened_target || open;
                }
            }
        }
    }
    if (open) {
        for (const auto target : combat_gate_door_targets_[group]) {
            open_door(target);
        }
    }
    if (opened_target) {
        pending_events_.push_back(GameplayEvent::Working);
    }
}

bool GameplaySession::living_boss_locks_combat_gate() const noexcept {
    // Tibet advances the gate as it enters phase 15, before clearing active.
    return (angkor_boss_.active && angkor_boss_.health > 0) ||
        (bavaria_boss_.active && bavaria_boss_.health > 0) ||
        (tibet_boss_.active && tibet_boss_.phase != 15 && tibet_boss_.health > 0);
}

void GameplaySession::advance_combat_gate() {
    // A living boss keeps the encounter group locked when ordinary enemies die.
    if (living_boss_locks_combat_gate()) {
        return;
    }
    if (active_combat_gate_ < 0 || active_combat_gate_ > 255) {
        return;
    }
    auto& remaining = combat_gate_remaining_[
        static_cast<std::uint8_t>(active_combat_gate_)];
    if (remaining == 0) {
        return;
    }
    --remaining;
    if (remaining == 0) {
        const auto completed_group = static_cast<std::uint8_t>(active_combat_gate_);
        set_combat_gate_targets(completed_group, true);
        active_combat_gate_ = -1;
    }
}

}  // namespace dr
