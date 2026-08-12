#include "core/gameplay_session.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace dr {
namespace {

constexpr std::uint8_t kEmpty = 0xff;
constexpr std::uint8_t kEntrance = 79;
constexpr std::uint8_t kDiamond = 1;
constexpr std::uint8_t kSpecialCollectible = 2;
constexpr std::uint8_t kExitTrigger = 5;
constexpr std::uint8_t kDoorTrigger = 7;
constexpr std::int32_t kRuntimeDoorState = 0x10000;
constexpr std::uint8_t kHurtAnimationSteps = 5;
constexpr std::uint8_t kObjectStep = 6;
constexpr std::uint8_t kChestSearchSteps = 20;
constexpr std::uint8_t kChestDisplaySteps = 21;
constexpr std::uint8_t kCommonEffectSteps = 10;
constexpr std::uint8_t kTerrainEffectSteps = 8;

}  // namespace

GameplaySession::GameplaySession(WorldLevel level, bool play_door_transitions)
    : level_(std::move(level)),
      play_door_transitions_(play_door_transitions) {
    normalize_loaded_level();
    rebuild_linked_door_states();
    object_motions_.assign(level_.tile_count(), {});
    const auto summary = summarize_world_level(level_);
    diamond_total_ = summary.diamond_value;
    special_collectible_total_ = summary.collectible_tiles;

    player_x_ = level_.width / 2;
    player_y_ = level_.height / 2;
    bool found_entrance = false;
    for (std::uint16_t y = 0; y < level_.height && !found_entrance; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != kEntrance) {
                continue;
            }
            player_x_ = x;
            player_y_ = y;
            level_.base_tiles[tile] = kEmpty;
            if (play_door_transitions_) {
                begin_entrance(x, y);
            }
            found_entrance = true;
            break;
        }
    }
    static_cast<void>(collect_at_player());
    capture_checkpoint();
}

MoveResult GameplaySession::move(MoveDirection direction) {
    if (completed_) {
        return MoveResult::Completed;
    }
    if (dead_) {
        return MoveResult::Died;
    }
    if (entering_ || exiting_ || chest_tile_) {
        return MoveResult::Moved;
    }

    int dx = 0;
    int dy = 0;
    switch (direction) {
    case MoveDirection::Left: dx = -1; break;
    case MoveDirection::Right: dx = 1; break;
    case MoveDirection::Up: dy = -1; break;
    case MoveDirection::Down: dy = 1; break;
    }

    const int target_x = static_cast<int>(player_x_) + dx;
    const int target_y = static_cast<int>(player_y_) + dy;
    if (!in_bounds(target_x, target_y)) {
        return MoveResult::Blocked;
    }

    bool pushed = false;
    const auto target_index = index(static_cast<std::uint16_t>(target_x),
                                    static_cast<std::uint16_t>(target_y));
    const auto target_base = level_.base_tiles[target_index];
    if (is_patroller(target_base)) {
        return apply_damage(1) ? MoveResult::Died : MoveResult::Damaged;
    }
    if (is_pushable(target_base)) {
        pushed = try_push(target_x, target_y, dx, dy);
        if (!pushed) {
            return MoveResult::Blocked;
        }
    } else if (!can_enter(target_x, target_y)) {
        return MoveResult::Blocked;
    }

    player_x_ = static_cast<std::uint16_t>(target_x);
    player_y_ = static_cast<std::uint16_t>(target_y);
    player_motion_ticks_ = 18;
    player_motion_direction_ = direction;
    static_cast<void>(dig_at_player());
    bool collected = false;
    const auto player_tile = index(player_x_, player_y_);
    const auto player_trigger = level_.trigger_tiles[player_tile] & 0xff;
    if (player_trigger == 14 || player_trigger == 33) {
        if (!chest_tile_) {
            chest_tile_ = player_tile;
            chest_ticks_ = 0;
            chest_displaying_reward_ = false;
            chest_reward_base_.reset();
        }
    } else {
        collected = collect_at_player();
    }
    static_cast<void>(settle_world());
    if (dead_) {
        return MoveResult::Died;
    }

    if ((level_.trigger_tiles[player_tile] & 0xff) == 4) {
        capture_checkpoint();
    }
    if ((level_.trigger_tiles[player_tile] & 0xff) == kExitTrigger) {
        if (!play_door_transitions_) {
            completed_ = true;
            return MoveResult::Completed;
        }
        begin_exit(player_tile);
        return MoveResult::Moved;
    }
    if (collected) {
        return MoveResult::Collected;
    }
    return pushed ? MoveResult::Pushed : MoveResult::Moved;
}

