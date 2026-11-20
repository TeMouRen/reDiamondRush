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

bool GameplaySession::is_angkor_rock_chute(int x, int y) const noexcept {
    return angkor_boss_.active && y == 2 && (x == 12 || x == 15);
}

bool GameplaySession::is_bavaria_boss() const noexcept {
    return level_.world_index == 1 && level_.archive_level_index == 9;
}

void GameplaySession::reset_bavaria_boss() {
    // i.yVoid()/cGame.method_129() also runs on checkpoint restore. It does
    // not reset the sprite cursor, attack latch/offset, or death timer.
    bavaria_boss_.active = true;
    bavaria_boss_.phase = 13;
    bavaria_boss_.health = 4;
    bavaria_boss_.anchor_x = 408;
    bavaria_boss_.waking = false;
}

bool GameplaySession::step_bavaria_boss() {
    if (!bavaria_boss_.active) {
        return false;
    }
    auto& boss = bavaria_boss_;
    const auto animation_frames = [&]() -> const std::vector<std::uint8_t>* {
        if (boss.animation >= bavaria_animation_durations_.size()) {
            return nullptr;
        }
        return &bavaria_animation_durations_[boss.animation];
    };
    const auto animation_ended = [&]() {
        const auto* frames = animation_frames();
        if (!frames || frames->empty() ||
            boss.animation_frame + 1u != frames->size()) {
            return false;
        }
        const auto duration = (*frames)[boss.animation_frame];
        return duration == 0 || boss.animation_time == duration - 1;
    };
    const auto tick_animation = [&]() {
        const auto* frames = animation_frames();
        if (!frames || boss.animation_frame >= frames->size()) {
            return;
        }
        const auto duration = (*frames)[boss.animation_frame];
        if (duration == 0) {
            return;
        }
        if (++boss.animation_time < duration) {
            return;
        }
        boss.animation_time = 0;
        if (++boss.animation_frame >= frames->size()) {
            boss.animation_frame = 0;
        }
    };
    const auto set_animation = [&](int animation) {
        // ASpriteInstance.SetAnim does nothing when the id is unchanged.
        if (boss.animation != animation) {
            boss.animation = static_cast<std::uint8_t>(animation);
            boss.animation_frame = 0;
            boss.animation_time = 0;
        }
    };

    if (boss.shake_ticks > 0) {
        --boss.shake_ticks;
    }
    if (boss.phase == 12) {
        if (boss.phase_ticks++ > 100) {
            boss.phase = 15;
            // jVoid(11,11) marks the arena's enemy/group placeholder, then
            // alVoid() decrements the current encounter's remaining count.
            if (in_bounds(11, 11)) {
                auto& trigger = level_.trigger_tiles[index(11, 11)];
                trigger = (trigger & 0x0fffffff) | 0x10000000;
            }
            advance_combat_gate();
        } else {
            pending_events_.push_back(GameplayEvent::Mine);
        }
        tick_animation();
        return true;
    }
    if (boss.phase == -1) {
        if (static_cast<int>(player_x_) * kTileSize >= 360) {
            boss.phase = 10;
            set_animation(10);
            return true;
        }
        return false;
    }
    if (boss.phase == 15) {
        return false;
    }

    int next_animation = -1;
    const auto hero_center = static_cast<int>(player_x_) * kTileSize + 12;
    const auto hero_y = static_cast<int>(player_y_) * kTileSize;
    // Java intentionally caches this before the speed-dependent substeps.
    const auto boss_center = boss.anchor_x + 24;
    if (boss.phase == 13) {
        next_animation = 13;
        if (hero_center > boss_center) {
            boss.waking = true;
        }
    }
    auto substeps = boss.health > 0 && world_ticks_ % boss.health == 0 ? 2 : 1;
    if ((boss.phase == 6 || boss.phase == 7) && (world_ticks_ & 11u) == 0) {
        substeps = 2;
    }
    if (!boss.attack_pending && (boss.phase == 0 || boss.phase == 1)) {
        boss.attack_offset = boss.phase == 0 ? -36 : 36;
        if (hero_y < 504 &&
            (hero_center == boss_center + boss.attack_offset ||
             world_ticks_ % 76 == 0)) {
            boss.attack_pending = true;
        }
    }

    while (substeps-- > 0) {
        bool attack_hits = false;
        switch (boss.phase) {
        case 0:
            if (hero_y >= 504 && boss_center > 360) {
                if (hero_center < boss_center) {
                    boss.phase = 6;
                    next_animation = 6;
                } else {
                    --boss.anchor_x;
                }
            } else if (boss.attack_pending) {
                boss.phase = 2;
                next_animation = 2;
            } else if (boss_center <= 360) {
                boss.phase = 1;
                next_animation = 1;
            } else {
                --boss.anchor_x;
            }
            break;
        case 1:
            if (hero_y >= 504 && boss_center < 504) {
                if (hero_center < boss_center) {
                    ++boss.anchor_x;
                } else {
                    boss.phase = 7;
                    next_animation = 7;
                }
            } else if (boss.attack_pending) {
                boss.phase = 3;
                next_animation = 3;
            } else if (boss_center >= 504) {
                boss.phase = 0;
                next_animation = 0;
            } else {
                ++boss.anchor_x;
            }
            break;
        case 2:
        case 3:
            if (boss.animation_frame == 5 && boss.animation_time == 0) {
                boss.shake_ticks = 30;
            }
            if (animation_ended()) {
                boss.phase = boss.phase == 2 ? 10 : 11;
                next_animation = boss.phase;
                boss.attack_pending = false;
                boss.attack_offset = 0;
            }
            attack_hits = boss.animation_frame >= 7 && hero_y < 504 &&
                hero_center == boss_center + boss.attack_offset;
            break;
        case 4:
        case 5:
            if (animation_ended()) {
                boss.phase = boss.phase == 4 ? 0 : 1;
                next_animation = boss.phase;
            }
            boss.attack_pending = false;
            boss.attack_offset = 0;
            break;
        case 6:
            if (hero_y >= 504) {
                if (hero_center >= boss_center - 48) {
                    boss.phase = 8;
                    next_animation = 8;
                } else {
                    boss.anchor_x -= 2;
                }
            } else if (boss_center >= 360) {
                boss.phase = 0;
                next_animation = 0;
            }
            break;
        case 7:
            if (hero_y >= 504) {
                if (hero_center <= boss_center + 48) {
                    boss.phase = 9;
                    next_animation = 9;
                } else {
                    boss.anchor_x += 2;
                }
            } else if (boss_center <= 504) {
                boss.phase = 1;
                next_animation = 1;
            }
            break;
        case 8:
            if (animation_ended()) {
                boss.phase = 10;
                next_animation = 10;
            }
            attack_hits = boss.animation_frame >= 4 && hero_y >= 504 &&
                hero_center >= boss_center - 48 && hero_center <= boss_center;
            break;
        case 9:
            if (animation_ended()) {
                boss.phase = 11;
                next_animation = 11;
            }
            attack_hits = boss.animation_frame >= 4 && hero_y >= 504 &&
                hero_center >= boss_center && hero_center <= boss_center + 48;
            break;
        case 10:
        case 11:
            if (hero_center > boss_center && boss_center < 504) {
                boss.phase = 1;
                next_animation = 1;
            } else if (hero_center < boss_center && boss_center > 360) {
                boss.phase = 0;
                next_animation = 0;
            }
            boss.attack_pending = false;
            boss.attack_offset = 0;
            break;
        case 13:
            if (animation_ended()) {
                boss.phase = 0;
                next_animation = 0;
                boss.waking = false;
            } else if (boss.waking) {
                tick_animation();
            }
            break;
        default:
            break;
        }
        if (attack_hits) {
            static_cast<void>(apply_damage(1));
        }
        // Both Java references use exactly this single left-edge point.
        // Do not widen it into a symmetric body box.
        if (hero_y >= 504 && hero_center == boss_center - 24) {
            static_cast<void>(apply_damage(
                1, opposite_direction(direction_code(player_motion_direction_))));
        }
    }

    if ((boss.phase == 8 || boss.phase == 9) && boss.animation_frame == 5) {
        // acVoid()/method_280() checks the landing cells, overwrites each
        // source, and wakes its 3x3 region without clearing the state word.
        boss.shake_ticks = 30;
        for (const auto x : {16, 19}) {
            if (in_bounds(x, 18) && in_bounds(x, 16)) {
                const auto tile_x = static_cast<std::uint16_t>(x);
                if (level_.base_tiles[index(tile_x, 18)] == kEmpty) {
                    level_.base_tiles[index(tile_x, 16)] = 0;
                    wake_object_physics_near(tile_x, 16);
                }
            }
        }
    }
    if (boss.phase != 6 && boss.phase != 7) {
        for (int y = 21; y < 23; ++y) {
            for (int x = boss_center / kTileSize - 1;
                 x < boss_center / kTileSize + 2; ++x) {
                if (!in_bounds(x, y)) {
                    continue;
                }
                const auto tile = index(
                    static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
                if (level_.base_tiles[tile] != 0) {
                    continue;
                }
                if ((level_.state_tiles[tile] & 7) == 3 && boss.phase != 13) {
                    --boss.health;
                    switch (boss.phase) {
                    case 0: case 2: case 4: case 8: case 10:
                        boss.phase = 4;
                        next_animation = 4;
                        break;
                    case 1: case 3: case 5: case 9: case 11:
                        boss.phase = 5;
                        next_animation = 5;
                        break;
                    default:
                        break;
                    }
                }
                // bVoid()/method_147() only refreshes the old background;
                // the retained C++ renderer reads the resulting map directly.
                level_.base_tiles[tile] = 30;
                level_.state_tiles[tile] = 4;
                object_motions_[tile] = {};
                object_activity_ticks_[tile] = 24;
                pending_events_.push_back(GameplayEvent::Boulder);
            }
        }
    }
    if (boss.health <= 0) {
        boss.phase = 12;
        boss.phase_ticks = 0;
        next_animation = 12;
    }
    if (next_animation != -1) {
        set_animation(next_animation);
    } else {
        tick_animation();
    }
    return true;
}

void GameplaySession::finish_boss_death_effect_frame() {
    const auto draw_tick = world_ticks_ + 1;
    const auto sweep = [draw_tick](std::int32_t phase_ticks) {
        const auto positive_ticks = static_cast<std::uint64_t>(
            std::max<std::int32_t>(0, phase_ticks));
        return static_cast<int>((draw_tick % 48) * (positive_ticks % 48) % 48);
    };
    const auto damage_if_near = [this](int explosion_x, int explosion_y) {
        // cGame.method_268() checks the 3x3 tile neighborhood around each
        // explosion and routes contact through the regular player damage path.
        if (std::abs(static_cast<int>(player_x_) - explosion_x / kTileSize) <= 1 &&
            std::abs(static_cast<int>(player_y_) - explosion_y / kTileSize) <= 1) {
            static_cast<void>(apply_damage(1));
        }
    };

    const auto& angkor = angkor_boss_;
    if (angkor.active && angkor.phase == 7) {
        damage_if_near(
            angkor.anchor_x + sweep(angkor.phase_ticks),
            angkor.anchor_y - (angkor.damage_phase == 10 ? 144 : 0));
    }

    const auto& bavaria = bavaria_boss_;
    if (bavaria.active && bavaria.phase == 12 &&
        bavaria.animation < bavaria_animation_y_offsets_.size() &&
        bavaria.animation_frame < bavaria_animation_y_offsets_[bavaria.animation].size()) {
        damage_if_near(
            bavaria.anchor_x + sweep(bavaria.phase_ticks),
            504 + bavaria_animation_y_offsets_[bavaria.animation][bavaria.animation_frame] + 24);
    }

    const auto& tibet = tibet_boss_;
    if (tibet.active && tibet.phase == 12 &&
        tibet.animation < tibet_animation_y_offsets_.size() &&
        tibet.animation_frame < tibet_animation_y_offsets_[tibet.animation].size()) {
        damage_if_near(
            tibet.anchor_x + sweep(tibet.phase_ticks),
            504 + tibet_animation_y_offsets_[tibet.animation][tibet.animation_frame] + 24);
    }
}

int GameplaySession::angkor_head_top() const noexcept {
    const auto& boss = angkor_boss_;
    const int offset = boss.animation < angkor_animations_.size() &&
        boss.animation_frame < angkor_animations_[boss.animation].frames.size()
        ? angkor_animations_[boss.animation].frames[boss.animation_frame].y : 0;
    return boss.anchor_y - 40 - offset;
}

bool GameplaySession::boss_hits_player() const noexcept {
    if (!angkor_boss_.active || angkor_boss_.defeated ||
        !angkor_boss_.attack_active || angkor_boss_.attack_locked) {
        return false;
    }
    const auto boss_x = static_cast<int>(angkor_boss_.anchor_x / kTileSize);
    const auto player_y_pixels = player_collision_pixel_y();
    const auto boss_top = angkor_head_top();
    const auto boss_bottom = boss_top + 296;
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
                level_.trigger_tiles[tile] = -1;
                remove_enemy_with_effect(tile);
                wake_object_physics_near(static_cast<std::uint16_t>(x),
                    static_cast<std::uint16_t>(y));
                object_activity_ticks_[tile] = kObjectActivityWakeTicks;
                pending_events_.push_back(GameplayEvent::Break);
                changed = true;
            }
        }
        return changed;
    };

    const auto set_marker = [this, &boss, lane_x](int row) {
        const auto y = row < 0 ? boss.marker_y : row;
        for (int x = lane_x; x <= lane_x + 1; ++x) {
            if (in_bounds(x, y)) {
                const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
                level_.base_tiles[tile] = row < 0 ? kEmpty : 50;
                object_motions_[tile] = {};
            }
        }
        boss.marker_y = static_cast<std::int16_t>(row);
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
            // method_280 changes only the base: the new rock inherits the
            // packed state (including stone angle) from its chute.
            object_motions_[source] = {};
            object_activity_ticks_[source] = kObjectActivityWakeTicks;
            wake_object_physics_near(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(2));
        }
    };

    int next_animation = -1;
    auto set_animation = [&](std::uint8_t animation) { next_animation = animation; };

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
            set_marker(8);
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
                set_marker(-1);
                set_animation(3);
                pending_events_.push_back(GameplayEvent::EnemyHurt);
            }
            if (boss.phase_ticks > 15 && boss.animation != 6) {
                set_animation(6);
            }
            if (boss.phase_ticks > 30) {
                boss.phase = 4;
                boss.phase_ticks = 0;
                set_marker(-1);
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
        if (boss.phase_ticks >= (boss.health <= 1 ? 5 : 10)) {
            boss.phase = 5;
            boss.phase_ticks = 0;
            set_animation(4);
        } else if (boss.phase_ticks > (boss.health <= 1 ? 2 : 5) && boss.animation != 1) {
            set_animation(1);
        }
        changed = clear_boss_objects(angkor_head_top() / kTileSize, 10) || changed;
        if (boss_hits_player()) {
            static_cast<void>(apply_damage(
                1,
                player_x_ == static_cast<std::uint16_t>(lane_x) ? 4 : 2));
        }
        break;
    case 5:
        boss.attack_active = true;
        if (angkor_head_top() <= 112) {
            spawn_boss_rocks();
            boss.phase = 10;
            set_marker(4);
        }
        changed = clear_boss_objects(angkor_head_top() / kTileSize, 10) || changed;
        if (boss_hits_player()) {
            static_cast<void>(apply_damage(
                1,
                player_x_ == static_cast<std::uint16_t>(lane_x) ? 4 : 2));
        }
        break;
    case 7:
        set_marker(-1);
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
        if (angkor_head_top() >= 280) {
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
            set_marker(-1);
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
        if (boss.attack_ticks < 12 && !boss.attack_locked && player_y_ == 4 &&
            static_cast<int>(player_x_) >= lane_x - 3 &&
            static_cast<int>(player_x_) <= lane_x + 4) {
            static_cast<void>(apply_damage(
                1,
                player_x_ == static_cast<std::uint16_t>(lane_x) ? 4 : 2));
            boss.attack_locked = true;
        }
        if (boss.attack_ticks >= 12) {
            boss.phase = 9;
            set_animation(4);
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

    if (next_animation >= 0) {
        if (boss.animation != next_animation) {
            boss.animation = static_cast<std::uint8_t>(next_animation);
            boss.animation_tick = 0;
            boss.animation_time = 0;
            boss.animation_frame = 0;
        }
    } else if (boss.animation < angkor_animations_.size()) {
        const auto& frames = angkor_animations_[boss.animation].frames;
        if (boss.animation_frame < frames.size()) {
            const auto duration = frames[boss.animation_frame].duration;
            if (duration != 0) {
                ++boss.animation_tick;
                if (++boss.animation_time >= duration) {
                    boss.animation_time = 0;
                    boss.animation_frame = static_cast<std::uint16_t>((boss.animation_frame + 1) % frames.size());
                }
            }
        }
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
    case 5: {
        const int previous_y = boss.anchor_y;
        boss.anchor_y = 256 - 15;
        if (angkor_head_top() / kTileSize == 3) boss.anchor_y = previous_y;
        break;
    }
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
