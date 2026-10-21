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

void GameplaySession::normalize_loaded_level() {
    const auto preserve_archive_chest_style =
        (level_.world_index == 0 && level_.archive_level_index == 8) ||
        (level_.world_index == 1 && level_.archive_level_index == 9) ||
        (level_.world_index == 2 && level_.archive_level_index == 10);

    for (std::size_t tile = 0; tile < level_.tile_count(); ++tile) {
        auto& base = level_.base_tiles[tile];
        auto& state = level_.state_tiles[tile];
        auto& trigger = level_.trigger_tiles[tile];
        if (trigger != -1) {
            const auto code = trigger & 0xff;
            switch (code) {
            case 0:
            case 1:
            case 2:
            case 4:
            case 6:
            case 17:
            case 19:
            case 26:
            case 30:
            case 31:
                trigger = state * 256 | code;
                break;
            case 7:
            case 8:
            case 9:
                if ((trigger >> 8) == 0) {
                    trigger = state * 256 | code;
                }
                break;
            case 3:
                if (state > 0) {
                    trigger = (state + 1) * 256 | code;
                }
                break;
            case 5:
            case 14:
            case 20:
            case 21:
            case 22:
            case 23:
            case 24:
            case 25:
            case 28:
            case 33:
            case 34:
            case 35:
            case 37:
                break;
            default:
                if (code < 80) {
                    trigger = -1;
                }
                break;
            }

            if (code == 14 || code == 33) {
                // cGame.method_296() first uses the blue chest marker for
                // ordinary levels, then recolors reward-bearing chests red.
                // Treasure levels retain their archive marker until the
                // reward-specific override below.
                auto chest_code = preserve_archive_chest_style ? code : 33;
                switch (base) {
                case 4:  // Gold key
                case 6:  // Extra life
                case 24:
                case 26:
                case 27:
                case 40:
                case 42:
                    chest_code = 14;
                    break;
                default:
                    break;
                }
                trigger = (trigger & ~0xff) | chest_code;
            }
        }
        switch (base) {
        case 0:
        case 1:
        case 2:
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 10:
        case 18:
        case 30:
        case 37:
        case 44:
        case 45:
        case 46:
        case 47:
        case 54:
            state = 0;
            break;
        case 36:
            state = state == 1 ? 1 : 0;
            break;
        case 11:
            state = state == 1 ? 16 : 0;
            break;
        case 16: {
            const auto y = static_cast<std::uint16_t>(tile / level_.width);
            if (y > 0 &&
                (y + 1 >= level_.height ||
                 level_.base_tiles[tile + level_.width] != 16)) {
                const auto upper = tile - level_.width;
                level_.base_tiles[upper] = 16;
                level_.state_tiles[upper] = state;
            }
            break;
        }
        case 12:
            diamond_gate_tile_ = tile;
            diamond_gate_remaining_ = state > 0
                ? static_cast<std::size_t>(state)
                : 0;
            base = kEmpty;
            break;
        case 14:
            // cGame.method_296() converts the archive-facing marker into the
            // runtime orientation bit used by method_336()/method_201().
            state = state == 4 ? 8 : 0;
            break;
        case 28:
            if (state > 10) {
                state = (state / 11) | 8;
            }
            break;
        case 34:
            base = kEmpty;
            level_.trigger_tiles[tile] = 15;
            break;
        case 35:
            trigger = -1;
            break;
        case 40:
        case 42:
        case 9:
        case 48:
        case 49:
            break;
        case 38:
            // cGame.method_296(): water sources keep base 38 for the
            // initialization pass but always expose cached foreground code
            // 27 (gen0.f[6]) before method_370() starts field_500.
            trigger = 27;
            break;
        case 43:
            // cGame.method_296(): preserve the encoded direction/target
            // byte, clear the two transient target flags and mark the
            // palette-1 creature as hammer-active.
            state = (state & ~0x18000) | 0x10000;
            break;
        case 41:
            if (state <= 0) {
                state = 1;
            }
            break;
        default:
            if (base < 80 && base != 16 && base != 19 && base != 22 &&
                base != 23 && base != 24 && base != 26 && base != 27 &&
                base != 31 && base != 33 && base != 38 && base != 51 &&
                base != 52 && base != 53 && base != kEntrance) {
                base = kEmpty;
            }
            break;
        }
    }
}


void GameplaySession::rebuild_linked_door_states() {
    std::array<std::uint8_t, 256> lock_counts{};
    for (const auto trigger : level_.trigger_tiles) {
        const auto code = static_cast<std::uint8_t>(trigger & 0xff);
        const auto state = trigger >> 8;
        if ((code != 6 && code != 8 && code != 9) ||
            state < 0 || (state & 0x100) != 0) {
            continue;
        }
        auto& count = lock_counts[static_cast<std::uint8_t>(state & 0xff)];
        if (count < 15) {
            ++count;
        }
    }
    for (auto& trigger : level_.trigger_tiles) {
        if ((trigger & 0xff) != kDoorTrigger) {
            continue;
        }
        const auto raw_id = trigger >> 8;
        if (raw_id < 0) {
            continue;
        }
        if ((raw_id & (kRuntimeDoorState | kCombatDoorState)) != 0) {
            continue;
        }
        const auto lock_id = static_cast<std::uint8_t>(raw_id & 0xff);
        const auto count = lock_counts[lock_id];
        if (count == 0) {
            continue;
        }
        const auto state = kRuntimeDoorState |
            (static_cast<std::int32_t>(lock_id) << 8) | count;
        trigger = (state << 8) | kDoorTrigger;
    }
}

}  // namespace dr