MoveResult GameplaySession::step() {
    if (completed_) {
        return MoveResult::Completed;
    }
    if (dead_) {
        return MoveResult::Died;
    }
    ++world_ticks_;
    advance_effects();
    if (invulnerability_ticks_ > 0) {
        --invulnerability_ticks_;
    }
    if (hurt_ticks_ > 0) {
        --hurt_ticks_;
    }
    if (entering_ || exiting_) {
        return step_transition();
    }
    if (player_motion_ticks_ > 0) {
        player_motion_ticks_ = static_cast<std::uint8_t>(
            player_motion_ticks_ > 6 ? player_motion_ticks_ - 6 : 0);
    }
    if (player_motion_ticks_ <= 6) {
        static_cast<void>(try_unlock_adjacent_lock());
    }
    if (chest_tile_) {
        const auto collected = step_chest();
        static_cast<void>(settle_world());
        if (dead_) {
            return MoveResult::Died;
        }
        return collected ? MoveResult::Collected : MoveResult::Moved;
    }
    static_cast<void>(settle_world());
    return dead_ ? MoveResult::Died : MoveResult::Moved;
}

void GameplaySession::restore_checkpoint() {
    level_ = checkpoint_level_;
    player_x_ = checkpoint_player_x_;
    player_y_ = checkpoint_player_y_;
    diamonds_collected_ = checkpoint_diamonds_collected_;
    special_collectibles_collected_ = checkpoint_special_collectibles_collected_;
    gold_keys_ = checkpoint_gold_keys_;
    silver_keys_ = checkpoint_silver_keys_;
    special_collectible_markers_ = checkpoint_special_collectible_markers_;
    processed_markers_ = checkpoint_processed_markers_;
    object_motions_ = checkpoint_object_motions_;
    diamond_gate_tile_ = checkpoint_diamond_gate_tile_;
    diamond_gate_remaining_ = checkpoint_diamond_gate_remaining_;
    health_ = kMaxHealth;
    invulnerability_ticks_ = 0;
    hurt_ticks_ = 0;
    crush_ticks_ = 0;
    player_motion_ticks_ = 0;
    chest_tile_.reset();
    chest_ticks_ = 0;
    chest_displaying_reward_ = false;
    chest_reward_base_.reset();
    effects_.clear();
    entering_ = false;
    exiting_ = false;
    entrance_steps_remaining_ = 0;
    transition_ticks_ = 0;
    completed_ = false;
    dead_ = false;
}

const WorldLevel& GameplaySession::level() const noexcept {
    return level_;
}

std::uint16_t GameplaySession::player_x() const noexcept {
    return player_x_;
}

std::uint16_t GameplaySession::player_y() const noexcept {
    return player_y_;
}

std::size_t GameplaySession::diamonds_collected() const noexcept {
    return diamonds_collected_;
}

std::size_t GameplaySession::diamond_total() const noexcept {
    return diamond_total_;
}

std::size_t GameplaySession::special_collectibles_collected() const noexcept {
    return special_collectibles_collected_;
}

std::size_t GameplaySession::special_collectible_total() const noexcept {
    return special_collectible_total_;
}

std::uint8_t GameplaySession::lives() const noexcept {
    return lives_;
}

std::uint8_t GameplaySession::gold_keys() const noexcept {
    return gold_keys_;
}

std::uint8_t GameplaySession::silver_keys() const noexcept {
    return silver_keys_;
}

const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
GameplaySession::special_collectible_markers() const noexcept {
    return special_collectible_markers_;
}

const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
GameplaySession::processed_markers() const noexcept {
    return processed_markers_;
}

bool GameplaySession::completed() const noexcept {
    return completed_;
}

bool GameplaySession::dead() const noexcept {
    return dead_;
}

std::uint8_t GameplaySession::health() const noexcept {
    return health_;
}

std::uint8_t GameplaySession::invulnerability_ticks() const noexcept {
    return invulnerability_ticks_;
}

std::uint8_t GameplaySession::hurt_ticks() const noexcept {
    return hurt_ticks_;
}

std::uint8_t GameplaySession::crush_ticks() const noexcept {
    return crush_ticks_;
}

std::uint8_t GameplaySession::player_motion_ticks() const noexcept {
    return player_motion_ticks_;
}

MoveDirection GameplaySession::player_motion_direction() const noexcept {
    return player_motion_direction_;
}

const std::vector<ObjectMotionState>& GameplaySession::object_motions() const noexcept {
    return object_motions_;
}

