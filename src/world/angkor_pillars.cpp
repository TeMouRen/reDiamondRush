#include "world/level_detail.hpp"

#include <algorithm>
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
                angkor_level5_fire_line_ = AngkorLevel5State::initial_fire_rise + 1;
            }
        }
    }

    if (angkor_level5_pillar_animation_ != 2) {
        return changed;
    }

    if (angkor_level5_fire_animation_ == 2) {
        ++angkor_level5_fire_animation_tick_;
        // mm0.f[0] animation 2 switches to the loop on the last tick of frame 5.
        if (angkor_level5_fire_animation_tick_ >= 5 * 6 - 1) {
            angkor_level5_fire_animation_ = 0;
            angkor_level5_fire_animation_tick_ = 0;
        }
        return true;
    }

    constexpr int tile_size = detail::kTileSize;
    constexpr int classic_board_height = 10 * tile_size;
    constexpr int classic_focus_y = 108;
    const int level_height = level_.height * tile_size;
    angkor_level5_fire_animation_tick_ = (angkor_level5_fire_animation_tick_ + 1) % (8 * 3);
    if (!story_active_ && angkor_level5_fire_line_ < 1704) {
        // Keep the crest within the classic camera's bottom edge, independent of Wide View.
        const int max_camera_y = std::max(0, level_height - classic_board_height);
        const int camera_y = std::clamp(
            player_collision_pixel_y() - classic_focus_y, 0, max_camera_y);
        angkor_level5_fire_line_ = static_cast<std::uint16_t>(std::max(
            angkor_level5_fire_line_ + 1, level_height - camera_y - classic_board_height));
    }
    if (level_height - angkor_level5_fire_line_ <= player_y_ * tile_size + 18 &&
        player_x_ < AngkorLevel5State::fire_end_column) {
        static_cast<void>(apply_burn_damage(max_health_));
    }
    return true;
}

}  // namespace dr
