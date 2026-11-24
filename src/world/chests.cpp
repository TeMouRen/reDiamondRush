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

namespace {

[[nodiscard]] constexpr bool raises_chest_reward(std::uint8_t base) noexcept {
    // i.UVoid() enters animation 47 for tools, world items and world treasures.
    return base == 24 || base == 26 || base == 27 || base == 40 || base == 42 ||
        (base >= 51 && base <= 53);
}

}  // namespace

void GameplaySession::collect_falling_diamond(std::size_t source) {
    const auto x = static_cast<std::uint16_t>(source % level_.width);
    const auto y = static_cast<std::uint16_t>(source / level_.width);
    level_.base_tiles[source] = kEmpty;
    level_.state_tiles[source] = -1;
    object_motions_[source] = {};
    ++diamonds_collected_;
    reduce_diamond_gate(1);
    spawn_effect(GameplayEffectKind::Common, x, y, 3, kCommonEffectSteps);
}

bool GameplaySession::collect_at_player() {
    const auto tile = index(player_x_, player_y_);
    // The world scan collects ordinary diamonds at their moving position.
    return level_.base_tiles[tile] != kDiamond && collect_reward(tile, false);
}

bool GameplaySession::collect_reward(std::size_t tile, bool from_chest) {
    if (!from_chest && chest_is_locked(level_.trigger_tiles[tile])) {
        return false;
    }
    auto base = level_.base_tiles[tile];
    // method_262 substitutes health for a capped life, then ten diamonds
    // for health that would otherwise be wasted.
    if (base == 6 && lives_ >= 99) base = 7;
    if (base == 7 && health_ == max_health_) {
        base = 41;
        level_.state_tiles[tile] = 10;
        diamond_total_ += 10;
    }
    switch (base) {
    case kDiamond:
    case kSpecialCollectible:
    case 4:
    case 5:
    case 6:
    case 7:
    case 24:
    case 26:
    case 27:
    case 40:
    case 41:
    case 42:
    case 51:
    case 52:
    case 53:
        break;
    default:
        return false;
    }
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    auto y = static_cast<std::uint16_t>(tile / level_.width);
    if (from_chest && y > 0) {
        --y;
    }
    if (from_chest) {
        chest_reward_base_ = base;
        chest_reward_amount_ = base == 41
            ? static_cast<std::uint16_t>(std::max(1, level_.state_tiles[tile])) : 0;
    }
    const auto effect_animation = base == kDiamond || base == 41 ? 3u :
        base == 4 ? 2u : base == 5 ? 1u : base == 7 ? 4u : 0u;
    level_.base_tiles[tile] = kEmpty;
    if (base == kDiamond || base == 41) {
        const auto amount = base == 41 && level_.state_tiles[tile] > 0
            ? static_cast<std::size_t>(level_.state_tiles[tile])
            : 1u;
        diamonds_collected_ += amount;
        reduce_diamond_gate(amount);
    } else if (base == kSpecialCollectible) {
        ++special_collectibles_collected_;
        const auto marker_x = static_cast<std::uint8_t>(tile % level_.width);
        const auto marker_y = static_cast<std::uint8_t>(tile / level_.width);
        special_collectible_markers_.emplace_back(marker_x, marker_y);
        processed_markers_.emplace_back(marker_x, marker_y);
    } else if (base == 4) {
        ++gold_keys_;
    } else if (base == 5) {
        ++silver_keys_;
    } else if (base == 24) {
        tool_state_ = std::max<std::uint8_t>(tool_state_, 1);
    } else if (base == 27) {
        tool_state_ = std::max<std::uint8_t>(tool_state_, 2);
    } else if (base == 26) {
        tool_state_ = std::max<std::uint8_t>(tool_state_, 8);
    } else if (base == 40) {
        diving_gear_ = true;
    } else if (base == 42) {
        // Java retains the compass when restoring a checkpoint.
        has_compass_ = true;
    } else if (base == 6) {
        ++lives_;
    } else if (base == 7) {
        health_ = max_health_;
    }
    const bool boss_treasure_level =
        is_angkor_boss() || is_bavaria_boss() || is_tibet_boss();
    const auto completion_kind =
        treasure_completion_kind(base, from_chest, boss_treasure_level);
    if (completion_kind != TreasureCompletionKind::None) {
        treasure_completion_kind_ = completion_kind;
        // The original locks the player for 140 ticks, then returns to the seal.
        // The replay chest's base-41 diamond reward does not raise the item.
        treasure_completion_ticks_ = std::uint16_t{0};
    }
    if (from_chest && !chest_reward_reopens_on_level_entry(base)) {
        const auto coordinate = std::pair{
            static_cast<std::uint8_t>(tile % level_.width),
            static_cast<std::uint8_t>(tile / level_.width)};
        if (std::find(processed_markers_.begin(), processed_markers_.end(), coordinate) ==
            processed_markers_.end()) {
            processed_markers_.push_back(coordinate);
        }
        if (chest_reward_removes_marker_immediately(base) &&
            std::find(
                immediate_processed_markers_.begin(),
                immediate_processed_markers_.end(),
                coordinate) == immediate_processed_markers_.end()) {
            immediate_processed_markers_.push_back(coordinate);
        }
        if (chest_reward_saves_immediately(base) &&
            std::find(
                immediate_saved_markers_.begin(),
                immediate_saved_markers_.end(),
                coordinate) == immediate_saved_markers_.end()) {
            immediate_saved_markers_.push_back(coordinate);
        }
    }
    level_.state_tiles[tile] = -1;
    if (!from_chest || !raises_chest_reward(base) || base >= 51) {
        spawn_effect(
            GameplayEffectKind::Common,
            x,
            y,
            static_cast<std::uint8_t>(effect_animation),
            kCommonEffectSteps);
    }
    return true;
}