const std::vector<GameplayEffectState>& GameplaySession::effects() const noexcept {
    return effects_;
}

bool GameplaySession::chest_opening() const noexcept {
    return chest_tile_.has_value();
}

bool GameplaySession::chest_searching() const noexcept {
    return chest_tile_.has_value() && !chest_displaying_reward_ &&
        player_motion_ticks_ == 0;
}

bool GameplaySession::chest_displaying_reward() const noexcept {
    return chest_tile_.has_value() && chest_displaying_reward_;
}

std::uint8_t GameplaySession::chest_action_ticks() const noexcept {
    return chest_ticks_;
}

std::optional<std::uint8_t> GameplaySession::chest_reward_base() const noexcept {
    return chest_reward_base_;
}

bool GameplaySession::entering() const noexcept {
    return entering_;
}

bool GameplaySession::exiting() const noexcept {
    return exiting_;
}

MoveDirection GameplaySession::transition_direction() const noexcept {
    return transition_direction_;
}

std::uint64_t GameplaySession::state_fingerprint() const noexcept {
    constexpr std::uint64_t offset = 1469598103934665603ull;
    constexpr std::uint64_t prime = 1099511628211ull;
    auto hash = offset;
    const auto mix = [&hash](std::uint8_t value) {
        hash ^= value;
        hash *= prime;
    };
    mix(static_cast<std::uint8_t>(player_x_));
    mix(static_cast<std::uint8_t>(player_x_ >> 8));
    mix(static_cast<std::uint8_t>(player_y_));
    mix(static_cast<std::uint8_t>(player_y_ >> 8));
    mix(static_cast<std::uint8_t>(diamonds_collected_));
    mix(static_cast<std::uint8_t>(diamonds_collected_ >> 8));
    mix(static_cast<std::uint8_t>(special_collectibles_collected_));
    mix(lives_);
    mix(gold_keys_);
    mix(silver_keys_);
    mix(static_cast<std::uint8_t>(diamond_gate_remaining_));
    mix(static_cast<std::uint8_t>(diamond_gate_remaining_ >> 8));
    mix(static_cast<std::uint8_t>(completed_));
    mix(static_cast<std::uint8_t>(dead_));
    mix(health_);
    mix(invulnerability_ticks_);
    mix(hurt_ticks_);
    mix(crush_ticks_);
    mix(player_motion_ticks_);
    mix(static_cast<std::uint8_t>(chest_displaying_reward_));
    mix(chest_ticks_);
    mix(chest_reward_base_.value_or(kEmpty));
    mix(static_cast<std::uint8_t>(world_ticks_ % 72));
    mix(static_cast<std::uint8_t>(entering_));
    mix(static_cast<std::uint8_t>(exiting_));
    for (const auto value : level_.base_tiles) {
        mix(value);
    }
    for (const auto value : level_.state_tiles) {
        const auto bits = static_cast<std::uint32_t>(value);
        mix(static_cast<std::uint8_t>(bits));
        mix(static_cast<std::uint8_t>(bits >> 8));
        mix(static_cast<std::uint8_t>(bits >> 16));
        mix(static_cast<std::uint8_t>(bits >> 24));
    }
    for (const auto value : level_.trigger_tiles) {
        const auto bits = static_cast<std::uint32_t>(value);
        mix(static_cast<std::uint8_t>(bits));
        mix(static_cast<std::uint8_t>(bits >> 8));
        mix(static_cast<std::uint8_t>(bits >> 16));
        mix(static_cast<std::uint8_t>(bits >> 24));
    }
    for (const auto& motion : object_motions_) {
        mix(static_cast<std::uint8_t>(motion.phase));
        mix(motion.progress);
        mix(motion.fall_chain);
        mix(static_cast<std::uint8_t>(motion.rotation_steps));
    }
    return hash;
}

std::size_t GameplaySession::index(std::uint16_t x, std::uint16_t y) const noexcept {
    return static_cast<std::size_t>(x) + static_cast<std::size_t>(y) * level_.width;
}

bool GameplaySession::in_bounds(int x, int y) const noexcept {
    return x >= 0 && y >= 0 &&
        x < static_cast<int>(level_.width) &&
        y < static_cast<int>(level_.height);
}

