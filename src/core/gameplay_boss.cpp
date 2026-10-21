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

bool GameplaySession::is_angkor_level5() const noexcept {
    return level_.world_index == 0 && level_.archive_level_index == 5;
}

bool GameplaySession::is_angkor_boss() const noexcept {
    // The map node at w0/l8 is the Angkor boss encounter. w0/l13 is the
    // original game's post-world transition and uses a different dispatcher.
    return level_.world_index == 0 && level_.archive_level_index == 8;
}

bool GameplaySession::boss_hits_player() const noexcept {
    if (!angkor_boss_.active || angkor_boss_.defeated ||
        !angkor_boss_.attack_active || angkor_boss_.attack_locked) {
        return false;
    }
    const auto boss_x = static_cast<int>(angkor_boss_.anchor_x / kTileSize);
    const auto player_y_pixels = static_cast<int>(player_y_) * kTileSize;
    const auto boss_top = angkor_boss_.anchor_y - 40;
    const auto boss_bottom = angkor_boss_.anchor_y + 256;
    return static_cast<int>(player_x_) >= boss_x &&
        static_cast<int>(player_x_) <= boss_x + 1 &&
        player_y_pixels > boss_top && player_y_pixels < boss_bottom;
}

bool GameplaySession::step_angkor_boss() {
    if (!is_angkor_boss() || !angkor_boss_.active ||
        angkor_boss_.defeated) {
        return false;
    }

    auto& boss = angkor_boss_;
    ++boss.phase_ticks;
    ++boss.animation_tick;
    if (boss.auxiliary_active) {
        ++boss.auxiliary_animation_tick;
    }
    boss.attack_active = false;
    const auto lane_x = static_cast<std::int32_t>(
        10 + boss.lane * (boss.lane > 0 ? 3 : 2));
    boss.anchor_x = lane_x * kTileSize;

    // cGame.method_278() restores the two field_334 placeholders before
    // running the phase switch. method_280() may temporarily replace them
    // with falling base-0 rocks; once those leave the source cell, the
    // placeholder is restored on the next dispatcher tick.
    for (const auto x : {12, 15}) {
        if (!in_bounds(x, 2)) {
            continue;
        }
        const auto tile = index(
            static_cast<std::uint16_t>(x),
            static_cast<std::uint16_t>(2));
        if (level_.base_tiles[tile] == kEmpty) {
            level_.base_tiles[tile] = 31;
            level_.state_tiles[tile] = -1;
            object_motions_[tile] = {};
            object_activity_ticks_[tile] = 0;
        }
    }

    const auto clear_boss_objects = [this, lane_x](int min_y, int max_y) {
        bool changed = false;
        for (int x = lane_x; x <= lane_x + 1; ++x) {
            for (int y = min_y; y <= max_y; ++y) {
                if (!in_bounds(x, y)) {
                    continue;
                }
                const auto tile = index(
                    static_cast<std::uint16_t>(x),
                    static_cast<std::uint16_t>(y));
                if (level_.base_tiles[tile] != 0) {
                    continue;
                }
                // This is cGame.method_273()/method_235(): the boss clears
                // the two-cell shaft and emits the normal break feedback.
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                object_motions_[tile] = {};
                object_activity_ticks_[tile] = kObjectActivityWakeTicks;
                pending_events_.push_back(GameplayEvent::Break);
                changed = true;
            }
        }
        return changed;
    };

    const auto set_boss_marker = [this](int x, int y, std::uint8_t base) {
        if (!in_bounds(x, y)) {
            return;
        }
        const auto tile = index(
            static_cast<std::uint16_t>(x),
            static_cast<std::uint16_t>(y));
        level_.base_tiles[tile] = base;
        level_.state_tiles[tile] = -1;
        object_motions_[tile] = {};
        object_activity_ticks_[tile] = 0;
    };

    const auto clear_boss_marker = [this](int x, int y) {
        if (!in_bounds(x, y)) {
            return;
        }
        const auto tile = index(
            static_cast<std::uint16_t>(x),
            static_cast<std::uint16_t>(y));
        level_.base_tiles[tile] = kEmpty;
        level_.state_tiles[tile] = -1;
        object_motions_[tile] = {};
        object_activity_ticks_[tile] = 0;
    };

    const auto spawn_boss_rocks = [this] {
        // cGame.method_280(): the two fixed rock shafts are re-seeded only
        // when their landing cells are empty. The original writes base 0 at
        // (12,2)/(15,2), then wakes the normal falling-object scan.
        for (const auto x : {12, 15}) {
            if (!in_bounds(x, 5) || !in_bounds(x, 2)) {
                continue;
            }
            const auto landing = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(5));
            if (level_.base_tiles[landing] != kEmpty) {
                continue;
            }
            const auto source = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(2));
            level_.base_tiles[source] = 0;
            level_.state_tiles[source] = -1;
            object_motions_[source] = {};
            object_activity_ticks_[source] = kObjectActivityWakeTicks;
            wake_object_physics_near(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(2));
        }
    };

    auto set_animation = [&boss](std::uint8_t animation) {
        boss.animation = animation;
        boss.animation_tick = 0;
    };

    bool changed = false;
    switch (boss.phase) {
    case 0:
        // cGame.method_278(): the snake stays above the arena until the hero
        // reaches the right-hand approach cell.
        if (player_x_ >= 10) {
            boss.phase = 6;
            boss.phase_ticks = 0;
        }
        break;
    case 6:
        if (boss.phase_ticks > 10) {
            boss.phase = 1;
            boss.phase_ticks = 0;
            set_animation(2);
        }
        break;
    case 1:
        if (boss.phase_ticks > 40) {
            boss.phase = 2;
            boss.phase_ticks = 0;
        } else if (boss.phase_ticks > 20) {
            changed = clear_boss_objects(7, 8) || changed;
            set_boss_marker(lane_x, 8, 50);
        }
        break;
    case 2:
        {
            const auto objects_cleared = clear_boss_objects(7, 8);
            changed = objects_cleared || changed;
            if (objects_cleared && boss.health > 0) {
                --boss.health;
                boss.damage_phase = 2;
                boss.phase = 3;
                boss.phase_ticks = 0;
                clear_boss_marker(lane_x, 8);
                set_animation(3);
                pending_events_.push_back(GameplayEvent::EnemyHurt);
            }
            if (boss.phase_ticks > 15 && boss.animation != 6) {
                set_animation(6);
            }
            if (boss.phase_ticks > 30) {
                boss.phase = 4;
                boss.phase_ticks = 0;
                clear_boss_marker(lane_x, 8);
                set_animation(0);
            }
        }
        break;
    case 3:
        if (boss.phase_ticks > 40) {
            if (boss.health == 0) {
                boss.phase = 7;
                boss.phase_ticks = 0;
            } else if (boss.damage_phase == 10) {
                boss.phase = 9;
                boss.phase_ticks = 0;
            } else if (boss.damage_phase == 2 || boss.damage_phase == 1) {
                boss.phase = 4;
                boss.phase_ticks = 0;
                set_animation(2);
            }
        }
        break;
    case 4:
        boss.attack_active = true;
        changed = clear_boss_objects(
            std::clamp(static_cast<int>((boss.anchor_y - 40) / kTileSize), 0, 10),
            10) || changed;
        if (boss_hits_player()) {
            static_cast<void>(apply_damage(
                1,
                player_x_ == static_cast<std::uint16_t>(lane_x) ? 4 : 2));
        }
        if (boss.phase_ticks >= (boss.health <= 1 ? 5 : 10)) {
            boss.phase = 5;
            boss.phase_ticks = 0;
            set_animation(4);
        }
        break;
    case 5:
        boss.attack_active = true;
        if (boss_hits_player()) {
            static_cast<void>(apply_damage(
                1,
                player_x_ == static_cast<std::uint16_t>(lane_x) ? 4 : 2));
        }
        // b0.f animation 4 is the 256-pixel vertical strike. In the source,
        // method_278() changes phase as soon as method_275() reaches the
        // player's vertical band; its first frame already spans that band.
        if (boss.phase_ticks >= 1) {
            spawn_boss_rocks();
            set_boss_marker(lane_x, 4, 50);
            boss.attack_locked = false;
            boss.phase = 10;
            boss.attack_ticks = 0;
            boss.damage_phase = 10;
            set_animation(8);
        }
        break;
    case 7:
        clear_boss_marker(lane_x, 4);
        // method_184() draws gen0.f[3] animation 1 independently of the
        // b0.f Boss animation. method_278() plays Mine at ticks 1 and 17.
        if ((boss.phase_ticks & 111) == 1) {
            pending_events_.push_back(GameplayEvent::Mine);
        }
        if (boss.phase_ticks > 80) {
            boss.phase = 8;
            // cGame.method_327() completes the Boss encounter's group only
            // after the 80-tick death phase. w0/l8 uses combat group zero;
            // set_combat_gate_targets() starts the linked door animations.
            const auto event_count_before_open = pending_events_.size();
            set_combat_gate_targets(0, true);
            if (pending_events_.size() == event_count_before_open) {
                // The JAR plays Working even when the linked target is
                // already visually open.
                pending_events_.push_back(GameplayEvent::Working);
            }
            combat_gate_remaining_[0] = 0;
            if (active_combat_gate_ == 0) {
                active_combat_gate_ = -1;
            }
            boss.defeated = true;
            boss.active = false;
        }
        break;
    case 8:
        break;
    case 9:
        boss.phase_ticks -= 2;
        boss.attack_active = true;
        if (boss_hits_player()) {
            static_cast<void>(apply_damage(
                1,
                player_x_ == static_cast<std::uint16_t>(lane_x) ? 4 : 2));
        }
        // method_278() tests method_275() against the bottom of the arena;
        // with b0.f's 256-pixel strike frames this is reached at the first
        // few negative field_181 values, not after a positive timer.
        if (boss.phase_ticks <= -5) {
            boss.phase = 6;
            boss.phase_ticks = 0;
            const auto relative_x = static_cast<int>(player_x_) - 10;
            auto next_lane = relative_x / 3;
            if (relative_x == next_lane * 3 + 2) {
                next_lane += static_cast<int>((world_ticks_ % 50u) / 25u);
            }
            boss.lane = static_cast<std::uint8_t>(
                std::clamp(next_lane, 0, 2));
        }
        break;
    case 10:
        // method_278() increments field_181 at entry and decrements it again
        // in this case, keeping the vertical strike at a fixed height while
        // field_132 advances the attack animation.
        --boss.phase_ticks;
        boss.attack_active = true;
        if (boss_hits_player()) {
            static_cast<void>(apply_damage(
                1,
                player_x_ == static_cast<std::uint16_t>(lane_x) ? 4 : 2));
        }
        ++boss.attack_ticks;
        if (boss.attack_ticks == 28) {
            set_animation(7);
        }
        if (boss.attack_ticks >= 50) {
            boss.phase = 11;
            boss.attack_ticks = 0;
            boss.auxiliary_active = true;
            boss.auxiliary_animation = 2;
            boss.auxiliary_animation_tick = 0;
            set_animation(8);
        }
        break;
    case 11:
        --boss.phase_ticks;
        ++boss.attack_ticks;
        boss.attack_active = true;
        if (!boss.attack_locked && player_y_ == 4 &&
            static_cast<int>(player_x_) >= lane_x - 3 &&
            static_cast<int>(player_x_) <= lane_x + 4) {
            static_cast<void>(apply_damage(
                1,
                player_x_ == static_cast<std::uint16_t>(lane_x) ? 4 : 2));
            boss.attack_locked = true;
        }
        if (boss.attack_ticks >= 12) {
            clear_boss_marker(lane_x, 4);
            boss.phase = 9;
            boss.attack_ticks = 0;
            boss.attack_locked = false;
            boss.auxiliary_active = false;
            boss.attack_active = false;
        }
        break;
    case 12:
    default:
        break;
    }

    // method_186's b0.f anchor. These values deliberately use the original
    // 24-pixel arena coordinates rather than a renderer-only approximation.
    switch (boss.phase) {
    case 1:
        boss.anchor_y = 256 - boss.phase_ticks;
        break;
    case 2:
    case 3:
    case 7:
        boss.anchor_y = 216;
        break;
    case 4:
        boss.anchor_y = 256 - 40 + (boss.phase_ticks * 2 << 1);
        break;
    case 5:
        boss.anchor_y = 256 - 15;
        break;
    case 9:
    case 10:
    case 11:
        boss.anchor_y = 256 - 15 - boss.phase_ticks * 18;
        break;
    default:
        boss.anchor_y = 256 - (-1000);
        break;
    }
    return changed || boss.attack_active || boss.phase_ticks != 0 ||
        boss.auxiliary_active;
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