bool GameplaySession::queue_closed_chest_at_player() {
    const auto tile = index(player_x_, player_y_);
    const auto trigger = level_.trigger_tiles[tile];
    const auto trigger_code = trigger & 0xff;
    if ((trigger_code != 14 && trigger_code != 33) || (trigger >> 8) != 0) {
        return false;
    }
    if (!chest_tile_) {
        chest_tile_ = tile;
        chest_ticks_ = 0;
        chest_search_animation_ = 40;
        chest_search_started_ = false;
        chest_open_sound_played_ = false;
        chest_reward_collected_ = false;
        chest_displaying_reward_ = false;
        chest_reward_base_.reset();
        chest_reward_amount_ = 0;
    }
    return true;
}

bool GameplaySession::step_chest() {
    if (!chest_tile_) {
        return false;
    }
    const auto tile = *chest_tile_;
    const auto trigger_code = level_.trigger_tiles[tile] & 0xff;
    if (tile != index(player_x_, player_y_) ||
        (trigger_code != 14 && trigger_code != 33)) {
        chest_tile_.reset();
        chest_ticks_ = 0;
        chest_search_animation_ = 40;
        chest_search_started_ = false;
        chest_open_sound_played_ = false;
        chest_reward_collected_ = false;
        chest_displaying_reward_ = false;
        chest_reward_base_.reset();
        chest_reward_amount_ = 0;
        return false;
    }
    if (player_motion_ticks_ > 0) {
        return false;
    }
    if (!chest_search_started_) {
        const auto quick_search = last_chest_search_end_ms_ &&
            current_time_ms_ >= *last_chest_search_end_ms_ &&
            current_time_ms_ - *last_chest_search_end_ms_ < kChestQuickWindowMs;
        chest_search_animation_ = quick_search ? 48 : 40;
        chest_search_started_ = true;
        chest_ticks_ = 0;
        level_.trigger_tiles[tile] = (1 << 8) | trigger_code;
        pending_events_.push_back(GameplayEvent::ChestSearch);
        return false;
    }
    if (!chest_displaying_reward_) {
        ++chest_ticks_;
        const auto frame = static_cast<std::int32_t>(
            std::min<std::uint8_t>(kChestOpenFrame, 1 + chest_ticks_ / 5));
        level_.trigger_tiles[tile] = (frame << 8) | trigger_code;

        const auto quick_search = chest_search_animation_ == 48;
        const auto open_sound_tick = quick_search
            ? kChestQuickRewardTick
            : kChestNormalOpenSoundTick;
        const auto reward_tick = quick_search
            ? kChestQuickRewardTick
            : kChestNormalRewardTick;
        const auto end_tick = quick_search
            ? kChestQuickEndTick
            : kChestNormalEndTick;
        if (!chest_open_sound_played_ && chest_ticks_ >= open_sound_tick) {
            chest_open_sound_played_ = true;
            pending_events_.push_back(GameplayEvent::ChestOpen);
        }
        if (!chest_reward_collected_ && chest_ticks_ >= reward_tick) {
            const auto collected = collect_reward(tile, true);
            if (!collected) {
                chest_tile_.reset();
                chest_ticks_ = 0;
                chest_search_started_ = false;
                chest_open_sound_played_ = false;
                chest_reward_base_.reset();
                chest_reward_amount_ = 0;
                return false;
            }
            chest_reward_collected_ = true;
            switch (*chest_reward_base_) {
            case 24: static_cast<void>(queue_story_request(22)); break;
            case 27: static_cast<void>(queue_story_request(23)); break;
            case 40: static_cast<void>(queue_story_request(24)); break;
            case 26: static_cast<void>(queue_story_request(25)); break;
            case 42: static_cast<void>(queue_story_request(11)); break;
            default: break;
            }
            if (raises_chest_reward(*chest_reward_base_)) {
                chest_displaying_reward_ = true;
                chest_ticks_ = 0;
            }
            return true;
        }
        if (chest_ticks_ < end_tick) {
            return false;
        }
        last_chest_search_end_ms_ = current_time_ms_;
        chest_tile_.reset();
        chest_ticks_ = 0;
        chest_search_animation_ = 40;
        chest_search_started_ = false;
        chest_open_sound_played_ = false;
        chest_reward_collected_ = false;
        chest_reward_base_.reset();
        chest_reward_amount_ = 0;
        return false;
    }
    // i.UVoid(), animation 47: scatter common effects around the pose on
    // even world ticks, keeping the hero and the raised item unobstructed.
    if ((world_ticks_ & 1u) == 0) {
        const auto hero_x = static_cast<int>(player_x_);
        const auto hero_y = static_cast<int>(player_y_);
        auto x = hero_x - 2 + static_cast<int>(world_ticks_ % 5u);
        const auto y = hero_y - 2 + static_cast<int>(world_ticks_ % 3u);
        if (x == hero_x && (y == hero_y || y == hero_y - 1)) {
            x += ((world_ticks_ >> 1u) & 1u) == 0 ? 1 : -1;
        }
        if (in_bounds(x, y)) {
            const auto animation = static_cast<std::uint8_t>((world_ticks_ % 5u) * 3u % 5u);
            spawn_effect(GameplayEffectKind::Common,
                static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y),
                animation, animation == 4 ? 9u : kCommonEffectSteps);
        }
    }
    ++chest_ticks_;
    if (chest_ticks_ < kChestDisplaySteps) {
        return false;
    }
    chest_tile_.reset();
    chest_ticks_ = 0;
    last_chest_search_end_ms_ = current_time_ms_;
    chest_search_animation_ = 40;
    chest_search_started_ = false;
    chest_open_sound_played_ = false;
    chest_reward_collected_ = false;
    chest_displaying_reward_ = false;
    chest_reward_base_.reset();
    chest_reward_amount_ = 0;
    return false;
}

}  // namespace dr