bool GameplaySession::can_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    if (is_closed_door(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto base = level_.base_tiles[tile];

    if (base == kEmpty) {
        return true;
    }
    switch (base) {
    case 1:
    case 2:
    case 4:
    case 5:
    case 6:
    case 7:
    case 10:
    case 11:
    case 14:
    case 19:
    case 24:
    case 26:
    case 27:
    case 33:
    case 40:
    case 41:
    case 42:
    case 43:
    case 45:
    case 50:
    case 51:
    case 52:
    case 53:
        return true;
    default:
        return false;
    }
}

bool GameplaySession::can_accept_object(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    if (static_cast<std::uint16_t>(x) == player_x_ &&
        static_cast<std::uint16_t>(y) == player_y_) {
        return false;
    }
    if (is_closed_door(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    const auto trigger = level_.trigger_tiles[tile] & 0xff;
    return trigger != 5 && trigger != 14 && trigger != 28 && trigger != 33;
}

bool GameplaySession::is_closed_door(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto trigger = level_.trigger_tiles[index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y))];
    return (trigger & 0xff) == kDoorTrigger && ((trigger >> 8) & 0xf0) < 0x20;
}

bool GameplaySession::try_unlock_adjacent_lock() {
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
        --keys;
        open_linked_doors(static_cast<std::uint8_t>(state & 0xff));
        state |= 0x100;
        trigger = (state << 8) | code;
        return true;
    }
    return false;
}

void GameplaySession::open_linked_doors(std::uint8_t lock_id) {
    for (auto& trigger : level_.trigger_tiles) {
        if ((trigger & 0xff) != kDoorTrigger) {
            continue;
        }
        auto state = trigger >> 8;
        if (state < 0 ||
            static_cast<std::uint8_t>((state >> 8) & 0xff) != lock_id) {
            continue;
        }
        auto remaining = static_cast<std::uint8_t>(state & 0x0f);
        if (remaining == 0) {
            continue;
        }
        --remaining;
        state = remaining == 0
            ? (state & ~0xff) | 0x30
            : (state & ~0x0f) | remaining;
        trigger = (state << 8) | kDoorTrigger;
    }
}

bool GameplaySession::try_push(int x, int y, int dx, int dy) {
    if (dx == 0 || dy != 0) {
        return false;
    }
    const int destination_x = x + dx;
    const int destination_y = y + dy;
    if (!can_accept_object(destination_x, destination_y) ||
        (static_cast<std::uint16_t>(destination_x) == player_x_ &&
         static_cast<std::uint16_t>(destination_y) == player_y_)) {
        return false;
    }
    const auto source = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto destination = index(static_cast<std::uint16_t>(destination_x),
                                   static_cast<std::uint16_t>(destination_y));
    move_object(
        source,
        destination,
        dx < 0 ? ObjectMotionPhase::PushedLeft : ObjectMotionPhase::PushedRight,
        18);
    return true;
}

