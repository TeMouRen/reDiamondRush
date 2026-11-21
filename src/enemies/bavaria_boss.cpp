#include "world/level_session.hpp"

#include <vector>

#include "world/level_detail.hpp"

namespace dr {
using namespace detail;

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

}  // namespace dr
