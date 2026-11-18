#include "core/gameplay_session.hpp"

#include <algorithm>
#include <vector>

#include "core/gameplay_session_detail.hpp"

namespace dr {
using namespace detail;

bool GameplaySession::is_tibet_boss() const noexcept {
    return level_.world_index == 2 && level_.archive_level_index == 10;
}

bool GameplaySession::step_tibet_boss() {
    auto& boss = tibet_boss_;
    bool changed = false;
    if (boss.icicle_regen_deadline != 0 &&
        world_ticks_ >= boss.icicle_regen_deadline) {
        for (int x = 14; x <= 21; ++x) {
            const auto tile = index(static_cast<std::uint16_t>(x), 15);
            level_.base_tiles[tile] = 44;
            level_.state_tiles[tile] = 0;
            level_.trigger_tiles[tile] = -1;
            object_motions_[tile] = {};
            object_activity_ticks_[tile] = 24;
        }
        boss.icicle_impact_tick = 0;
        boss.icicle_regen_deadline = 0;
        changed = true;
    }
    if (boss.shake_ticks > 0) {
        --boss.shake_ticks;
    }
    if (!boss.active) {
        return changed;
    }

    const auto animation_frames = [&]() -> const std::vector<std::uint8_t>* {
        return boss.animation < tibet_animation_durations_.size()
            ? &tibet_animation_durations_[boss.animation]
            : nullptr;
    };
    const auto animation_ended = [&]() {
        const auto* frames = animation_frames();
        if (!frames || frames->empty() || boss.animation_frame + 1u != frames->size()) {
            return false;
        }
        const auto duration = (*frames)[boss.animation_frame];
        return duration == 0 || boss.animation_time + 1u >= duration;
    };
    const auto tick_animation = [&]() {
        const auto* frames = animation_frames();
        if (!frames || frames->empty() || boss.animation_frame >= frames->size()) {
            return;
        }
        const auto duration = (*frames)[boss.animation_frame];
        if (duration == 0 || ++boss.animation_time < duration) {
            return;
        }
        boss.animation_time = 0;
        if (++boss.animation_frame >= frames->size()) {
            boss.animation_frame = 0;
        }
    };
    const auto set_animation = [&](int animation) {
        if (boss.animation != animation) {
            boss.animation = static_cast<std::uint8_t>(animation);
            boss.animation_frame = 0;
            boss.animation_time = 0;
        }
    };

    if (boss.phase == 15) {
        boss.active = false;
        return false;
    }
    if (boss.phase == -1) {
        if (static_cast<int>(player_x_) * kTileSize >= 336) {
            boss.phase = 0;
            if (boss.attack_deadline == 0) {
                boss.attack_deadline = world_ticks_ + 340 + (world_ticks_ % 102);
            }
            set_animation(0);
            return true;
        }
        return false;
    }

    if (boss.phase == 12) {
        if (boss.phase_ticks++ > 100) {
            boss.phase = 15;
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

    const auto hero_x = static_cast<int>(player_x_) * kTileSize + 12;
    const auto hero_y = static_cast<int>(player_y_) * kTileSize;
    auto substeps = boss.health > 0 && world_ticks_ % boss.health == 0 ? 2 : 1;
    if ((boss.phase == 10 || boss.phase == 11) && (world_ticks_ & 11u) == 0) {
        substeps = 2;
    }
    auto next_animation = -1;
    while (substeps-- > 0) {
        if ((boss.phase == 6 || boss.phase == 7 ||
             boss.phase == 13 || boss.phase == 14) &&
            boss.animation_frame == 5 && boss.animation_time == 0) {
            boss.shake_ticks = boss.phase == 13 || boss.phase == 14 ? 80 : 10;
        }
        switch (boss.phase) {
        case 0:
            if (boss.anchor_x + 24 > 360) {
                boss.phase = 4;
                next_animation = 4;
            } else {
                boss.phase = 5;
                next_animation = 5;
            }
            break;
        case 1:
            if (boss.anchor_x + 24 < 504) {
                boss.phase = 5;
                next_animation = 5;
            } else {
                boss.phase = 4;
                next_animation = 4;
            }
            break;
        case 2:
        case 3:
            if (animation_ended()) {
                if (world_ticks_ > boss.attack_deadline) {
                    boss.phase = boss.phase == 2 ? 13 : 14;
                } else {
                    boss.phase = boss.phase == 2 ? 4 : 5;
                }
                next_animation = boss.phase;
            }
            break;
        case 4:
            if (world_ticks_ > boss.attack_deadline) {
                boss.phase = 13;
                next_animation = 13;
            } else if (hero_y >= 504 && hero_x < boss.anchor_x + 24 &&
                       boss.anchor_x - 48 >= 360) {
                boss.phase = 10;
                next_animation = 10;
            } else if (boss.anchor_x + 24 <= 360) {
                boss.phase = 5;
                next_animation = 5;
            } else {
                --boss.anchor_x;
            }
            break;
        case 5:
            if (world_ticks_ > boss.attack_deadline) {
                boss.phase = 14;
                next_animation = 14;
            } else if (hero_y >= 504 && hero_x > boss.anchor_x + 24 &&
                       boss.anchor_x + 48 <= 504) {
                boss.phase = 11;
                next_animation = 11;
            } else if (boss.anchor_x + 24 >= 504) {
                boss.phase = 4;
                next_animation = 4;
            } else {
                ++boss.anchor_x;
            }
            break;
        case 10:
            if (animation_ended()) {
                if (world_ticks_ > boss.attack_deadline) {
                    boss.phase = 13;
                    next_animation = 13;
                } else if (hero_y >= 504 && hero_x >= boss.anchor_x + 24 - 48) {
                    boss.phase = 6;
                    next_animation = 6;
                } else {
                    boss.phase = 4;
                    next_animation = 4;
                }
            } else {
                boss.anchor_x -= 2;
            }
            break;
        case 11:
            if (animation_ended()) {
                if (world_ticks_ > boss.attack_deadline) {
                    boss.phase = 14;
                    next_animation = 14;
                } else if (hero_y >= 504 && hero_x <= boss.anchor_x + 24 + 48) {
                    boss.phase = 7;
                    next_animation = 7;
                } else {
                    boss.phase = 5;
                    next_animation = 5;
                }
            } else {
                boss.anchor_x += 2;
            }
            break;
        case 6:
        case 7:
        case 13:
        case 14: {
            const auto left_extent = boss.phase == 6 || boss.phase == 13 ? 2 : 1;
            const auto right_extent = boss.phase == 6 || boss.phase == 13 ? 1 : 2;
            if (animation_ended()) {
                if (boss.phase == 13 || boss.phase == 14) {
                    boss.attack_deadline = world_ticks_ + 340 + (world_ticks_ % 102);
                    boss.icicle_impact_tick = world_ticks_ + 40;
                    boss.icicle_regen_deadline = world_ticks_ + 120;
                }
                boss.phase = boss.phase == 6 || boss.phase == 13 ? 4 : 5;
                next_animation = boss.phase;
            }
            if (boss.animation_frame >= 5 && hero_y >= 504 &&
                hero_x >= boss.anchor_x + 24 - left_extent * 24 &&
                hero_x <= boss.anchor_x + 24 + right_extent * 24) {
                static_cast<void>(apply_damage(1, 4));
            }
            break;
        }
        case 8:
        case 9:
            break;
        default:
            break;
        }
        if (hero_y >= 504 && hero_x >= boss.anchor_x &&
            hero_x <= boss.anchor_x + 48) {
            static_cast<void>(apply_damage(
                1, direction_code(player_motion_direction_)));
        }
        if (boss.health == 0) {
            boss.phase = 12;
            boss.phase_ticks = 0;
            return true;
        }
    }

    // method_282() refreshes the arena monkeys while the color switch rests
    // at phase five. The lower-health wave adds a second monkey on the far side.
    if (color_switch_progress_ == 5) {
        const auto refresh_monkey = [this](int x, int y) {
            if (!in_bounds(x, y)) {
                return;
            }
            const auto tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(y));
            level_.base_tiles[tile] = 45;
            level_.state_tiles[tile] = 0;
            object_motions_[tile] = {};
            object_activity_ticks_[tile] = 24;
        };
        if (color_switch_direction_ <= 0) {
            if (boss.health <= 2) {
                refresh_monkey(10, 16);
            }
            refresh_monkey(26, 19);
        } else {
            refresh_monkey(10, 19);
            if (boss.health <= 2) {
                refresh_monkey(26, 16);
            }
        }
    }

    // method_282() consumes falling boulders in the two arena rows beneath
    // the boss, converting them to rubble and applying damage when crushed.
    if (boss.phase != 10 && boss.phase != 11) {
        const auto left = (boss.anchor_x + 24) / kTileSize - 1;
        for (int y = 21; y < 23; ++y) {
            for (int x = left; x < left + 3; ++x) {
                if (!in_bounds(x, y)) {
                    continue;
                }
                const auto tile = index(static_cast<std::uint16_t>(x),
                                        static_cast<std::uint16_t>(y));
                if (level_.base_tiles[tile] != 9) {
                    continue;
                }
                if ((level_.state_tiles[tile] & 7) == 3) {
                    if (boss.health > 0) {
                        --boss.health;
                    }
                    switch (boss.phase) {
                    case 0: case 2: case 4: case 6:
                        boss.phase = 2;
                        next_animation = 2;
                        break;
                    case 1: case 3: case 5: case 7:
                        boss.phase = 3;
                        next_animation = 3;
                        break;
                    default:
                        break;
                    }
                }
                level_.base_tiles[tile] = 30;
                level_.state_tiles[tile] = 4;
                object_motions_[tile] = {};
                object_activity_ticks_[tile] = 24;
                pending_events_.push_back(GameplayEvent::Boulder);
            }
        }
    }
    if (next_animation >= 0) {
        set_animation(next_animation);
    } else {
        tick_animation();
    }
    return true;
}

}  // namespace dr