bool GameplaySession::settle_world() {
    if (level_.width < 3 || level_.height < 3) {
        return false;
    }
    bool changed = false;
    bool player_under_pressure = false;
    const auto min_x = static_cast<std::uint16_t>(
        std::max(1, static_cast<int>(player_x_) - 8));
    const auto max_x = static_cast<std::uint16_t>(
        std::min(static_cast<int>(level_.width) - 2, static_cast<int>(player_x_) + 8));
    const auto min_y = static_cast<std::uint16_t>(
        std::max(1, static_cast<int>(player_y_) - 8));
    const auto max_y = static_cast<std::uint16_t>(
        std::min(static_cast<int>(level_.height) - 2, static_cast<int>(player_y_) + 8));
    changed = move_patrolling_objects(min_x, max_x, min_y, max_y) || changed;
    if (dead_) {
        return true;
    }
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto source = index(x, y);
            if (!is_falling(level_.base_tiles[source]) || y + 1 >= level_.height) {
                continue;
            }
            auto& motion = object_motions_[source];
            if (motion.progress > 0 &&
                motion.phase != ObjectMotionPhase::RollPrepLeft &&
                motion.phase != ObjectMotionPhase::RollPrepRight) {
                motion.progress = static_cast<std::uint8_t>(
                    motion.progress > kObjectStep ? motion.progress - kObjectStep : 0);
                if (motion.progress == 0) {
                    motion.phase = ObjectMotionPhase::Idle;
                }
                changed = true;
                continue;
            }
            const auto below = index(x, static_cast<std::uint16_t>(y + 1));
            if (x == player_x_ && static_cast<std::uint16_t>(y + 1) == player_y_) {
                motion = {};
                if (level_.base_tiles[source] == kDiamond) {
                    if (player_motion_ticks_ == 0) {
                        collect_falling_diamond(source);
                    }
                    changed = true;
                    continue;
                }
                player_under_pressure = true;
                if (player_motion_ticks_ == 0 && crush_ticks_ < kCrushGraceSteps) {
                    ++crush_ticks_;
                }
                if (crush_ticks_ >= kCrushGraceSteps) {
                    static_cast<void>(apply_damage(kMaxHealth));
                }
                changed = true;
                continue;
            }
            if (is_patroller(level_.base_tiles[below])) {
                level_.base_tiles[below] = kEmpty;
                level_.state_tiles[below] = -1;
                object_motions_[below] = {};
                spawn_effect(
                    GameplayEffectKind::Common,
                    x,
                    static_cast<std::uint16_t>(y + 1),
                    0,
                    kCommonEffectSteps);
                motion = {};
                changed = true;
                continue;
            }
            if (!can_accept_object(x, static_cast<int>(y) + 1)) {
                if (!is_falling(level_.base_tiles[below])) {
                    motion = {};
                    continue;
                }
                int roll_x = -1;
                if (!can_accept_object(static_cast<int>(x) - 1, y) ||
                    !can_accept_object(static_cast<int>(x) - 1, static_cast<int>(y) + 1)) {
                    roll_x = 1;
                }
                if (!can_accept_object(static_cast<int>(x) + roll_x, y) ||
                    !can_accept_object(static_cast<int>(x) + roll_x, static_cast<int>(y) + 1) ||
                    (static_cast<int>(player_x_) == static_cast<int>(x) + roll_x &&
                     player_y_ == y)) {
                    motion = {};
                    continue;
                }
                const auto prep_phase = roll_x < 0
                    ? ObjectMotionPhase::RollPrepLeft
                    : ObjectMotionPhase::RollPrepRight;
                if (motion.phase != prep_phase) {
                    motion.phase = prep_phase;
                    motion.progress = 12;
                    motion.fall_chain = 0;
                    changed = true;
                    continue;
                }
                if (motion.progress > 0) {
                    motion.progress = static_cast<std::uint8_t>(
                        motion.progress > kObjectStep ? motion.progress - kObjectStep : 0);
                    changed = true;
                    continue;
                }
                const auto destination_x = static_cast<std::uint16_t>(
                    static_cast<int>(x) + roll_x);
                const auto diagonal = index(destination_x, static_cast<std::uint16_t>(y + 1));
                move_object(
                    source,
                    diagonal,
                    roll_x < 0
                        ? ObjectMotionPhase::RollDownLeft
                        : ObjectMotionPhase::RollDownRight,
                    12);
                changed = true;
                continue;
            }
            const auto fall_chain = static_cast<std::uint8_t>(
                std::min(31, static_cast<int>(motion.fall_chain) + 1));
            move_object(source, below, ObjectMotionPhase::FallDown, 18, fall_chain);
            changed = true;
        }
    }
    if (!player_under_pressure && crush_ticks_ != 0) {
        crush_ticks_ = 0;
        changed = true;
    }
    changed = apply_flame_damage() || changed;
    return changed;
}

bool GameplaySession::move_patrolling_objects(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    struct Patroller final {
        std::uint16_t x;
        std::uint16_t y;
    };
    std::vector<Patroller> patrollers;
    for (std::uint16_t y = min_y; y <= max_y; ++y) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            if (is_patroller(level_.base_tiles[index(x, y)])) {
                patrollers.push_back(Patroller{x, y});
            }
        }
    }

    bool changed = false;
    for (const auto patroller : patrollers) {
        const auto source = index(patroller.x, patroller.y);
        if (!is_patroller(level_.base_tiles[source])) {
            continue;
        }
        if (object_motions_[source].progress > 0) {
            auto& motion = object_motions_[source];
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > 3 ? motion.progress - 3 : 0);
            if (motion.progress == 0) {
                motion.phase = ObjectMotionPhase::Idle;
            }
            changed = true;
            continue;
        }
        auto direction = static_cast<std::uint8_t>(level_.state_tiles[source] & 7u);
        int dx = 0;
        int dy = 0;
        switch (direction) {
        case 1: dy = -1; break;
        case 2: dx = 1; break;
        case 3: dy = 1; break;
        case 4: dx = -1; break;
        default: continue;
        }
        const auto target_x = static_cast<int>(patroller.x) + dx;
        const auto target_y = static_cast<int>(patroller.y) + dy;
        if (!can_patroller_enter(target_x, target_y)) {
            direction = direction == 1 ? 3 : direction == 3 ? 1 :
                direction == 2 ? 4 : 2;
            level_.state_tiles[source] =
                (level_.state_tiles[source] & ~7) | direction;
            changed = true;
            continue;
        }

        const auto destination = index(
            static_cast<std::uint16_t>(target_x),
            static_cast<std::uint16_t>(target_y));
        if (static_cast<std::uint16_t>(target_x) == player_x_ &&
            static_cast<std::uint16_t>(target_y) == player_y_) {
            static_cast<void>(apply_damage(1));
            return true;
        }
        move_object(source, destination, ObjectMotionPhase::Idle, 21);
        changed = true;
    }
    return changed;
}

