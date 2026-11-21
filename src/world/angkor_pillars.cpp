#include "world/level_session.hpp"

#include <utility>
#include <vector>

namespace dr {

bool GameplaySession::is_angkor_level5() const noexcept {
    return level_.world_index == 0 && level_.archive_level_index == 5;
}

void GameplaySession::clear_connected_trigger_group(
    std::size_t tile,
    std::uint8_t trigger_code) {
    if (tile >= level_.tile_count() ||
        (level_.trigger_tiles[tile] & 0xff) != trigger_code) {
        return;
    }

    // Java b(int,int,byte) recursively clears one orthogonally connected
    // foreground group. The explicit stack keeps the same visitation set
    // while preserving C++ bounds safety at the map edge.
    std::vector<std::size_t> pending{tile};
    while (!pending.empty()) {
        const auto current = pending.back();
        pending.pop_back();
        if (current >= level_.tile_count() ||
            (level_.trigger_tiles[current] & 0xff) != trigger_code) {
            continue;
        }
        level_.trigger_tiles[current] = -1;
        const auto x = static_cast<int>(current % level_.width);
        const auto y = static_cast<int>(current / level_.width);
        for (const auto [dx, dy] : {
                 std::pair<int, int>{-1, 0},
                 std::pair<int, int>{1, 0},
                 std::pair<int, int>{0, -1},
                 std::pair<int, int>{0, 1}}) {
            if (in_bounds(x + dx, y + dy)) {
                pending.push_back(index(
                    static_cast<std::uint16_t>(x + dx),
                    static_cast<std::uint16_t>(y + dy)));
            }
        }
    }
}

void GameplaySession::trigger_angkor_level5_line(std::size_t tile) {
    if (angkor_level5_stage_ >= 3) {
        return;
    }
    angkor_level5_flash_ticks_ = 120;
    ++angkor_level5_stage_;
    clear_connected_trigger_group(tile, 1);
}

bool GameplaySession::step_angkor_level5() {
    if (!is_angkor_level5()) {
        return false;
    }

    bool changed = false;
    if (angkor_level5_flash_ticks_ > 0) {
        --angkor_level5_flash_ticks_;
        changed = true;
        if (angkor_level5_flash_ticks_ == 10) {
            angkor_level5_flash_ticks_ = 60;
        }
    }

    const auto pressure_tile = in_bounds(18, 63)
        ? index(18, 63)
        : level_.tile_count();
    if (angkor_level5_stage_ == 0 && pressure_tile < level_.tile_count() &&
        level_.base_tiles[pressure_tile] == 0 &&
        object_motions_[pressure_tile].progress == 0) {
        // cGame.method_283() starts only after the boulder has arrived and
        // stopped on this exact cell. It is not a generic pressure switch.
        angkor_level5_flash_ticks_ = 120;
        angkor_level5_stage_ = 1;
        changed = true;
    }

    if (angkor_level5_stage_ != 3) {
        if (angkor_level5_pillar_animation_ != 0 ||
            angkor_level5_pillar_animation_tick_ != 0) {
            angkor_level5_pillar_animation_ = 0;
            angkor_level5_pillar_animation_tick_ = 0;
            changed = true;
        }
        return changed;
    }

    if (angkor_level5_pillar_animation_ == 0) {
        angkor_level5_pillar_animation_ = 1;
        angkor_level5_pillar_animation_tick_ = 1;
        changed = true;
    } else if (angkor_level5_pillar_animation_ == 1) {
        ++angkor_level5_pillar_animation_tick_;
        changed = true;
        // mm0.f[1] animation 1 has source durations 20,8,2,2,2,2,2.
        if (angkor_level5_pillar_animation_tick_ >= 38) {
            angkor_level5_pillar_animation_ = 2;
            angkor_level5_pillar_animation_tick_ = 0;
            if (player_y_ == level_.height - 4) {
                angkor_level5_fire_line_ = 817;
            }
        }
    }

    if (angkor_level5_pillar_animation_ != 2) {
        return changed;
    }

    if (angkor_level5_fire_animation_ == 2) {
        ++angkor_level5_fire_animation_tick_;
        changed = true;
        // mm0.f[0] animation 2 has two one-tick frames before the looping
        // wall animation becomes active.
        if (angkor_level5_fire_animation_tick_ >= 2) {
            angkor_level5_fire_animation_ = 0;
            angkor_level5_fire_animation_tick_ = 0;
        }
    } else if (angkor_level5_fire_line_ < 1704) {
        ++angkor_level5_fire_line_;
        changed = true;
        if (static_cast<int>(level_.height) * 24 - angkor_level5_fire_line_ <=
                static_cast<int>(player_y_) * 24 + 18 &&
            player_x_ < 17) {
            static_cast<void>(apply_burn_damage(max_health_));
        }
    }
    return changed;
}

}  // namespace dr