bool GameplaySession::can_patroller_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    const auto trigger = level_.trigger_tiles[tile] & 0xff;
    return trigger != 4 && trigger != 7 && trigger != 14 && trigger != 32 && trigger != 33;
}

bool GameplaySession::apply_damage(std::uint8_t amount) {
    if (amount == 0 || dead_ || invulnerability_ticks_ > 0) {
        return dead_;
    }
    health_ = amount >= health_ ? 0 : static_cast<std::uint8_t>(health_ - amount);
    hurt_ticks_ = kHurtAnimationSteps;
    invulnerability_ticks_ = kDamageInvulnerabilitySteps;
    dead_ = health_ == 0;
    if (dead_ && lives_ > 0) {
        --lives_;
    }
    return dead_;
}

bool GameplaySession::apply_flame_damage() {
    const auto flame_frame = static_cast<std::uint8_t>((world_ticks_ / 2) % 36);
    const auto flame_length = flame_frame == 0 ? 0 :
        flame_frame <= 10 ? 1 : flame_frame <= 20 ? 2 : 3;
    if (flame_length == 0) {
        return false;
    }
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto base = level_.base_tiles[index(x, y)];
            if (base != 22 && base != 23) {
                continue;
            }
            const auto direction = base == 22 ? 1 : -1;
            for (int distance = 1; distance <= flame_length; ++distance) {
                const auto flame_x = static_cast<int>(x) + direction * distance;
                if (!in_bounds(flame_x, y)) {
                    break;
                }
                if (static_cast<std::uint16_t>(flame_x) == player_x_ && y == player_y_) {
                    static_cast<void>(apply_damage(1));
                    return true;
                }
            }
        }
    }
    return false;
}

void GameplaySession::advance_effects() {
    for (auto& effect : effects_) {
        if (effect.age < effect.duration) {
            ++effect.age;
        }
    }
    effects_.erase(
        std::remove_if(
            effects_.begin(),
            effects_.end(),
            [](const GameplayEffectState& effect) {
                return effect.age >= effect.duration;
            }),
        effects_.end());
}

void GameplaySession::spawn_effect(
    GameplayEffectKind kind,
    std::uint16_t x,
    std::uint16_t y,
    std::uint8_t animation,
    std::uint8_t duration) {
    constexpr std::size_t kMaxEffects = 8;
    if (effects_.size() >= kMaxEffects) {
        effects_.erase(effects_.begin());
    }
    effects_.push_back(GameplayEffectState{kind, x, y, animation, 0, duration});
}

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
    return collect_reward(index(player_x_, player_y_), false);
}

bool GameplaySession::collect_reward(std::size_t tile, bool from_chest) {
    const auto base = level_.base_tiles[tile];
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
    } else if (base == 6 && lives_ < 99) {
        ++lives_;
        const auto marker_x = static_cast<std::uint8_t>(tile % level_.width);
        const auto marker_y = static_cast<std::uint8_t>(tile / level_.width);
        processed_markers_.emplace_back(marker_x, marker_y);
    }
    if (from_chest) {
        const auto coordinate = std::pair{
            static_cast<std::uint8_t>(tile % level_.width),
            static_cast<std::uint8_t>(tile / level_.width)};
        if (std::find(processed_markers_.begin(), processed_markers_.end(), coordinate) ==
            processed_markers_.end()) {
            processed_markers_.push_back(coordinate);
        }
    }
    level_.state_tiles[tile] = -1;
    spawn_effect(
        GameplayEffectKind::Common,
        x,
        y,
        static_cast<std::uint8_t>(effect_animation),
        kCommonEffectSteps);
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
        chest_displaying_reward_ = false;
        chest_reward_base_.reset();
        return false;
    }
    if (player_motion_ticks_ > 0) {
        return false;
    }
    if (!chest_displaying_reward_) {
        ++chest_ticks_;
        const auto frame = static_cast<std::int32_t>(
            std::min<std::uint8_t>(3, chest_ticks_ / 5));
        level_.trigger_tiles[tile] = (frame << 8) | trigger_code;
        if (chest_ticks_ < kChestSearchSteps) {
            return false;
        }
        chest_reward_base_ = level_.base_tiles[tile];
        const auto collected = collect_reward(tile, true);
        level_.trigger_tiles[tile] = (255 << 8) | trigger_code;
        if (!collected) {
            chest_tile_.reset();
            chest_ticks_ = 0;
            chest_reward_base_.reset();
            return false;
        }
        chest_displaying_reward_ = true;
        chest_ticks_ = 0;
        return true;
    }
    ++chest_ticks_;
    if (chest_ticks_ < kChestDisplaySteps) {
        return false;
    }
    chest_tile_.reset();
    chest_ticks_ = 0;
    chest_displaying_reward_ = false;
    chest_reward_base_.reset();
    return false;
}

void GameplaySession::reduce_diamond_gate(std::size_t amount) {
    if (!diamond_gate_tile_ || diamond_gate_remaining_ == 0) {
        return;
    }
    diamond_gate_remaining_ = amount >= diamond_gate_remaining_
        ? 0
        : diamond_gate_remaining_ - amount;
    if (diamond_gate_remaining_ == 0) {
        level_.base_tiles[*diamond_gate_tile_] = kEmpty;
        level_.state_tiles[*diamond_gate_tile_] = -1;
    }
}

bool GameplaySession::dig_at_player() {
    const auto tile = index(player_x_, player_y_);
    if (level_.base_tiles[tile] != 10) {
        return false;
    }
    level_.base_tiles[tile] = kEmpty;
    spawn_effect(
        GameplayEffectKind::TerrainBreak,
        player_x_,
        player_y_,
        0,
        kTerrainEffectSteps);
    return true;
}

bool GameplaySession::is_pushable(std::uint8_t base) const noexcept {
    return base == 0 || base == 8 || base == 9 || base == 47;
}

bool GameplaySession::is_falling(std::uint8_t base) const noexcept {
    return base == 0 || base == 1 || base == 8 || base == 9;
}

bool GameplaySession::is_patroller(std::uint8_t base) const noexcept {
    return base == 19 || base == 43;
}

void GameplaySession::move_object(
    std::size_t source,
    std::size_t destination,
    ObjectMotionPhase phase,
    std::uint8_t progress,
    std::uint8_t fall_chain) {
    const auto moved_base = level_.base_tiles[source];
    auto moved_state = level_.state_tiles[source];
    std::int8_t rotation_steps = 0;
    if (moved_base == 0) {
        switch (phase) {
        case ObjectMotionPhase::PushedLeft:
        case ObjectMotionPhase::RollDownLeft:
            rotation_steps = -2;
            break;
        case ObjectMotionPhase::PushedRight:
        case ObjectMotionPhase::RollDownRight:
            rotation_steps = 2;
            break;
        case ObjectMotionPhase::FallDown:
            rotation_steps = 1;
            break;
        default:
            break;
        }
        const auto old_rotation = static_cast<int>((moved_state & 0x38) >> 3);
        const auto new_rotation = (old_rotation + rotation_steps + 8) % 8;
        moved_state = (moved_state & ~0x38) | (new_rotation << 3);
    }
    level_.base_tiles[destination] = moved_base;
    level_.state_tiles[destination] = moved_state;
    object_motions_[destination] =
        ObjectMotionState{phase, progress, fall_chain, rotation_steps};
    level_.base_tiles[source] = kEmpty;
    level_.state_tiles[source] = -1;
    object_motions_[source] = {};
}

void GameplaySession::normalize_loaded_level() {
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
                break;
            default:
                if (code < 80) {
                    trigger = -1;
                }
                break;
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
        case 36:
        case 37:
        case 44:
        case 45:
        case 46:
        case 47:
            state = 0;
            break;
        case 11:
            state = state == 1 ? 16 : 0;
            break;
        case 12:
            diamond_gate_tile_ = tile;
            diamond_gate_remaining_ = state > 0
                ? static_cast<std::size_t>(state)
                : 0;
            base = kEmpty;
            break;
        case 14:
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
        case 43:
        case 48:
        case 49:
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
        if ((code != 8 && code != 9) || state < 0 || (state & 0x100) != 0) {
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
        if ((raw_id & kRuntimeDoorState) != 0) {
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

void GameplaySession::begin_entrance(std::uint16_t target_x, std::uint16_t target_y) {
    entering_ = true;
    transition_direction_ = MoveDirection::Right;
    entrance_steps_remaining_ = target_x;
    player_x_ = 0;
    transition_ticks_ = 0;

    if (target_y < level_.height && target_x >= 2) {
        const auto door_x = static_cast<std::uint16_t>(target_x - 2);
        auto& door = level_.trigger_tiles[index(door_x, target_y)];
        door = (-193 << 8) | kDoorTrigger;
    }
    if (target_y < level_.height) {
        for (std::uint16_t x = player_x_; x <= target_x; ++x) {
            if (is_closed_door(x, target_y)) {
                auto& trigger = level_.trigger_tiles[index(x, target_y)];
                trigger = (trigger & 0xff) | 0x3000;
            }
        }
    }
}

void GameplaySession::begin_exit(std::size_t tile) {
    exiting_ = true;
    transition_ticks_ = player_motion_ticks_;
    const auto encoded_direction = static_cast<std::uint8_t>(
        level_.state_tiles[tile] & 0xff);
    switch (encoded_direction) {
    case 1: transition_direction_ = MoveDirection::Up; break;
    case 2: transition_direction_ = MoveDirection::Right; break;
    case 3: transition_direction_ = MoveDirection::Down; break;
    case 4: transition_direction_ = MoveDirection::Left; break;
    default: transition_direction_ = MoveDirection::Right; break;
    }
}

MoveResult GameplaySession::step_transition() {
    if (entering_) {
        if (transition_ticks_ > 0) {
            transition_ticks_ = static_cast<std::uint8_t>(
                transition_ticks_ > kObjectStep ? transition_ticks_ - kObjectStep : 0);
            player_motion_ticks_ = transition_ticks_;
            return MoveResult::Moved;
        }
        if (entrance_steps_remaining_ > 0 && player_x_ + 1 < level_.width) {
            ++player_x_;
            --entrance_steps_remaining_;
            player_motion_direction_ = MoveDirection::Right;
            player_motion_ticks_ = 18;
            transition_ticks_ = 18;
            if (entrance_steps_remaining_ > 0) {
                return MoveResult::Moved;
            }
        }
        entering_ = false;
        if (player_x_ >= 2) {
            close_door(static_cast<std::uint16_t>(player_x_ - 2), player_y_);
        }
        capture_checkpoint();
        return MoveResult::Moved;
    }

    if (transition_ticks_ > 0) {
        transition_ticks_ = static_cast<std::uint8_t>(
            transition_ticks_ > kObjectStep ? transition_ticks_ - kObjectStep : 0);
        player_motion_ticks_ = transition_ticks_;
        return MoveResult::Moved;
    }

    int dx = 0;
    int dy = 0;
    switch (transition_direction_) {
    case MoveDirection::Left: dx = -1; break;
    case MoveDirection::Right: dx = 1; break;
    case MoveDirection::Up: dy = -1; break;
    case MoveDirection::Down: dy = 1; break;
    }
    const auto next_x = static_cast<int>(player_x_) + dx;
    const auto next_y = static_cast<int>(player_y_) + dy;
    if (next_x >= 0 && next_y >= 0 &&
        next_x < static_cast<int>(level_.width) &&
        next_y < static_cast<int>(level_.height)) {
        player_x_ = static_cast<std::uint16_t>(next_x);
        player_y_ = static_cast<std::uint16_t>(next_y);
        player_motion_direction_ = transition_direction_;
        player_motion_ticks_ = 18;
        transition_ticks_ = 18;
        return MoveResult::Moved;
    }
    exiting_ = false;
    completed_ = true;
    return MoveResult::Completed;
}

void GameplaySession::close_door(std::uint16_t x, std::uint16_t y) {
    if (x >= level_.width || y >= level_.height) {
        return;
    }
    auto& trigger = level_.trigger_tiles[index(x, y)];
    if ((trigger & 0xff) == kDoorTrigger) {
        const auto state = trigger >> 8;
        trigger = ((state & ~0xf0) << 8) | kDoorTrigger;
    }
}

void GameplaySession::capture_checkpoint() {
    checkpoint_level_ = level_;
    checkpoint_player_x_ = player_x_;
    checkpoint_player_y_ = player_y_;
    checkpoint_diamonds_collected_ = diamonds_collected_;
    checkpoint_special_collectibles_collected_ = special_collectibles_collected_;
    checkpoint_gold_keys_ = gold_keys_;
    checkpoint_silver_keys_ = silver_keys_;
    checkpoint_special_collectible_markers_ = special_collectible_markers_;
    checkpoint_processed_markers_ = processed_markers_;
    checkpoint_object_motions_ = object_motions_;
    checkpoint_diamond_gate_tile_ = diamond_gate_tile_;
    checkpoint_diamond_gate_remaining_ = diamond_gate_remaining_;
}

}  // namespace dr
