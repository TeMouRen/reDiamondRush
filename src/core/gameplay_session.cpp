#include "core/gameplay_session.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>
#include <vector>

#include "core/chest_rules.hpp"

namespace dr {
namespace {

constexpr std::uint8_t kEmpty = 0xff;
constexpr std::uint8_t kEntrance = 79;
constexpr std::uint8_t kDiamond = 1;
constexpr std::uint8_t kSpecialCollectible = 2;
constexpr std::uint8_t kExitTrigger = 5;
constexpr std::uint8_t kDoorTrigger = 7;
constexpr std::array<std::uint8_t, 3> kDiggableTerrainFramesByWorld{8, 6, 7};
constexpr std::int32_t kRuntimeDoorState = 0x10000;
constexpr std::int32_t kCombatDoorState = 0x20000;
constexpr std::uint8_t kHurtAnimationSteps = 5;
constexpr std::uint8_t kObjectStep = 6;
constexpr std::uint8_t kObjectActivityTicks = 24;
constexpr std::uint8_t kObjectActivityWakeTicks = 48;
constexpr std::uint8_t kRockLandingActivityTicks = 30;
// The original 20 Hz loop advances object pixel offsets by six pixels per tick.
constexpr std::uint8_t kRockFallMotionUnits = 18;
constexpr std::uint8_t kRockRollMotionUnits = 12;
constexpr std::uint8_t kChestNormalOpenSoundTick = 37;
constexpr std::uint8_t kChestNormalRewardTick = 39;
constexpr std::uint8_t kChestNormalEndTick = 67;
constexpr std::uint8_t kChestQuickRewardTick = 23;
constexpr std::uint8_t kChestQuickEndTick = 46;
constexpr std::uint8_t kChestDisplaySteps = 42;
constexpr std::uint64_t kChestQuickWindowMs = 5000;
constexpr std::uint8_t kCommonEffectSteps = 10;
constexpr std::uint8_t kCheckpointEffectSteps = 22;
constexpr std::uint8_t kTerrainEffectSteps = 8;
constexpr std::uint8_t kEnemyDeathEffectSteps = 14;
// gen0.f[3], animation 0 has durations 2+2+1+1+2+2+2 in the source asset.
constexpr std::uint8_t kMineAnimationSteps = 12;
constexpr std::uint8_t kHookStep = 6;
constexpr std::uint8_t kHookMotionUnits = 18;
constexpr std::uint8_t kUnlockCommitStep = 2;
constexpr std::uint8_t kUnlockAnimationSteps = 12;
constexpr std::uint8_t kUpStrikeAnimationSteps = 11;
constexpr std::uint8_t kHorizontalStrikeAnimationSteps = 12;
constexpr std::uint8_t kIceProjectileStep = 12;
constexpr std::uint8_t kIceProjectileSpawnOffset = 18;
constexpr std::uint8_t kIceProjectileImpactSteps = 14;
constexpr std::uint32_t kFrozenAppearanceMask = 0x0fc00000u;
constexpr std::uint32_t kFrozenOriginalBase43 = 0x10000000u;
constexpr std::uint8_t kFrozenPlayerAppearance = 33;

constexpr std::pair<int, int> ice_direction_delta(std::uint8_t direction) noexcept {
    switch (direction) {
    case 1: return {0, -1};
    case 2: return {1, 0};
    case 3: return {0, 1};
    case 4: return {-1, 0};
    default: return {0, 0};
    }
}

constexpr std::uint8_t ice_wasp_animation_duration(std::uint8_t animation) noexcept {
    switch (animation) {
    case 0:
    case 1:
    case 2:
    case 3:
        return 14;
    case 4:
    case 5:
    case 6:
    case 7:
        return 8;
    case 8:
    case 9:
    case 15:
    case 16:
    case 17:
        return 1;
    case 10:
    case 11:
        return 4;
    default:
        return 1;
    }
}

bool is_contact_enemy(std::uint8_t base) noexcept {
    return base == 19 || base == 43 || base == 45 || base == 46 || base == 49;
}

bool is_crushable_enemy(std::uint8_t base) noexcept {
    // cGame.method_351() has one additional rock-only target (base 11).
    // It remains a solid tile for hero movement, so it must not be folded
    // into is_contact_enemy().
    return base == 11 || is_contact_enemy(base);
}

bool is_rock_support(std::uint8_t base) noexcept {
    // cGame.method_344(): only these falling-object bases can support a
    // horizontal roll. Base 47 is updated by method_351(), but it is not a
    // roll support tile.
    return base == 0 || base == 1 || base == 8 || base == 9;
}

std::uint8_t diggable_terrain_frames(std::uint8_t world_index) noexcept {
    if (world_index >= kDiggableTerrainFramesByWorld.size()) {
        return kDiggableTerrainFramesByWorld.front();
    }
    return kDiggableTerrainFramesByWorld[world_index];
}

}  // namespace

GameplaySession::GameplaySession(
    WorldLevel level,
    bool play_door_transitions,
    std::uint8_t max_health,
    std::uint8_t tool_state,
    std::uint8_t player_lives)
    : level_(std::move(level)),
      max_health_(std::max<std::uint8_t>(1, max_health)),
      tool_state_(tool_state),
      lives_(player_lives),
      play_door_transitions_(play_door_transitions) {
    health_ = max_health_;
    normalize_loaded_level();
    initialize_combat_gates();
    initialize_ice_lasers();
    rebuild_linked_door_states();
    object_motions_.assign(level_.tile_count(), {});
    object_activity_ticks_.assign(level_.tile_count(), 0);
    // cGame.method_296() starts field_336 at zero and enables it per object
    // type. Keep the initialization table explicit instead of waking every
    // map cell, because method_304 uses this timer as its dispatch gate.
    for (std::size_t tile = 0; tile < level_.tile_count(); ++tile) {
        switch (level_.base_tiles[tile]) {
        case 0:
        case 1:
        case 2:
        case 4:
        case 5:
        case 6:
        case 7:
        case 8:
        case 11:
        case 19:
        case 22:
        case 23:
        case 43:
        case 47:
        case 49:
            object_activity_ticks_[tile] = kObjectActivityWakeTicks;
            break;
        case 14:
        case 28:
        case 44:
        case 45:
        case 46:
            object_activity_ticks_[tile] = kObjectActivityTicks;
            break;
        default:
            break;
        }
    }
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
    capture_checkpoint(false);
}

MoveResult GameplaySession::move(MoveDirection direction) {
    if (completed_) {
        return MoveResult::Completed;
    }
    if (dead_) {
        return MoveResult::Died;
    }
    push_attempted_ = false;
    if (player_frozen_) {
        consume_freeze_input(direction);
        return MoveResult::Moved;
    }
    if (entering_ || exiting_ || chest_tile_ || action_active_) {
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
    const auto source_x = player_x_;
    const auto source_y = player_y_;

    bool pushed = false;
    const auto target_index = index(static_cast<std::uint16_t>(target_x),
                                    static_cast<std::uint16_t>(target_y));
    const auto target_base = level_.base_tiles[target_index];
    if (is_contact_enemy(target_base)) {
        // The handset collision loop lets the hero pass through a creature
        // during the post-hit invulnerability window. The creature remains in
        // the map; only the hero's collision is temporarily non-solid.
        if (invulnerability_ticks_ > 0 ||
            !enemy_contact_damage_active(
                target_base,
                level_.state_tiles[target_index])) {
            player_x_ = static_cast<std::uint16_t>(target_x);
            player_y_ = static_cast<std::uint16_t>(target_y);
            player_motion_ticks_ = 18;
            player_motion_started_tick_ = world_ticks_ + 1;
            player_motion_direction_ = direction;
            wake_object_physics_near(source_x, source_y);
            wake_object_physics_near(player_x_, player_y_);
            return MoveResult::Moved;
        }
        if (enemy_contact_damage_active(
                target_base,
                level_.state_tiles[target_index])) {
            return apply_damage(1) ? MoveResult::Died : MoveResult::Damaged;
        }
        return MoveResult::Blocked;
    }
    if (is_pushable(target_base)) {
        pushed = try_push(target_x, target_y, dx, dy);
        if (!pushed) {
            push_attempted_ = dx != 0;
            return MoveResult::Blocked;
        }
    } else {
        // In cGame.a(...), an empty target is still blocked for horizontal
        // movement when the cell directly below it contains a vertically
        // falling ordinary rock. The falling rock owns that one-cell landing
        // approach, so the hero cannot stand above it before it settles.
        const auto below_target_is_falling_rock =
            dx != 0 && target_base == kEmpty &&
            in_bounds(target_x, target_y + 1) &&
            level_.base_tiles[index(
                static_cast<std::uint16_t>(target_x),
                static_cast<std::uint16_t>(target_y + 1))] == 0 &&
            (level_.state_tiles[index(
                static_cast<std::uint16_t>(target_x),
                static_cast<std::uint16_t>(target_y + 1))] & 7) == 3;
        if (!can_enter(target_x, target_y) || below_target_is_falling_rock) {
            return MoveResult::Blocked;
        }
    }

    player_x_ = static_cast<std::uint16_t>(target_x);
    player_y_ = static_cast<std::uint16_t>(target_y);
    player_motion_ticks_ = 18;
    player_motion_started_tick_ = world_ticks_ + 1;
    player_motion_direction_ = direction;
    // Leaving a tile can uncover the support/roll side of a boulder. The
    // handset wakes the old and new player neighborhoods for that transition;
    // waking only the destination leaves an upper rock dormant one tile behind.
    wake_object_physics_near(source_x, source_y);
    wake_object_physics_near(player_x_, player_y_);
    static_cast<void>(dig_at_player());
    bool collected = false;
    const auto player_tile = index(player_x_, player_y_);
    const auto player_trigger_value = level_.trigger_tiles[player_tile];
    const auto player_trigger = player_trigger_value & 0xff;
    const auto closed_chest = (player_trigger == 14 || player_trigger == 33) &&
        (player_trigger_value >> 8) == 0;
    if (closed_chest) {
        if (!chest_tile_) {
            chest_tile_ = player_tile;
            chest_ticks_ = 0;
            chest_search_animation_ = 40;
            chest_search_started_ = false;
            chest_open_sound_played_ = false;
            chest_reward_collected_ = false;
            chest_displaying_reward_ = false;
            chest_reward_base_.reset();
        }
    } else {
        collected = collect_at_player();
    }
    if ((level_.trigger_tiles[player_tile] & 0xff) == 26) {
        activate_combat_gate(player_tile);
    }
    const auto player_trigger_after_move = level_.trigger_tiles[player_tile];
    if ((player_trigger_after_move & 0xff) == 4) {
        const auto checkpoint_order = static_cast<std::uint16_t>(
            std::max(0, player_trigger_after_move >> 8));
        if (checkpoint_order >= next_checkpoint_order_) {
            next_checkpoint_order_ = static_cast<std::uint16_t>(checkpoint_order + 1u);
            capture_checkpoint();
        }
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

bool GameplaySession::activate(MoveDirection direction) {
    if (player_frozen_) {
        consume_freeze_input(std::nullopt);
        return true;
    }
    if (completed_ || dead_ || entering_ || exiting_ || chest_tile_ ||
        player_motion_ticks_ > 0 || action_active_) {
        return false;
    }
    const auto tile = index(player_x_, player_y_);
    if (player_x_ != checkpoint_player_x_ || player_y_ != checkpoint_player_y_ ||
        (level_.trigger_tiles[tile] & 0xff) != 4) {
        if (tool_state_ == 0) {
            return false;
        }
        if (tool_state_ >= 2) {
            if (const auto hook_direction = find_hook_direction(direction)) {
                begin_hook(*hook_direction);
                return true;
            }
        }
        const auto strike_direction = find_strike_enemy_direction(direction);
        action_kind_ = ActionKind::Strike;
        action_active_ = true;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_direction_ = strike_direction.value_or(direction);
        action_animation_ = action_direction_ == MoveDirection::Up ? 13u :
            action_direction_ == MoveDirection::Right ? 14u :
            action_direction_ == MoveDirection::Down ? 15u : 16u;
        return true;
    }
    restore_checkpoint_with_effect();
    pending_events_.push_back(GameplayEvent::Checkpoint);
    return true;
}

MoveResult GameplaySession::step() {
    return step((world_ticks_ + 1) * 50);
}

MoveResult GameplaySession::step(std::uint64_t now_ms) {
    if (completed_) {
        return MoveResult::Completed;
    }
    if (dead_) {
        return MoveResult::Died;
    }
    current_time_ms_ = now_ms;
    ++world_ticks_;
    advance_effects();
    static_cast<void>(step_linked_doors());
    if (invulnerability_ticks_ > 0) {
        --invulnerability_ticks_;
    }
    if (hurt_ticks_ > 0) {
        --hurt_ticks_;
    }
    if (entering_ || exiting_) {
        return step_transition();
    }
    if (player_motion_ticks_ <= 6) {
        static_cast<void>(try_unlock_adjacent_lock());
    }
    const auto advance_player_motion = [this]() {
        if (player_motion_ticks_ == 0) {
            player_motion_started_tick_.reset();
            return;
        }
        if (player_motion_started_tick_ &&
            *player_motion_started_tick_ == world_ticks_) {
            player_motion_started_tick_.reset();
            return;
        }
        player_motion_ticks_ = static_cast<std::uint8_t>(
            player_motion_ticks_ > 6 ? player_motion_ticks_ - 6 : 0);
        if (player_motion_ticks_ == 0) {
            player_motion_started_tick_.reset();
        }
    };
    if (action_active_) {
        const auto action_was_hook = action_kind_ == ActionKind::Hook;
        static_cast<void>(step_action());
        // cGame.method_263() finishes the pull and clears its hook state at
        // the end of this frame. The ordinary map scan starts on the next
        // 20 Hz frame, so a freshly pulled boulder cannot roll again here.
        if (!action_was_hook || action_active_) {
            static_cast<void>(settle_world());
        }
        advance_player_motion();
        return dead_ ? MoveResult::Died : MoveResult::Moved;
    }
    if (chest_tile_) {
        const auto collected = step_chest();
        static_cast<void>(settle_world());
        advance_player_motion();
        if (dead_) {
            return MoveResult::Died;
        }
        return collected ? MoveResult::Collected : MoveResult::Moved;
    }
    static_cast<void>(settle_world());
    advance_player_motion();
    return dead_ ? MoveResult::Died : MoveResult::Moved;
}

void GameplaySession::suicide() {
    if (dead_ || completed_) {
        return;
    }
    health_ = 0;
    hurt_ticks_ = kHurtAnimationSteps;
    invulnerability_ticks_ = 0;
    pending_events_.push_back(GameplayEvent::HeroHurt);
    dead_ = true;
    if (lives_ > 0) {
        --lives_;
    }
}

void GameplaySession::restore_checkpoint() {
    level_ = checkpoint_level_;
    player_x_ = checkpoint_player_x_;
    player_y_ = checkpoint_player_y_;
    next_checkpoint_order_ = checkpoint_next_checkpoint_order_;
    diamonds_collected_ = checkpoint_diamonds_collected_;
    special_collectibles_collected_ = checkpoint_special_collectibles_collected_;
    gold_keys_ = checkpoint_gold_keys_;
    silver_keys_ = checkpoint_silver_keys_;
    special_collectible_markers_ = checkpoint_special_collectible_markers_;
    processed_markers_ = checkpoint_processed_markers_;
    object_motions_ = checkpoint_object_motions_;
    object_activity_ticks_ = checkpoint_object_activity_ticks_;
    if (object_activity_ticks_.size() != level_.tile_count()) {
        object_activity_ticks_.assign(level_.tile_count(), 0);
    }
    ice_beams_ = checkpoint_ice_beams_;
    diamond_gate_tile_ = checkpoint_diamond_gate_tile_;
    diamond_gate_remaining_ = checkpoint_diamond_gate_remaining_;
    color_switch_progress_ = checkpoint_color_switch_progress_;
    color_switch_direction_ = checkpoint_color_switch_direction_;
    combat_gate_remaining_ = checkpoint_combat_gate_remaining_;
    active_combat_gate_ = checkpoint_active_combat_gate_;
    color_switch_advanced_tick_ = world_ticks_;
    health_ = max_health_;
    invulnerability_ticks_ = 0;
    hurt_ticks_ = 0;
    crush_ticks_ = 0;
    player_motion_ticks_ = 0;
    player_motion_started_tick_.reset();
    player_frozen_ = false;
    freeze_inputs_remaining_ = 0;
    freeze_offset_x_ = 0;
    freeze_offset_y_ = 0;
    chest_tile_.reset();
    chest_ticks_ = 0;
    chest_search_animation_ = 40;
    chest_search_started_ = false;
    chest_open_sound_played_ = false;
    chest_reward_collected_ = false;
    chest_displaying_reward_ = false;
    chest_reward_base_.reset();
    last_chest_search_end_ms_.reset();
    action_active_ = false;
    action_kind_ = ActionKind::None;
    action_hit_applied_ = false;
    action_ticks_ = 0;
    action_animation_ = 0;
    unlock_tile_.reset();
    hook_phase_ = HookPhase::None;
    hook_progress_ = 0;
    hook_distance_ = 0;
    hook_target_original_state_ = -1;
    effects_.clear();
    pending_events_.clear();
    world_settle_tick_.reset();
    rock_physics_tick_.reset();
    entering_ = false;
    exiting_ = false;
    entrance_steps_remaining_ = 0;
    transition_ticks_ = 0;
    completed_ = false;
    dead_ = false;
}

void GameplaySession::restore_checkpoint_with_effect() {
    restore_checkpoint();
    spawn_effect(
        GameplayEffectKind::Common,
        player_x_,
        player_y_,
        5,
        kCheckpointEffectSteps);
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

std::uint16_t GameplaySession::next_checkpoint_order() const noexcept {
    return next_checkpoint_order_;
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

const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
GameplaySession::immediate_processed_markers() const noexcept {
    return immediate_processed_markers_;
}

const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
GameplaySession::immediate_saved_markers() const noexcept {
    return immediate_saved_markers_;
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

std::uint8_t GameplaySession::max_health() const noexcept {
    return max_health_;
}

std::uint8_t GameplaySession::tool_state() const noexcept {
    return tool_state_;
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

bool GameplaySession::push_attempted() const noexcept {
    return push_attempted_;
}

const std::vector<ObjectMotionState>& GameplaySession::object_motions() const noexcept {
    return object_motions_;
}

std::uint8_t GameplaySession::object_activity_ticks(
    std::uint16_t x,
    std::uint16_t y) const noexcept {
    if (x >= level_.width || y >= level_.height) {
        return 0;
    }
    return object_activity_ticks_[index(x, y)];
}

const std::vector<GameplayEffectState>& GameplaySession::effects() const noexcept {
    return effects_;
}

const std::vector<IceBeamState>& GameplaySession::ice_beams() const noexcept {
    return ice_beams_;
}

bool GameplaySession::player_frozen() const noexcept {
    return player_frozen_;
}

std::uint8_t GameplaySession::freeze_inputs_remaining() const noexcept {
    return freeze_inputs_remaining_;
}

std::int8_t GameplaySession::freeze_offset_x() const noexcept {
    return freeze_offset_x_;
}

std::int8_t GameplaySession::freeze_offset_y() const noexcept {
    return freeze_offset_y_;
}

std::vector<GameplayEvent> GameplaySession::take_events() {
    auto events = std::move(pending_events_);
    pending_events_.clear();
    return events;
}

bool GameplaySession::chest_opening() const noexcept {
    return chest_tile_.has_value();
}

bool GameplaySession::chest_searching() const noexcept {
    return chest_tile_.has_value() && chest_search_started_ &&
        !chest_displaying_reward_ &&
        player_motion_ticks_ == 0;
}

bool GameplaySession::chest_displaying_reward() const noexcept {
    return chest_tile_.has_value() && chest_displaying_reward_;
}

std::uint8_t GameplaySession::chest_action_ticks() const noexcept {
    return chest_ticks_;
}

std::uint8_t GameplaySession::chest_search_animation() const noexcept {
    return chest_search_animation_;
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

bool GameplaySession::actioning() const noexcept {
    return action_active_;
}

bool GameplaySession::hooking() const noexcept {
    return action_active_ && action_kind_ == ActionKind::Hook;
}

std::uint8_t GameplaySession::action_ticks() const noexcept {
    return action_ticks_;
}

std::uint8_t GameplaySession::action_animation() const noexcept {
    return action_animation_;
}

MoveDirection GameplaySession::action_direction() const noexcept {
    return action_direction_;
}

std::uint64_t GameplaySession::world_ticks() const noexcept {
    return world_ticks_;
}

std::uint8_t GameplaySession::color_switch_progress() const noexcept {
    return color_switch_progress_;
}

std::int8_t GameplaySession::color_switch_direction() const noexcept {
    return color_switch_direction_;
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
    mix(static_cast<std::uint8_t>(next_checkpoint_order_));
    mix(static_cast<std::uint8_t>(next_checkpoint_order_ >> 8));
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
    mix(max_health_);
    mix(tool_state_);
    mix(level_.world_index);
    mix(invulnerability_ticks_);
    mix(hurt_ticks_);
    mix(crush_ticks_);
    mix(player_motion_ticks_);
    const auto motion_start_delta = player_motion_started_tick_
        ? static_cast<std::uint8_t>(
            *player_motion_started_tick_ >= world_ticks_
                ? std::min<std::uint64_t>(
                    *player_motion_started_tick_ - world_ticks_, 255)
                : 0)
        : static_cast<std::uint8_t>(0xff);
    mix(motion_start_delta);
    mix(static_cast<std::uint8_t>(player_frozen_));
    mix(freeze_inputs_remaining_);
    mix(static_cast<std::uint8_t>(freeze_offset_x_));
    mix(static_cast<std::uint8_t>(freeze_offset_y_));
    mix(static_cast<std::uint8_t>(chest_search_started_));
    mix(static_cast<std::uint8_t>(chest_open_sound_played_));
    mix(static_cast<std::uint8_t>(chest_reward_collected_));
    mix(static_cast<std::uint8_t>(chest_displaying_reward_));
    mix(chest_ticks_);
    mix(chest_search_animation_);
    mix(chest_reward_base_.value_or(kEmpty));
    mix(static_cast<std::uint8_t>(action_active_));
    mix(static_cast<std::uint8_t>(action_kind_));
    mix(static_cast<std::uint8_t>(action_hit_applied_));
    mix(action_ticks_);
    mix(action_animation_);
    mix(static_cast<std::uint8_t>(action_direction_));
    mix(static_cast<std::uint8_t>(unlock_tile_.value_or(level_.tile_count())));
    mix(static_cast<std::uint8_t>(active_combat_gate_));
    for (const auto remaining : combat_gate_remaining_) {
        mix(remaining);
    }
    mix(static_cast<std::uint8_t>(hook_phase_));
    mix(static_cast<std::uint8_t>(hook_tip_x_));
    mix(static_cast<std::uint8_t>(hook_target_x_));
    mix(static_cast<std::uint8_t>(hook_target_y_));
    mix(hook_progress_);
    mix(static_cast<std::uint8_t>(hook_distance_));
    const auto chest_search_elapsed = last_chest_search_end_ms_
        ? static_cast<std::uint8_t>(std::min<std::uint64_t>(
            current_time_ms_ >= *last_chest_search_end_ms_
                ? current_time_ms_ - *last_chest_search_end_ms_
                : kChestQuickWindowMs,
            kChestQuickWindowMs) / 50)
        : static_cast<std::uint8_t>(0xff);
    mix(chest_search_elapsed);
    mix(static_cast<std::uint8_t>(world_ticks_ % 90));
    mix(color_switch_progress_);
    mix(static_cast<std::uint8_t>(color_switch_direction_));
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
    for (const auto activity : object_activity_ticks_) {
        mix(activity);
    }
    for (const auto& beam : ice_beams_) {
        for (const auto value : {beam.left_x, beam.right_x, beam.row_y}) {
            mix(static_cast<std::uint8_t>(value));
            mix(static_cast<std::uint8_t>(value >> 8));
        }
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
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    const auto trigger_value = level_.trigger_tiles[tile];
    const auto trigger = static_cast<std::uint8_t>(trigger_value & 0xff);
    // cGame.method_310(): this predicate is used by movable-object
    // interactions, not by the rock dispatcher (method_309()).
    return trigger != 14 && trigger != 33 && trigger != 4 && trigger != 32 &&
        (trigger != 7 || ((trigger_value >> 8) & 0xf0) != 0);
}

bool GameplaySession::can_rock_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    // cGame.method_309() is the rock/diamond destination test. It is
    // deliberately different from method_310(), which is used by the
    // player's movable-object interactions: ordinary rocks may enter a
    // normal empty tile even when its linked door state is still closed.
    const auto trigger_code = static_cast<std::uint8_t>(
        level_.trigger_tiles[tile] & 0xff);
    return trigger_code != 14 && trigger_code != 33 &&
        trigger_code != 5 && trigger_code != 28;
}

bool GameplaySession::can_special_object_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto base = level_.base_tiles[tile];
    const auto signed_base = static_cast<std::int8_t>(base);
    const auto trigger = static_cast<std::uint8_t>(
        level_.trigger_tiles[tile] & 0xff);
    // cGame.method_308(): this is the broad destination predicate used by
    // the base-47 post-dispatch, not the empty-tile predicates 309/310.
    return signed_base < 80 && signed_base != 30 && signed_base != 10 &&
        signed_base != 37 && signed_base != 34 && signed_base != 35 &&
        trigger != 14 && trigger != 33 &&
        trigger != 15 && trigger != 4 && trigger != 16;
}

bool GameplaySession::step_base47_followup_at(
    std::uint16_t x,
    std::uint16_t y) {
    if (x >= level_.width || y == 0 || y + 1 >= level_.height) {
        return false;
    }
    const auto source = index(x, y);
    if (level_.base_tiles[source] != 47) {
        return false;
    }
    const auto state = level_.state_tiles[source];
    const auto above_y = static_cast<int>(y) - 1;
    if ((state & 7) != 0 || !in_bounds(x, above_y)) {
        return false;
    }
    const auto above = index(x, static_cast<std::uint16_t>(above_y));
    const auto trigger = static_cast<std::uint8_t>(
        level_.trigger_tiles[above] & 0xff);
    if (trigger == 35 || !can_special_object_enter(x, above_y)) {
        return false;
    }
    const auto below = index(x, static_cast<std::uint16_t>(y + 1));
    if (level_.base_tiles[below] == kEmpty) {
        return false;
    }
    // cGame.method_311() writes field_332/335/336 only. It does not create
    // a base object at the target tile, and it runs in the same map pass as
    // method_351() for the current base-47 cell.
    level_.trigger_tiles[above] = 35;
    object_motions_[above].progress = kRockFallMotionUnits;
    object_activity_ticks_[above] = kObjectActivityTicks;
    return true;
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
    if (action_active_) {
        return false;
    }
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
        action_kind_ = ActionKind::Unlock;
        action_active_ = true;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_direction_ = dx > 0 ? MoveDirection::Right : MoveDirection::Left;
        action_animation_ = dx > 0 ? 18u : 17u;
        unlock_tile_ = tile;
        return true;
    }
    return false;
}

bool GameplaySession::commit_unlock_action() {
    if (!unlock_tile_ || *unlock_tile_ >= level_.tile_count()) {
        return false;
    }
    auto& trigger = level_.trigger_tiles[*unlock_tile_];
    const auto code = static_cast<std::uint8_t>(trigger & 0xff);
    if (code != 8 && code != 9) {
        return false;
    }
    auto state = trigger >> 8;
    if (state < 0 || (state & 0x100) != 0) {
        return false;
    }
    auto& keys = code == 9 ? gold_keys_ : silver_keys_;
    if (keys == 0) {
        return false;
    }
    --keys;
    const auto lock_id = static_cast<std::uint8_t>(state & 0xff);
    state |= 0x100;
    trigger = (state << 8) | code;
    refresh_linked_doors(lock_id);
    return true;
}

void GameplaySession::refresh_linked_doors(std::uint8_t lock_id) {
    std::uint8_t remaining = 0;
    for (const auto trigger : level_.trigger_tiles) {
        const auto code = static_cast<std::uint8_t>(trigger & 0xff);
        const auto state = trigger >> 8;
        if ((code != 6 && code != 8 && code != 9) || state < 0 ||
            static_cast<std::uint8_t>(state & 0xff) != lock_id ||
            (state & 0x100) != 0) {
            continue;
        }
        if (remaining < 15) {
            ++remaining;
        }
    }

    for (auto& trigger : level_.trigger_tiles) {
        if ((trigger & 0xff) != kDoorTrigger) {
            continue;
        }
        auto state = trigger >> 8;
        if (state < 0 ||
            static_cast<std::uint8_t>((state >> 8) & 0xff) != lock_id) {
            continue;
        }
        const auto old_remaining = static_cast<std::uint8_t>(state & 0x0f);
        auto phase = static_cast<std::int32_t>(state & 0xf0);
        if (remaining < old_remaining && phase == 0) {
            pending_events_.push_back(GameplayEvent::Working);
        }
        if (remaining == 0) {
            if (phase == 0) {
                phase = 0x10;
                set_linked_lock_animation(lock_id, true);
            }
        } else if (remaining > old_remaining && phase != 0) {
            phase = 0;
            set_linked_lock_animation(lock_id, false);
            pending_events_.push_back(GameplayEvent::DoorClose);
        }
        state = kRuntimeDoorState |
            (static_cast<std::int32_t>(lock_id) << 8) |
            phase |
            remaining;
        trigger = (state << 8) | kDoorTrigger;
    }
}

bool GameplaySession::step_linked_doors() {
    if (world_ticks_ % 3u != 0) {
        return false;
    }
    bool changed = false;
    for (auto& trigger : level_.trigger_tiles) {
        if ((trigger & 0xff) != kDoorTrigger) {
            continue;
        }
        auto state = trigger >> 8;
        const auto phase = state & 0xf0;
        if (phase != 0x10 && phase != 0x20) {
            continue;
        }
        const auto next_phase = phase + 0x10;
        state = (state & ~0xf0) | next_phase;
        trigger = (state << 8) | kDoorTrigger;
        if (next_phase == 0x30 && (state & kCombatDoorState) == 0) {
            set_linked_lock_animation(
                static_cast<std::uint8_t>((state >> 8) & 0xff),
                false);
        }
        changed = true;
    }
    return changed;
}

void GameplaySession::set_linked_lock_animation(
    std::uint8_t lock_id,
    bool active) {
    for (auto& trigger : level_.trigger_tiles) {
        const auto code = static_cast<std::uint8_t>(trigger & 0xff);
        if (code != 8 && code != 9) {
            continue;
        }
        auto state = trigger >> 8;
        if (state < 0 || static_cast<std::uint8_t>(state & 0xff) != lock_id) {
            continue;
        }
        state = active ? state | 0x200 : state & ~0x200;
        trigger = (state << 8) | code;
    }
}

bool GameplaySession::try_push(int x, int y, int dx, int dy) {
    if (dx == 0 || dy != 0) {
        return false;
    }
    // A handset push is committed only while the hero is standing still.
    // Keeping this guard in the session as well as Runtime prevents direct
    // callers from chaining a second push through the first motion frame.
    if (player_motion_ticks_ > 0) {
        return false;
    }
    const auto source = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (object_motions_[source].progress > 0) {
        return false;
    }

    // The handset spends six input ticks preparing a push. An unsupported
    // rock begins falling during that delay, so it cannot be pushed through
    // the air on the next input. This port commits discrete moves, therefore
    // the equivalent support check has to happen here.
    const auto support_y = y + 1;
    if (!in_bounds(x, support_y)) {
        return false;
    }
    const auto support = index(
        static_cast<std::uint16_t>(x),
        static_cast<std::uint16_t>(support_y));
    if (level_.base_tiles[support] == kEmpty && !is_closed_door(x, support_y)) {
        return false;
    }
    if (is_contact_enemy(level_.base_tiles[support]) &&
        (level_.trigger_tiles[support] & 0xff) != 35) {
        return false;
    }
    const int destination_x = x + dx;
    const int destination_y = y + dy;
    if (!can_accept_object(destination_x, destination_y) ||
        (static_cast<std::uint16_t>(destination_x) == player_x_ &&
         static_cast<std::uint16_t>(destination_y) == player_y_)) {
        return false;
    }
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
    if (world_settle_tick_ && *world_settle_tick_ == world_ticks_) {
        return false;
    }
    world_settle_tick_ = world_ticks_;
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
    changed = step_breakable_objects(min_x, max_x, min_y, max_y) || changed;
    changed = step_tibet_ice_traps() || changed;
    changed = step_falling_icicles() || changed;
    changed = step_mines() || changed;
    changed = step_sword_knights() || changed;
    changed = step_retractable_spikes() || changed;
    changed = step_pressure_switches() || changed;
    changed = step_color_switch() || changed;
    changed = step_ice_lasers() || changed;
    changed = step_ice_wasps() || changed;
    changed = step_ice_projectiles() || changed;
    if (dead_) {
        return true;
    }
    const auto advance_rock_physics = !rock_physics_tick_ ||
        *rock_physics_tick_ != world_ticks_;
    if (advance_rock_physics) {
        rock_physics_tick_ = world_ticks_;
    const auto is_player_tile = [this](int x, int y) noexcept {
        return in_bounds(x, y) &&
            static_cast<std::uint16_t>(x) == player_x_ &&
            static_cast<std::uint16_t>(y) == player_y_;
    };
    const auto can_falling_object_enter = [this, &is_player_tile](int x, int y) {
        return can_rock_enter(x, y) && !is_player_tile(x, y);
    };
    const auto object_motion_step = [this](
        std::size_t source,
        std::uint8_t progress) noexcept {
        const auto trigger_code = static_cast<std::uint8_t>(
            level_.trigger_tiles[source] & 0xff);
        const auto state = level_.state_tiles[source];
        // cGame.bn() slows a vertically falling object on trigger 6 after
        // the first 6 pixels. The 12 remaining pixels are the visible
        // pressure-plate approach and advance by aS & 1 (0/1 pixel per
        // handset frame), not by the normal six-pixel world step.
        if (trigger_code == 6 && (state & 7) == 3 && progress <= 12) {
            return static_cast<std::uint8_t>(world_ticks_ & 1u);
        }
        return kObjectStep;
    };
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto source = index(x, y);
            if (!is_falling(level_.base_tiles[source]) || y + 1 >= level_.height) {
                continue;
            }
            auto& activity_ticks = object_activity_ticks_[source];
            if (activity_ticks == 0) {
                // The original map pass only visits tiles whose field_336
                // timer was woken by a nearby interaction or object move.
                continue;
            }
            activity_ticks = activity_ticks > kObjectStep
                ? static_cast<std::uint8_t>(activity_ticks - kObjectStep)
                : 0;
            if (player_frozen_ && x == player_x_ && y == player_y_) {
                continue;
            }
            if (is_hook_target(source)) {
                changed = true;
                continue;
            }

            // cGame.bn() runs rocks and ordinary diamonds through the same
            // fall/side-roll state machine. They may only start a side roll
            // when another falling object supports them; solid terrain is
            // support, not a reason to slide sideways across the level.
            if (level_.base_tiles[source] == 0 ||
                level_.base_tiles[source] == kDiamond) {
                const auto falling_base = level_.base_tiles[source];
                auto& falling_state = level_.state_tiles[source];
                auto& motion = object_motions_[source];

                // During the source-side roll preparation the rock stays in
                // its original tile.  Moving it to the diagonal destination
                // before this counter completes is what caused the old port
                // to skip tiles and overlap stacked rocks.
                if (motion.phase == ObjectMotionPhase::RollPrepLeft ||
                    motion.phase == ObjectMotionPhase::RollPrepRight) {
                    const auto roll_dx = motion.phase ==
                            ObjectMotionPhase::RollPrepLeft
                        ? -1
                        : 1;
                    const auto side_x = static_cast<int>(x) + roll_dx;
                    const auto side_free = can_falling_object_enter(side_x, y);
                    const auto diagonal_free = can_falling_object_enter(
                        side_x, static_cast<int>(y) + 1);
                    const auto below_free = can_falling_object_enter(
                        x, static_cast<int>(y) + 1);
                    if (below_free) {
                        // method_351 keeps the roll marker while its existing
                        // field_335 counter is still positive. It clears the
                        // marker and direction bits only on the zero frame.
                        motion.progress = motion.progress > kObjectStep
                            ? static_cast<std::uint8_t>(
                                  motion.progress - kObjectStep)
                            : 0;
                        if (motion.progress == 0) {
                            falling_state = (falling_state & ~0x200) & ~7;
                            motion.phase = ObjectMotionPhase::Idle;
                        } else {
                            motion.phase = ObjectMotionPhase::FallDown;
                        }
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                        continue;
                    }
                    if (side_free && diagonal_free) {
                        if (motion.progress >= kObjectStep ||
                            (world_ticks_ & 3u) == 0) {
                            motion.progress = static_cast<std::uint8_t>(
                                std::min<unsigned int>(12u, motion.progress + 1u));
                        }
                        if (motion.progress >= 12) {
                            // method_351 clears only the side-roll marker at
                            // the transfer point. The 0x400/0x800 angle bits
                            // survive onto the destination and are advanced
                            // on the progress-12 and progress-0 frames.
                            falling_state = (falling_state & ~0x200) | 3;
                            const auto destination = index(
                                static_cast<std::uint16_t>(side_x),
                                static_cast<std::uint16_t>(y + 1));
                            move_object(
                                source,
                                destination,
                                roll_dx < 0
                                    ? ObjectMotionPhase::RollDownLeft
                                    : ObjectMotionPhase::RollDownRight,
                                12,
                                1);
                            level_.state_tiles[destination] =
                                (level_.state_tiles[destination] & ~7) | 3;
                            changed = true;
                            continue;
                        }
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                        continue;
                    }

                    motion.progress = motion.progress > kObjectStep
                        ? static_cast<std::uint8_t>(motion.progress - kObjectStep)
                        : 0;
                    if (motion.progress == 0) {
                        motion.phase = ObjectMotionPhase::Idle;
                        falling_state = (falling_state & ~0x200) & ~7;
                    } else {
                        motion.phase = ObjectMotionPhase::FallDown;
                    }
                    activity_ticks = kObjectActivityTicks;
                    changed = true;
                    continue;
                }

                if (motion.progress > 0) {
                    const auto phase = motion.phase;
                    const auto previous_progress = motion.progress;
                    const auto progress_step = object_motion_step(
                        source, motion.progress);
                    motion.progress = static_cast<std::uint8_t>(
                        motion.progress > progress_step
                            ? motion.progress - progress_step
                            : 0);
                    const auto downward_landing =
                        (phase == ObjectMotionPhase::FallDown ||
                         phase == ObjectMotionPhase::RollDownLeft ||
                         phase == ObjectMotionPhase::RollDownRight) &&
                        motion.progress == 0 && (falling_state & 7) == 3;
                    if ((phase == ObjectMotionPhase::RollDownLeft ||
                         phase == ObjectMotionPhase::RollDownRight ||
                         (phase == ObjectMotionPhase::FallDown &&
                          (falling_state & 0xc00) != 0)) &&
                        (previous_progress == 12 || motion.progress == 0)) {
                        const auto next_angle = phase ==
                                ObjectMotionPhase::RollDownRight
                            // method_351 updates the complete state word
                            // before masking the eight-pixel angle field;
                            // the low direction bits therefore participate
                            // in the left-roll borrow.
                            ? (falling_state + 8) & 0x38
                            : (falling_state - 8) & 0x38;
                        falling_state = (falling_state & ~0x38) | next_angle;
                        if (motion.progress == 0) {
                            falling_state &= ~7;
                        }
                    }
                    if (downward_landing) {
                        const auto landing_tile = index(
                            x, static_cast<std::uint16_t>(y + 1));
                        const auto landing_base = level_.base_tiles[landing_tile];
                        // method_351 emits the boulder sound when the
                        // method_309 destination test fails. That test is
                        // about the target trigger too, so an empty tile
                        // carrying a forbidden trigger is still an impact.
                        if ((level_.base_tiles[source] == 0 ||
                             level_.base_tiles[source] == 9) &&
                            !can_rock_enter(x, static_cast<int>(y) + 1)) {
                            pending_events_.push_back(GameplayEvent::Boulder);
                            if (!is_rock_support(landing_base)) {
                                falling_state |= 64;
                            }
                        }
                        falling_state &= ~7;
                    }
                    if (motion.progress == 0) {
                        motion.phase = ObjectMotionPhase::Idle;
                    }
                    activity_ticks = downward_landing
                        ? kRockLandingActivityTicks
                        : kObjectActivityTicks;
                    changed = true;
                    continue;
                }

                const auto below = index(x, static_cast<std::uint16_t>(y + 1));
                if (x == player_x_ && static_cast<std::uint16_t>(y + 1) == player_y_) {
                    activity_ticks = kObjectActivityTicks;
                    if (falling_base == kDiamond) {
                        // The original lets a moving diamond complete its
                        // collision with the hero, but an idle diamond is
                        // supported by the occupied tile above the hero.
                        if (motion.fall_chain > 0 && player_motion_ticks_ == 0) {
                            collect_falling_diamond(source);
                        }
                        changed = true;
                        continue;
                    }
                    motion = {};
                    player_under_pressure = true;
                    if (player_motion_ticks_ == 0 && crush_ticks_ < kCrushGraceSteps) {
                        ++crush_ticks_;
                    }
                    if (crush_ticks_ >= kCrushGraceSteps) {
                        static_cast<void>(apply_damage(max_health_));
                    }
                    changed = true;
                    continue;
                }
                if (falling_base == 0 &&
                    is_crushable_enemy(level_.base_tiles[below]) &&
                    crush_falling_target(below)) {
                    const auto fall_chain = static_cast<std::uint8_t>(
                        std::min(31, static_cast<int>(motion.fall_chain) + 1));
                    move_object(
                        source,
                        below,
                        ObjectMotionPhase::FallDown,
                        kRockFallMotionUnits,
                        fall_chain);
                    changed = true;
                    continue;
                }
                // method_351 uses method_309 for ordinary rocks.  The
                // stricter method_310 rules belong to the separate moving
                // object class and incorrectly make rocks stop on valid
                // trigger tiles such as switches.
                if (can_falling_object_enter(x, static_cast<int>(y) + 1)) {
                    const auto fall_chain = static_cast<std::uint8_t>(
                        std::min(31, static_cast<int>(motion.fall_chain) + 1));
                    move_object(
                        source,
                        below,
                        ObjectMotionPhase::FallDown,
                        kRockFallMotionUnits,
                        fall_chain);
                    changed = true;
                    continue;
                }

                // method_351 only considers a side roll while another
                // falling object supports the rock.  This left-first order
                // is also the order used by the handset code.
                if (is_rock_support(level_.base_tiles[below])) {
                    // method_351 waits for the supporting falling object to
                    // finish its current motion before preparing a side roll.
                    if (object_motions_[below].progress > 0) {
                        continue;
                    }
                    const auto can_prepare_roll = [this, x, y](int dx) {
                        const auto side_x = static_cast<int>(x) + dx;
                        return can_rock_enter(side_x, y) &&
                            can_rock_enter(side_x, static_cast<int>(y) + 1) &&
                            !(static_cast<std::uint16_t>(side_x) == player_x_ &&
                              static_cast<std::uint16_t>(y) == player_y_);
                    };
                    const auto roll_dx = can_prepare_roll(-1)
                        ? -1
                        : can_prepare_roll(1) ? 1 : 0;
                    if (roll_dx != 0) {
                        motion.phase = roll_dx < 0
                            ? ObjectMotionPhase::RollPrepLeft
                            : ObjectMotionPhase::RollPrepRight;
                        motion.progress = static_cast<std::uint8_t>(
                            std::min<unsigned int>(
                                12u,
                                ((falling_state & 0x7000) >> 12) + 1u));
                        motion.fall_chain = 0;
                        falling_state = (falling_state & ~0xe07) |
                            (roll_dx < 0 ? 4 : 2) | 0x200 |
                            (roll_dx < 0 ? 0x800 : 0x400);
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                    }
                }
                continue;
            }

            auto& motion = object_motions_[source];
            const auto run_base47_followup = [this, x, y, source, &changed]() {
                if (level_.base_tiles[source] == 47) {
                    changed = step_base47_followup_at(x, y) || changed;
                }
            };
            if (motion.progress > 0 &&
                motion.phase != ObjectMotionPhase::RollPrepLeft &&
                motion.phase != ObjectMotionPhase::RollPrepRight) {
                const auto progress_step = object_motion_step(
                    source, motion.progress);
                motion.progress = static_cast<std::uint8_t>(
                    motion.progress > progress_step
                        ? motion.progress - progress_step
                        : 0);
                if (motion.progress == 0) {
                    motion.phase = ObjectMotionPhase::Idle;
                }
                activity_ticks = kObjectActivityTicks;
                changed = true;
                run_base47_followup();
                continue;
            }
            const auto below = index(x, static_cast<std::uint16_t>(y + 1));
            if (x == player_x_ && static_cast<std::uint16_t>(y + 1) == player_y_) {
                activity_ticks = kObjectActivityTicks;
                if (level_.base_tiles[source] == kDiamond) {
                    // cGame.bn() collects base 1 only after its movement state
                    // has already entered the downward path. A stationary
                    // diamond directly above the hero is supported by the
                    // occupied tile and must remain in place.
                    if (motion.fall_chain > 0 && player_motion_ticks_ == 0) {
                        collect_falling_diamond(source);
                    }
                    changed = true;
                    run_base47_followup();
                    continue;
                }
                motion = {};
                player_under_pressure = true;
                if (player_motion_ticks_ == 0 && crush_ticks_ < kCrushGraceSteps) {
                    ++crush_ticks_;
                }
                if (crush_ticks_ >= kCrushGraceSteps) {
                    static_cast<void>(apply_damage(max_health_));
                }
                changed = true;
                run_base47_followup();
                continue;
            }
            if (!can_falling_object_enter(x, static_cast<int>(y) + 1)) {
                if (level_.base_tiles[source] == 0 && motion.fall_chain > 0 &&
                    crush_falling_target(below)) {
                    move_object(
                        source,
                        below,
                        ObjectMotionPhase::FallDown,
                        kRockFallMotionUnits,
                        static_cast<std::uint8_t>(
                            std::min(31, static_cast<int>(motion.fall_chain) + 1)));
                    changed = true;
                    run_base47_followup();
                    continue;
                }
                if (!is_rock_support(level_.base_tiles[below])) {
                    motion = {};
                    run_base47_followup();
                    continue;
                }
                int roll_x = -1;
                if (!can_falling_object_enter(static_cast<int>(x) - 1, y) ||
                    !can_falling_object_enter(static_cast<int>(x) - 1,
                        static_cast<int>(y) + 1)) {
                    roll_x = 1;
                }
                if (!can_falling_object_enter(static_cast<int>(x) + roll_x, y) ||
                    !can_falling_object_enter(static_cast<int>(x) + roll_x,
                        static_cast<int>(y) + 1) ||
                    (static_cast<int>(player_x_) == static_cast<int>(x) + roll_x &&
                     player_y_ == y)) {
            if (level_.base_tiles[source] == 0 && motion.fall_chain > 0) {
                        pending_events_.push_back(GameplayEvent::Boulder);
                    }
                    motion = {};
                    run_base47_followup();
                    continue;
                }
                const auto prep_phase = roll_x < 0
                    ? ObjectMotionPhase::RollPrepLeft
                    : ObjectMotionPhase::RollPrepRight;
                if (motion.phase != prep_phase) {
                    motion.phase = prep_phase;
                    // aqVoid() seeds the side-roll counter from the rock state,
                    // then raises it slowly until the diagonal transfer starts.
                    const auto state = level_.state_tiles[source];
                    motion.progress = static_cast<std::uint8_t>(
                        ((state & 0x7000) >> 12) + 1);
                    motion.fall_chain = 0;
                    changed = true;
                    run_base47_followup();
                    continue;
                }
                if (motion.progress < kRockRollMotionUnits) {
                    if (motion.progress < kObjectStep) {
                        if ((world_ticks_ & 3u) == 0) {
                            ++motion.progress;
                        }
                    } else {
                        ++motion.progress;
                    }
                    changed = true;
                    run_base47_followup();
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
                    kRockRollMotionUnits,
                    1);
                changed = true;
                run_base47_followup();
                continue;
            }
            const auto fall_chain = static_cast<std::uint8_t>(
                std::min(31, static_cast<int>(motion.fall_chain) + 1));
            move_object(
                source,
                below,
                ObjectMotionPhase::FallDown,
                kRockFallMotionUnits,
                fall_chain);
            changed = true;
            run_base47_followup();
        }
    }
    }
    if (!player_under_pressure && crush_ticks_ != 0) {
        crush_ticks_ = 0;
        changed = true;
    }
    changed = step_ice_beams() || changed;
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
        if (is_hook_target(source)) {
            changed = true;
            continue;
        }
        auto& state = level_.state_tiles[source];
        if ((state & 0xf8) != 0) {
            if ((world_ticks_ & 3u) == 0) {
                state = (state & ~0xf8) | std::max(0, (state & 0xf8) - 8);
            }
            changed = true;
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
    pending_events_.push_back(GameplayEvent::HeroHurt);
    hurt_ticks_ = kHurtAnimationSteps;
    invulnerability_ticks_ = kDamageInvulnerabilitySteps;
    dead_ = health_ == 0;
    if (dead_ && lives_ > 0) {
        --lives_;
    }
    return dead_;
}

bool GameplaySession::apply_flame_damage() {
    const auto flame = angkor_flame_state(world_ticks_);
    // Frame zero is the emitter's idle pose. It must not leave an invisible hitbox.
    if (flame.animation_frame == 0 || flame.reach == 0) {
        return false;
    }
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto base = level_.base_tiles[index(x, y)];
            if (base != 22 && base != 23) {
                continue;
            }
            const auto direction = base == 22 ? 1 : -1;
            // The original loop checks the emitter tile first, then each active jet tile.
            for (int distance = 0; distance <= flame.reach; ++distance) {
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
    const auto effective_base = static_cast<std::uint8_t>(
        base == 6 && lives_ >= 99 ? 7u : base);
    const auto effect_animation = effective_base == kDiamond || effective_base == 41 ? 3u :
        effective_base == 4 ? 2u : effective_base == 5 ? 1u :
        effective_base == 7 ? 4u : 0u;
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
    } else if (effective_base == 6) {
        ++lives_;
    } else if (effective_base == 7) {
        health_ = max_health_;
    }
    if (from_chest && !chest_reward_reopens_on_level_entry(effective_base)) {
        const auto coordinate = std::pair{
            static_cast<std::uint8_t>(tile % level_.width),
            static_cast<std::uint8_t>(tile / level_.width)};
        if (std::find(processed_markers_.begin(), processed_markers_.end(), coordinate) ==
            processed_markers_.end()) {
            processed_markers_.push_back(coordinate);
        }
        if (chest_reward_removes_marker_immediately(effective_base) &&
            std::find(
                immediate_processed_markers_.begin(),
                immediate_processed_markers_.end(),
                coordinate) == immediate_processed_markers_.end()) {
            immediate_processed_markers_.push_back(coordinate);
        }
        if (chest_reward_saves_immediately(effective_base) &&
            std::find(
                immediate_saved_markers_.begin(),
                immediate_saved_markers_.end(),
                coordinate) == immediate_saved_markers_.end()) {
            immediate_saved_markers_.push_back(coordinate);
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
        chest_search_animation_ = 40;
        chest_search_started_ = false;
        chest_open_sound_played_ = false;
        chest_reward_collected_ = false;
        chest_displaying_reward_ = false;
        chest_reward_base_.reset();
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
            std::min<std::uint8_t>(3, 1 + chest_ticks_ / 5));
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
            chest_reward_base_ = level_.base_tiles[tile];
            // cGame.method_321() enters the separate animation 47 only for
            // tools, world items and the three saved special items. Keys,
            // diamonds, health and lives are shown by the 40/48 chest
            // animation itself and must not extend into animation 47.
            const auto displays_reward = *chest_reward_base_ == 24 ||
                *chest_reward_base_ == 26 || *chest_reward_base_ == 27 ||
                *chest_reward_base_ == 40 || *chest_reward_base_ == 42 ||
                (*chest_reward_base_ >= 51 && *chest_reward_base_ <= 53);
            const auto collected = collect_reward(tile, true);
            level_.trigger_tiles[tile] = (255 << 8) | trigger_code;
            if (!collected) {
                chest_tile_.reset();
                chest_ticks_ = 0;
                chest_search_started_ = false;
                chest_open_sound_played_ = false;
                chest_reward_base_.reset();
                return false;
            }
            chest_reward_collected_ = true;
            if (displays_reward) {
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
        return false;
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
    return false;
}

bool GameplaySession::step_action() {
    if (!action_active_) {
        return false;
    }
    if (action_kind_ == ActionKind::Hook) {
        return step_hook();
    }
    ++action_ticks_;
    if (action_kind_ == ActionKind::Unlock) {
        bool unlocked = false;
        if (!action_hit_applied_ && action_ticks_ >= kUnlockCommitStep) {
            action_hit_applied_ = true;
            unlocked = commit_unlock_action();
        }
        if (action_ticks_ >= kUnlockAnimationSteps) {
            action_active_ = false;
            action_kind_ = ActionKind::None;
            action_hit_applied_ = false;
            action_ticks_ = 0;
            action_animation_ = 0;
            unlock_tile_.reset();
        }
        return unlocked;
    }
    bool hit = false;
    if (!action_hit_applied_ && action_ticks_ >= 3) {
        action_hit_applied_ = true;
        hit = strike_tool_target();
    }
    const auto duration = action_direction_ == MoveDirection::Up
        ? kUpStrikeAnimationSteps
        : kHorizontalStrikeAnimationSteps;
    if (action_ticks_ >= duration) {
        action_active_ = false;
        action_kind_ = ActionKind::None;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_animation_ = 0;
    }
    return hit;
}

std::optional<MoveDirection> GameplaySession::find_hook_direction(
    MoveDirection facing) const noexcept {
    struct Candidate final {
        MoveDirection direction;
        bool preferred;
    };
    std::optional<Candidate> left;
    std::optional<Candidate> right;
    for (const auto direction : {MoveDirection::Right, MoveDirection::Left}) {
        const int dx = direction == MoveDirection::Right ? 1 : -1;
        for (int distance = 1; distance <= 3; ++distance) {
            const auto x = static_cast<int>(player_x_) + dx * distance;
            if (!in_bounds(x, player_y_) || is_closed_door(x, player_y_)) {
                break;
            }
            const auto tile = index(static_cast<std::uint16_t>(x), player_y_);
            const auto base = level_.base_tiles[tile];
            if (base == kEmpty) {
                continue;
            }
            if (base == 48 && (level_.state_tiles[tile] & 8) != 0) {
                break;
            }
            if (!can_hook_target(base, level_.state_tiles[tile]) || distance == 1) {
                break;
            }
            const Candidate candidate{
                direction,
                base == 11 || base == 19 || base == 43};
            if (direction == MoveDirection::Right) {
                right = candidate;
            } else {
                left = candidate;
            }
            break;
        }
    }
    if (left && !right) {
        return left->direction;
    }
    if (right && !left) {
        return right->direction;
    }
    if (!left || !right) {
        return std::nullopt;
    }
    if (facing == MoveDirection::Left || facing == MoveDirection::Right) {
        return facing;
    }
    if (left->preferred != right->preferred) {
        return left->preferred ? left->direction : right->direction;
    }
    return std::nullopt;
}

bool GameplaySession::can_hook_target(
    std::uint8_t base,
    std::int32_t state) const noexcept {
    if (base == 48 && (state & 8) != 0) {
        return false;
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
    case 9:
    case 11:
    case 14:
    case 19:
    case 43:
    case 47:
    case 48:
    case 49:
        return true;
    default:
        return false;
    }
}

void GameplaySession::begin_hook(MoveDirection direction) {
    const int dx = direction == MoveDirection::Right ? 1 : -1;
    for (int distance = 2; distance <= 3; ++distance) {
        const auto x = static_cast<int>(player_x_) + dx * distance;
        if (!in_bounds(x, player_y_)) {
            return;
        }
        const auto tile = index(static_cast<std::uint16_t>(x), player_y_);
        if (!can_hook_target(level_.base_tiles[tile], level_.state_tiles[tile])) {
            continue;
        }
        action_kind_ = ActionKind::Hook;
        action_active_ = true;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_direction_ = direction;
        action_animation_ = hook_action_animation(false);
        hook_phase_ = HookPhase::Extending;
        hook_tip_x_ = static_cast<std::uint16_t>(static_cast<int>(player_x_) + dx);
        hook_target_x_ = static_cast<std::uint16_t>(x);
        hook_target_y_ = player_y_;
        hook_progress_ = kHookMotionUnits;
        hook_distance_ = 0;
        hook_target_original_state_ = -1;
        const auto tip = index(hook_tip_x_, player_y_);
        level_.base_tiles[tip] = 32;
        level_.state_tiles[tip] = 4 | (dx > 0 ? 1 : 0);
        object_motions_[tip] = ObjectMotionState{
            dx > 0 ? ObjectMotionPhase::HookExtendRight
                   : ObjectMotionPhase::HookExtendLeft,
            kHookMotionUnits,
            0,
            0};
        return;
    }
}

std::uint8_t GameplaySession::hook_action_animation(bool pulling) const noexcept {
    const bool faces_left = action_direction_ == MoveDirection::Left;
    auto animation = static_cast<std::uint8_t>(
        pulling ? (faces_left ? 23u : 21u) : (faces_left ? 22u : 20u));
    if (player_y_ + 1 >= level_.height) {
        return animation;
    }

    const auto support = level_.base_tiles[
        index(player_x_, static_cast<std::uint16_t>(player_y_ + 1))];
    if (support != kEmpty && support != 14) {
        return animation;
    }

    switch (animation) {
    case 20: return 30;
    case 21: return 32;
    case 22: return 31;
    case 23: return 33;
    default: return animation;
    }
}

bool GameplaySession::step_hook() {
    ++action_ticks_;
    const int dx = action_direction_ == MoveDirection::Right ? 1 : -1;
    if (hook_phase_ == HookPhase::Extending) {
        const auto tip = index(hook_tip_x_, player_y_);
        if (hook_progress_ > 0) {
            hook_progress_ = static_cast<std::uint8_t>(
                hook_progress_ > kHookStep ? hook_progress_ - kHookStep : 0);
            object_motions_[tip].progress = hook_progress_;
            return true;
        }
        const auto next_x = static_cast<int>(hook_tip_x_) + dx;
        if (!in_bounds(next_x, player_y_)) {
            cancel_hook();
            return false;
        }
        const auto next = index(static_cast<std::uint16_t>(next_x), player_y_);
        if (static_cast<std::uint16_t>(next_x) == hook_target_x_ &&
            level_.base_tiles[next] != kEmpty &&
            can_hook_target(level_.base_tiles[next], level_.state_tiles[next])) {
            contact_hook_target(next);
            return true;
        }
        if (level_.base_tiles[next] != kEmpty || is_closed_door(next_x, player_y_)) {
            cancel_hook();
            return false;
        }
        hook_tip_x_ = static_cast<std::uint16_t>(next_x);
        hook_progress_ = kHookMotionUnits;
        level_.base_tiles[next] = 32;
        level_.state_tiles[next] = 2 | (dx > 0 ? 1 : 0);
        object_motions_[next] = ObjectMotionState{
            dx > 0 ? ObjectMotionPhase::HookExtendRight
                   : ObjectMotionPhase::HookExtendLeft,
            kHookMotionUnits,
            0,
            0};
        return true;
    }
    if (hook_phase_ != HookPhase::Pulling) {
        cancel_hook();
        return false;
    }
    const auto target = index(hook_target_x_, hook_target_y_);
    if (hook_progress_ > 0) {
        hook_progress_ = static_cast<std::uint8_t>(
            hook_progress_ > kHookStep ? hook_progress_ - kHookStep : 0);
        object_motions_[target].progress = hook_progress_;
        if ((hook_distance_ == 1 || hook_distance_ == -1) && hook_progress_ <= 6) {
            const auto animation = hook_action_animation(true);
            if (action_animation_ != animation) {
                action_animation_ = animation;
                action_ticks_ = 0;
            }
        }
        return true;
    }
    const int pull_dx = hook_distance_ > 0 ? 1 : -1;
    hook_distance_ = static_cast<std::int8_t>(hook_distance_ - pull_dx);
    if (hook_distance_ != 0) {
        move_hook_target(pull_dx);
        return true;
    }
    level_.state_tiles[target] = hook_target_original_state_;
    object_motions_[target] = {};
    clear_hook_chain();
    action_active_ = false;
    action_kind_ = ActionKind::None;
    action_ticks_ = 0;
    action_animation_ = 0;
    hook_phase_ = HookPhase::None;
    hook_target_original_state_ = -1;
    return true;
}

void GameplaySession::contact_hook_target(std::size_t target) {
    hook_phase_ = HookPhase::Pulling;
    hook_progress_ = 0;
    hook_distance_ = static_cast<std::int8_t>(
        static_cast<int>(player_x_) - static_cast<int>(hook_target_x_));
    auto state = level_.state_tiles[target];
    if (state < 0) {
        state = 0;
    }
    const auto base = level_.base_tiles[target];
    if (base == 0 || base == 8 || base == 9 || base == 47) {
        state &= ~0x7000;
        state &= ~0x200;
    }
    hook_target_original_state_ = state;
    level_.state_tiles[target] =
        (state & ~7) | (hook_distance_ < 0 ? 4 : 2);
    pending_events_.push_back(GameplayEvent::Hooking);
}

void GameplaySession::move_hook_target(int dx) {
    const auto source_x = hook_target_x_;
    const auto destination_x = static_cast<std::uint16_t>(
        static_cast<int>(source_x) + dx);
    if (!in_bounds(destination_x, hook_target_y_)) {
        cancel_hook();
        return;
    }
    const auto source = index(source_x, hook_target_y_);
    const auto destination = index(destination_x, hook_target_y_);
    // A pulled object stops in front of the hero. It must never overwrite the
    // hero or another object while the hook animation is being resolved.
    if (destination_x == player_x_ && hook_target_y_ == player_y_) {
        cancel_hook();
        return;
    }
    if (level_.base_tiles[destination] != kEmpty &&
        level_.base_tiles[destination] != 32) {
        cancel_hook();
        return;
    }
    if (level_.base_tiles[destination] == 32) {
        // method_263 consumes the hook segment as the target advances along
        // the chain. It is not an object being overwritten.
        level_.base_tiles[destination] = kEmpty;
        level_.state_tiles[destination] = -1;
        object_motions_[destination] = {};
    }
    const auto moved_base = level_.base_tiles[source];
    auto moved_state = level_.state_tiles[source];
    if (moved_base == 48) {
        if ((moved_state & 8) == 0) {
            if (dx > 0) {
                moved_state |= 16;
                hook_target_original_state_ |= 16;
            } else {
                moved_state &= ~16;
                hook_target_original_state_ &= ~16;
            }
        }
        const auto companion_y = static_cast<int>(hook_target_y_) +
            ((moved_state & 8) == 0 ? -1 : 1);
        if (!in_bounds(destination_x, companion_y)) {
            cancel_hook();
            return;
        }
        const auto companion_source = index(
            source_x, static_cast<std::uint16_t>(companion_y));
        const auto companion_destination = index(
            destination_x, static_cast<std::uint16_t>(companion_y));
        if (level_.base_tiles[companion_destination] != kEmpty) {
            cancel_hook();
            return;
        }
        level_.base_tiles[companion_destination] = level_.base_tiles[companion_source];
        level_.state_tiles[companion_destination] = level_.state_tiles[companion_source];
        object_motions_[companion_destination] = ObjectMotionState{
            dx < 0 ? ObjectMotionPhase::PulledLeft : ObjectMotionPhase::PulledRight,
            kHookMotionUnits,
            0,
            0};
        level_.base_tiles[companion_source] = kEmpty;
        level_.state_tiles[companion_source] = -1;
        object_motions_[companion_source] = {};
    }
    level_.base_tiles[destination] = moved_base;
    level_.state_tiles[destination] = moved_state;
    object_motions_[destination] = ObjectMotionState{
        dx < 0 ? ObjectMotionPhase::PulledLeft : ObjectMotionPhase::PulledRight,
        kHookMotionUnits,
        0,
        0};
    level_.base_tiles[source] = kEmpty;
    level_.state_tiles[source] = -1;
    object_motions_[source] = {};
    hook_target_x_ = destination_x;
    hook_progress_ = kHookMotionUnits;
}

void GameplaySession::cancel_hook() {
    clear_hook_chain();
    action_active_ = false;
    action_kind_ = ActionKind::None;
    action_ticks_ = 0;
    action_animation_ = 0;
    hook_phase_ = HookPhase::None;
    hook_progress_ = 0;
    hook_distance_ = 0;
    hook_target_original_state_ = -1;
}

void GameplaySession::clear_hook_chain() {
    const int dx = action_direction_ == MoveDirection::Right ? 1 : -1;
    for (int distance = 1; distance <= 3; ++distance) {
        const auto x = static_cast<int>(player_x_) + dx * distance;
        if (!in_bounds(x, player_y_)) {
            break;
        }
        const auto tile = index(static_cast<std::uint16_t>(x), player_y_);
        if (level_.base_tiles[tile] != 32) {
            continue;
        }
        level_.base_tiles[tile] = kEmpty;
        level_.state_tiles[tile] = -1;
        object_motions_[tile] = {};
    }
}

bool GameplaySession::is_hook_target(std::size_t tile) const noexcept {
    return action_active_ && action_kind_ == ActionKind::Hook &&
        tile == index(hook_target_x_, hook_target_y_);
}

std::optional<MoveDirection> GameplaySession::find_strike_enemy_direction(
    MoveDirection facing) const noexcept {
    const auto is_enemy = [](std::uint8_t base) noexcept {
        return base == 19 || base == 43 || base == 45 || base == 46 || base == 49;
    };
    const auto has_enemy = [&](MoveDirection direction) {
        int dx = 0;
        int dy = 0;
        switch (direction) {
        case MoveDirection::Left: dx = -1; break;
        case MoveDirection::Right: dx = 1; break;
        case MoveDirection::Up: dy = -1; break;
        case MoveDirection::Down: dy = 1; break;
        }
        const auto x = static_cast<int>(player_x_) + dx;
        const auto y = static_cast<int>(player_y_) + dy;
        return in_bounds(x, y) && is_enemy(level_.base_tiles[index(
            static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y))]);
    };

    if (has_enemy(facing)) {
        return facing;
    }
    for (const auto direction : {
             MoveDirection::Right,
             MoveDirection::Left,
             MoveDirection::Up,
             MoveDirection::Down}) {
        if (direction != facing && has_enemy(direction)) {
            return direction;
        }
    }
    return std::nullopt;
}

bool GameplaySession::strike_tool_target() {
    int dx = 0;
    int dy = 0;
    switch (action_direction_) {
    case MoveDirection::Left: dx = -1; break;
    case MoveDirection::Right: dx = 1; break;
    case MoveDirection::Up: dy = -1; break;
    case MoveDirection::Down: dy = 1; break;
    }
    const auto target_x = static_cast<int>(player_x_) + dx;
    const auto target_y = static_cast<int>(player_y_) + dy;
    const auto target_in_bounds = in_bounds(target_x, target_y);
    const auto tile = target_in_bounds
        ? index(static_cast<std::uint16_t>(target_x), static_cast<std::uint16_t>(target_y))
        : 0;
    const auto base = target_in_bounds ? level_.base_tiles[tile] : kEmpty;

    const auto is_enemy = [](std::uint8_t candidate_base) noexcept {
        return candidate_base == 19 || candidate_base == 43 ||
            candidate_base == 45 || candidate_base == 46 || candidate_base == 49;
    };
    const auto strike_adjacent_enemy = [&](int candidate_x, int candidate_y) {
        if (!in_bounds(candidate_x, candidate_y)) {
            return false;
        }
        const auto candidate = index(
            static_cast<std::uint16_t>(candidate_x),
            static_cast<std::uint16_t>(candidate_y));
        return is_enemy(level_.base_tiles[candidate]) && strike_enemy(candidate);
    };

    // Hammer targeting is centered on the hero. The facing cell wins, but a
    // creature in another adjacent cell is still a valid lock-on target.
    if (is_enemy(base) && strike_enemy(tile)) {
        return true;
    }
    constexpr std::array<std::pair<int, int>, 4> kAdjacentOffsets{{
        {1, 0}, {-1, 0}, {0, -1}, {0, 1}}};
    for (const auto [offset_x, offset_y] : kAdjacentOffsets) {
        const auto candidate_x = static_cast<int>(player_x_) + offset_x;
        const auto candidate_y = static_cast<int>(player_y_) + offset_y;
        if (candidate_x == target_x && candidate_y == target_y) {
            continue;
        }
        if (strike_adjacent_enemy(candidate_x, candidate_y)) {
            return true;
        }
    }
    if (!target_in_bounds) {
        return false;
    }
    if (base == 18) {
        const auto player_trigger = level_.trigger_tiles[index(player_x_, player_y_)] & 0xff;
        if (color_switch_direction_ == 0 && player_trigger != 15 && player_trigger != 16) {
            color_switch_direction_ = color_switch_progress_ == 0 ? 1 : -1;
            pending_events_.push_back(GameplayEvent::Switch);
        }
        return true;
    }
    if (base == 30) {
        if (level_.state_tiles[tile] == 0) {
            level_.state_tiles[tile] = 1;
            pending_events_.push_back(GameplayEvent::Break);
        }
        return true;
    }
    if (base == 9) {
        return thaw_frozen_object(tile);
    }
    if (base == 10 && level_.state_tiles[tile] <= 0) {
        // cGame.method_230() only marks the terrain. method_332() removes it
        // during the following object pass in the same gameplay frame.
        level_.state_tiles[tile] = 1;
        object_activity_ticks_[tile] = kObjectActivityTicks;
        return true;
    }
    if (base == 16 || base == 0 || base >= 80) {
        pending_events_.push_back(GameplayEvent::HammerBlocked);
        return true;
    }
    return false;
}

bool GameplaySession::strike_enemy(std::size_t tile) {
    const auto base = level_.base_tiles[tile];
    if (base != 19 && base != 43 && base != 45 && base != 46 && base != 49) {
        return false;
    }
    if (base == 46 || base == 49) {
        // The original collision routine reports the hit but deliberately skips
        // the ordinary enemy hurt transition for these two objects.
    } else if (base == 43 && (level_.state_tiles[tile] & 0x18000) == 0) {
        remove_enemy_with_effect(tile);
    } else if (base == 45) {
        auto hits = (level_.state_tiles[tile] & 0x1c00) >> 10;
        if (hits >= 3) {
            remove_enemy_with_effect(tile);
        } else {
            ++hits;
            level_.state_tiles[tile] = 0xA | (hits << 10);
            level_.state_tiles[tile] = (level_.state_tiles[tile] & ~0xf8) | 0x78;
            object_motions_[tile] = {};
        }
    } else {
        level_.state_tiles[tile] = (level_.state_tiles[tile] & ~0xf8) | 0x78;
        object_motions_[tile] = {};
    }
    pending_events_.push_back(GameplayEvent::EnemyHurt);
    return true;
}

bool GameplaySession::step_breakable_objects(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = false;
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto tile = index(x, y);
            auto& trigger = level_.trigger_tiles[tile];
            if ((trigger & 0xff) == 32 && object_activity_ticks_[tile] > 0) {
                // cGame.method_304() dispatches trigger 32 to method_315()
                // before it dispatches the base object in the same tile. The
                // eight breakup frames advance every other 20 Hz world tick.
                auto frame = static_cast<std::uint8_t>((trigger >> 8) & 0xff);
                if ((world_ticks_ & 1u) == 0) {
                    ++frame;
                }
                trigger = frame >= diggable_terrain_frames(level_.world_index)
                    ? -1
                    : static_cast<std::int32_t>(frame) << 8 | 32;
                object_activity_ticks_[tile] = kObjectActivityTicks;
                changed = true;
            }

            const auto base = level_.base_tiles[tile];
            if (level_.state_tiles[tile] <= 0) {
                continue;
            }
            if (base == 10) {
                // cGame.method_332(): clear the terrain, write trigger 32,
                // wake the full method_345() neighborhood, then leave the
                // cleared cell itself at field_336=24.
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                level_.trigger_tiles[tile] = 32;
                object_motions_[tile] = {};
                wake_object_physics_near(x, y);
                object_activity_ticks_[tile] = kObjectActivityTicks;
                changed = true;
                continue;
            }
            if (base != 30 && base != 37) {
                continue;
            }
            const auto state = level_.state_tiles[tile];
            if (state == 4) {
                constexpr std::array<std::pair<int, int>, 4> kAdjacent{{
                    {1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
                for (const auto [dx, dy] : kAdjacent) {
                    const auto neighbor_x = static_cast<int>(x) + dx;
                    const auto neighbor_y = static_cast<int>(y) + dy;
                    if (!in_bounds(neighbor_x, neighbor_y)) {
                        continue;
                    }
                    const auto neighbor = index(
                        static_cast<std::uint16_t>(neighbor_x),
                        static_cast<std::uint16_t>(neighbor_y));
                    if (level_.base_tiles[neighbor] == 30 &&
                        level_.state_tiles[neighbor] == 0) {
                        level_.state_tiles[neighbor] = 1;
                    }
                }
            }
            if (state >= 16) {
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                object_motions_[tile] = {};
            } else {
                ++level_.state_tiles[tile];
            }
            changed = true;
        }
    }
    return changed;
}

bool GameplaySession::step_retractable_spikes() {
    bool changed = false;
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 28) {
                continue;
            }

            const auto spike = retractable_spike_state(
                world_ticks_, level_.state_tiles[tile]);
            const auto tip_y = static_cast<int>(y) +
                (static_cast<int>(spike.occupied_tiles) - 1) * spike.direction_y;
            if (!in_bounds(x, tip_y)) {
                continue;
            }
            const auto tip = index(x, static_cast<std::uint16_t>(tip_y));
            if (player_x_ == x && player_y_ == tip_y) {
                static_cast<void>(apply_damage(2));
                if (dead_) {
                    return true;
                }
            }

            const auto target = level_.base_tiles[tip];
            if (tip != tile && target != kEmpty && target != 28 && target != 32) {
                if (is_contact_enemy(target)) {
                    remove_enemy_with_effect(tip);
                    pending_events_.push_back(GameplayEvent::EnemyHurt);
                } else {
                    level_.base_tiles[tip] = kEmpty;
                    level_.state_tiles[tip] = -1;
                    object_motions_[tip] = {};
                    spawn_effect(
                        GameplayEffectKind::TerrainBreak,
                        x,
                        static_cast<std::uint16_t>(tip_y),
                        0,
                        kTerrainEffectSteps);
                    pending_events_.push_back(GameplayEvent::Break);
                }
            }
            changed = true;
        }
    }
    return changed;
}

void GameplaySession::remove_ice_laser_pair(std::size_t tile) {
    if (tile >= level_.tile_count() || level_.base_tiles[tile] != 48) {
        return;
    }
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    std::size_t upper = tile;
    std::size_t lower = tile;
    if ((level_.state_tiles[tile] & 8) != 0) {
        if (y + 1 < level_.height) {
            lower = index(x, static_cast<std::uint16_t>(y + 1));
        }
    } else if (y > 0) {
        upper = index(x, static_cast<std::uint16_t>(y - 1));
    }
    if (level_.base_tiles[upper] == 48 &&
        (level_.state_tiles[upper] & 8) != 0) {
        const auto emitter = static_cast<std::size_t>(
            static_cast<std::uint32_t>(level_.state_tiles[upper]) >> 24u);
        if (emitter < ice_beams_.size()) {
            ice_beams_[emitter] = {};
        }
    }
    for (const auto part : {upper, lower}) {
        if (part < level_.tile_count() && level_.base_tiles[part] == 48) {
            level_.base_tiles[part] = kEmpty;
            level_.state_tiles[part] = -1;
            object_motions_[part] = {};
        }
    }
    spawn_effect(GameplayEffectKind::EnemyDeath, x, y, 0, kEnemyDeathEffectSteps);
}

void GameplaySession::clear_color_switch_target(std::size_t tile) {
    const auto base = level_.base_tiles[tile];
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    if (base == 0) {
        pending_events_.push_back(GameplayEvent::Break);
        spawn_effect(GameplayEffectKind::TerrainBreak, x, y, 0, kTerrainEffectSteps);
    } else if (base == 19 || base == 43 || base == 45 || base == 46 || base == 49) {
        remove_enemy_with_effect(tile);
    } else if (base == 48) {
        remove_ice_laser_pair(tile);
    }
    level_.trigger_tiles[tile] = -1;
    object_motions_[tile] = {};
}

bool GameplaySession::step_pressure_switches() {
    bool changed = false;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            const auto tile = index(x, y);
            auto& trigger = level_.trigger_tiles[tile];
            if ((trigger & 0xff) != 6) {
                continue;
            }

            auto state = trigger >> 8;
            if (state < 0) {
                continue;
            }
            const auto base = level_.base_tiles[tile];
            const bool supported_object =
                base == 0 || base == 1 || base == 8 || base == 9 ||
                base == 47 || base == 48;
            const bool object_pressed = supported_object &&
                object_motions_[tile].progress < 12;
            const bool player_pressed = player_x_ == x && player_y_ == y &&
                player_motion_ticks_ < 12;
            const bool pressed = object_pressed || player_pressed;
            const bool was_pressed = (state & 0x100) != 0;
            if (pressed == was_pressed) {
                continue;
            }

            const auto lock_id = static_cast<std::uint8_t>(state & 0xff);
            if (pressed) {
                state |= 0x100;
            } else {
                state &= ~0x100;
            }
            trigger = (state << 8) | 6;
            refresh_linked_doors(lock_id);
            changed = true;
        }
    }
    return changed;
}

bool GameplaySession::step_color_switch() {
    if (color_switch_direction_ == 0 || (world_ticks_ & 3u) != 0 ||
        color_switch_advanced_tick_ == world_ticks_) {
        return false;
    }
    color_switch_advanced_tick_ = world_ticks_;
    color_switch_progress_ = static_cast<std::uint8_t>(
        static_cast<int>(color_switch_progress_) + color_switch_direction_);

    if (color_switch_progress_ == 5) {
        for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
            for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
                const auto tile = index(x, y);
                const auto trigger = level_.trigger_tiles[tile] & 0xff;
                if (trigger == 15 || trigger == 16) {
                    clear_color_switch_target(tile);
                    level_.base_tiles[tile] = trigger == 15 ? 34 : 35;
                    level_.state_tiles[tile] = 0;
                } else if (level_.base_tiles[tile] == 34 ||
                           level_.base_tiles[tile] == 35) {
                    level_.trigger_tiles[tile] =
                        level_.base_tiles[tile] == 34 ? 15 : 16;
                    level_.base_tiles[tile] = kEmpty;
                    level_.state_tiles[tile] = -1;
                    object_motions_[tile] = {};
                }
            }
        }
    }

    if (color_switch_progress_ == 0 || color_switch_progress_ == 9) {
        color_switch_direction_ = 0;
    }
    return true;
}

bool GameplaySession::step_ice_wasps() {
    struct WaspPosition final {
        std::uint16_t x;
        std::uint16_t y;
    };
    std::vector<WaspPosition> wasps;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            if (level_.base_tiles[index(x, y)] == 46) {
                wasps.push_back({x, y});
            }
        }
    }

    bool changed = false;
    for (const auto [x, y] : wasps) {
        const auto tile = index(x, y);
        if (level_.base_tiles[tile] != 46) {
            continue;
        }
        auto state = level_.state_tiles[tile];
        auto animation = static_cast<std::uint8_t>(state & 31);
        auto animation_tick = static_cast<std::uint16_t>((state & 8160) >> 5);
        auto& motion = object_motions_[tile];

        if ((level_.trigger_tiles[tile] & 0xff) == 35) {
            animation_tick = static_cast<std::uint16_t>(
                (animation_tick + 1u) % (ice_wasp_animation_duration(animation) + 1u));
            level_.state_tiles[tile] = static_cast<std::int32_t>(animation_tick << 5);
            changed = true;
            continue;
        }

        if (animation == 8 || animation == 9) {
            if (motion.progress > 0) {
                motion.progress = static_cast<std::uint8_t>(
                    motion.progress > 6 ? motion.progress - 6 : 0);
                if ((player_x_ == x && player_y_ == y) ||
                    (player_x_ == x && player_y_ == y + 1 && motion.progress <= 6)) {
                    static_cast<void>(apply_damage(1));
                }
                changed = true;
                continue;
            }
            const auto below = index(x, static_cast<std::uint16_t>(y + 1));
            if (level_.base_tiles[below] == kEmpty) {
                level_.state_tiles[tile] = animation;
                move_object(tile, below, ObjectMotionPhase::Idle, 18);
            } else {
                level_.state_tiles[tile] = animation == 8 ? 10 : 11;
                motion = {};
            }
            changed = true;
            continue;
        }

        const auto below = index(x, static_cast<std::uint16_t>(y + 1));
        if (level_.base_tiles[below] == kEmpty) {
            level_.state_tiles[tile] = (animation & 1u) == 0 ? 8 : 9;
            move_object(tile, below, ObjectMotionPhase::Idle, 18);
            changed = true;
            continue;
        }

        if ((player_x_ == x && player_y_ == y) ||
            (std::abs(static_cast<int>(player_x_) - static_cast<int>(x)) +
                 std::abs(static_cast<int>(player_y_) - static_cast<int>(y)) == 1)) {
            if (player_y_ + 1 == y) {
                animation = 17;
            } else if (player_x_ + 1 == x) {
                animation = 16;
            } else if (player_x_ == x + 1) {
                animation = 15;
            }
            animation_tick = 0;
        } else {
            ++animation_tick;
            if (animation_tick == 2) {
                std::uint8_t projectile_direction = 0;
                int projectile_x = x;
                int projectile_y = y;
                if (animation == 4) {
                    projectile_direction = 4;
                    --projectile_x;
                } else if (animation == 5) {
                    projectile_direction = 2;
                    ++projectile_x;
                } else if (animation == 6 || animation == 7) {
                    projectile_direction = 1;
                    --projectile_y;
                }
                if (projectile_direction != 0 && in_bounds(projectile_x, projectile_y)) {
                    const auto projectile = index(
                        static_cast<std::uint16_t>(projectile_x),
                        static_cast<std::uint16_t>(projectile_y));
                    if (level_.base_tiles[projectile] == kEmpty) {
                        level_.base_tiles[projectile] = 21;
                        level_.state_tiles[projectile] = projectile_direction;
                        object_motions_[projectile] = ObjectMotionState{
                            ObjectMotionPhase::Idle, kIceProjectileSpawnOffset, 0, 0};
                    }
                }
            }

            if (animation_tick > ice_wasp_animation_duration(animation)) {
                animation_tick = 0;
                const auto delta_x = static_cast<int>(player_x_) - static_cast<int>(x);
                const auto delta_y = static_cast<int>(player_y_) - static_cast<int>(y);
                std::uint8_t target_direction = 0;
                if (std::abs(delta_x) > std::abs(delta_y)) {
                    target_direction = delta_x < 0 ? 4 : delta_x > 0 ? 2 : 0;
                }
                if (target_direction == 0) {
                    target_direction = delta_y < 0 ? 1 : delta_y > 0 ? 3 : 0;
                }
                switch (target_direction) {
                case 1:
                    animation = player_x_ == x && animation != 6 && animation != 7
                        ? (animation == 2 ? 6 : 7)
                        : (player_x_ < x ? 2 : 3);
                    break;
                case 2:
                    animation = player_y_ == y && animation != 5 ? 5 : 1;
                    break;
                case 4:
                    animation = player_y_ == y && animation != 4 ? 4 : 0;
                    break;
                case 3:
                default:
                    animation = player_x_ < x ? 0 : 1;
                    break;
                }
            }
        }

        level_.state_tiles[tile] = static_cast<std::int32_t>(
            animation | (animation_tick << 5));
        changed = true;
    }
    return changed;
}

void GameplaySession::begin_ice_projectile_impact(std::size_t tile) {
    level_.state_tiles[tile] |= 8;
    object_motions_[tile] = {};
}

bool GameplaySession::step_ice_projectiles() {
    std::vector<std::size_t> projectiles;
    for (std::size_t tile = 0; tile < level_.tile_count(); ++tile) {
        if (level_.base_tiles[tile] == 21) {
            projectiles.push_back(tile);
        }
    }

    bool changed = false;
    for (const auto tile : projectiles) {
        if (level_.base_tiles[tile] != 21) {
            continue;
        }
        const auto x = static_cast<std::uint16_t>(tile % level_.width);
        const auto y = static_cast<std::uint16_t>(tile / level_.width);
        const auto state = level_.state_tiles[tile];
        const auto direction = static_cast<std::uint8_t>(state & 7);
        auto& motion = object_motions_[tile];
        if ((state & 8) != 0) {
            if ((level_.trigger_tiles[tile] & 0xff) != 35) {
                ++motion.progress;
            }
            if (motion.progress >= kIceProjectileImpactSteps) {
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                motion = {};
            }
            changed = true;
            continue;
        }

        const auto [dx, dy] = ice_direction_delta(direction);
        if (dx == 0 && dy == 0) {
            begin_ice_projectile_impact(tile);
            changed = true;
            continue;
        }
        const auto target_x = static_cast<int>(x) + dx;
        const auto target_y = static_cast<int>(y) + dy;
        if (!in_bounds(target_x, target_y)) {
            begin_ice_projectile_impact(tile);
            changed = true;
            continue;
        }
        if ((player_x_ == x && player_y_ == y) ||
            (player_x_ == target_x && player_y_ == target_y &&
             motion.progress <= kIceProjectileStep)) {
            static_cast<void>(apply_damage(1));
        }

        if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kIceProjectileStep
                    ? motion.progress - kIceProjectileStep
                    : 0);
            changed = true;
            continue;
        }

        const auto target = index(
            static_cast<std::uint16_t>(target_x),
            static_cast<std::uint16_t>(target_y));
        if (level_.base_tiles[target] == kEmpty) {
            level_.state_tiles[tile] = state;
            move_object(
                tile,
                target,
                ObjectMotionPhase::Idle,
                direction == 4 ? 12 : 24);
            changed = true;
            continue;
        }

        if (level_.base_tiles[target] == 21) {
            const auto other_direction = static_cast<std::uint8_t>(
                level_.state_tiles[target] & 7);
            const auto [other_dx, other_dy] = ice_direction_delta(other_direction);
            const auto ahead_x = target_x + other_dx;
            const auto ahead_y = target_y + other_dy;
            const auto moved_state = level_.state_tiles[tile];
            level_.base_tiles[tile] = kEmpty;
            level_.state_tiles[tile] = -1;
            object_motions_[tile] = {};
            if (in_bounds(ahead_x, ahead_y)) {
                const auto ahead = index(
                    static_cast<std::uint16_t>(ahead_x),
                    static_cast<std::uint16_t>(ahead_y));
                if (level_.base_tiles[ahead] == kEmpty) {
                    level_.base_tiles[ahead] = 21;
                    level_.state_tiles[ahead] = level_.state_tiles[target];
                    object_motions_[ahead] = ObjectMotionState{
                        ObjectMotionPhase::Idle, kIceProjectileSpawnOffset, 0, 0};
                }
            }
            level_.state_tiles[target] = moved_state;
            object_motions_[target] = ObjectMotionState{
                ObjectMotionPhase::Idle, kIceProjectileSpawnOffset, 0, 0};
            changed = true;
            continue;
        }

        switch (level_.base_tiles[target]) {
        case 10:
        case 30:
            if (level_.state_tiles[target] < 1) {
                level_.state_tiles[target] = 1;
                pending_events_.push_back(GameplayEvent::Break);
            }
            break;
        case 19:
        case 43:
        case 45:
        case 46:
            remove_enemy_with_effect(target);
            pending_events_.push_back(GameplayEvent::EnemyHurt);
            break;
        default:
            break;
        }
        begin_ice_projectile_impact(tile);
        changed = true;
    }
    return changed;
}

void GameplaySession::initialize_ice_lasers() {
    struct RawEmitter final {
        std::uint16_t x;
        std::uint16_t y;
        std::int32_t state;
    };
    std::vector<RawEmitter> emitters;
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] == 48) {
                emitters.push_back(RawEmitter{x, y, level_.state_tiles[tile]});
            }
        }
    }

    ice_beams_.assign(emitters.size(), {});
    for (std::size_t emitter = 0; emitter < emitters.size(); ++emitter) {
        const auto [x, y, raw_state] = emitters[emitter];
        const auto lower = index(x, y);
        const auto upper = index(x, static_cast<std::uint16_t>(y - 1));
        level_.state_tiles[lower] = (raw_state & 7) == 4 ? 16 : 0;
        level_.base_tiles[upper] = 48;
        level_.state_tiles[upper] = static_cast<std::int32_t>(
            8u | (static_cast<std::uint32_t>(emitter) << 24u));

        const auto beam_x = static_cast<int>(x) +
            ((level_.state_tiles[lower] & 16) == 0 ? 1 : -1);
        if (!in_bounds(beam_x, static_cast<int>(y) - 1)) {
            continue;
        }
        const auto target = index(
            static_cast<std::uint16_t>(beam_x),
            static_cast<std::uint16_t>(y - 1));
        if (frozen_appearance(level_.base_tiles[target]) >= 0) {
            ice_beams_[emitter] = IceBeamState{
                static_cast<std::int16_t>(beam_x),
                static_cast<std::int16_t>(beam_x),
                static_cast<std::int16_t>(y - 1)};
        }
    }
}

void GameplaySession::reset_ice_beam_from_emitter(
    std::uint16_t x,
    std::uint16_t y) {
    const auto upper = index(x, y);
    if (level_.base_tiles[upper] != 48 ||
        (level_.state_tiles[upper] & 8) == 0 || y + 1 >= level_.height) {
        return;
    }
    const auto emitter = static_cast<std::size_t>(
        static_cast<std::uint32_t>(level_.state_tiles[upper]) >> 24u);
    if (emitter >= ice_beams_.size()) {
        return;
    }
    const auto lower = index(x, static_cast<std::uint16_t>(y + 1));
    if (level_.base_tiles[lower] != 48) {
        ice_beams_[emitter] = {};
        return;
    }

    const auto lower_state = level_.state_tiles[lower];
    int beam_x = x;
    switch (lower_state & 7) {
    case 2: --beam_x; break;
    case 4: ++beam_x; break;
    default: beam_x += (lower_state & 16) == 0 ? 1 : -1; break;
    }
    if (!in_bounds(beam_x, y)) {
        ice_beams_[emitter] = {};
        return;
    }
    const auto target = index(static_cast<std::uint16_t>(beam_x), y);
    if (level_.base_tiles[target] != kEmpty &&
        frozen_appearance(level_.base_tiles[target]) < 0) {
        ice_beams_[emitter] = {};
        return;
    }
    ice_beams_[emitter] = IceBeamState{
        static_cast<std::int16_t>(beam_x),
        static_cast<std::int16_t>(beam_x),
        static_cast<std::int16_t>(y)};
}

bool GameplaySession::step_ice_lasers() {
    std::vector<std::pair<std::uint16_t, std::uint16_t>> lowers;
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] == 48 &&
                (level_.state_tiles[tile] & 8) == 0) {
                lowers.emplace_back(x, y);
            }
        }
    }

    bool changed = false;
    for (const auto [x, y] : lowers) {
        const auto lower = index(x, y);
        if (level_.base_tiles[lower] != 48 ||
            (level_.state_tiles[lower] & 8) != 0) {
            continue;
        }
        auto& state = level_.state_tiles[lower];
        if ((state & 7) == 2) {
            state |= 16;
            if (is_hook_target(lower)) {
                hook_target_original_state_ |= 16;
            }
        } else if ((state & 7) == 4) {
            state &= ~16;
            if (is_hook_target(lower)) {
                hook_target_original_state_ &= ~16;
            }
        }

        auto& motion = object_motions_[lower];
        if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kObjectStep ? motion.progress - kObjectStep : 0);
            if (motion.progress == 0) {
                motion.phase = ObjectMotionPhase::Idle;
            }
            changed = true;
            continue;
        }

        if (y + 1 >= level_.height) {
            state &= ~7;
            continue;
        }
        const auto below = index(x, static_cast<std::uint16_t>(y + 1));
        const bool player_below = x == player_x_ && y + 1 == player_y_;
        if (level_.base_tiles[below] == kEmpty && !player_below) {
            const auto upper = index(x, static_cast<std::uint16_t>(y - 1));
            const auto upper_state = level_.state_tiles[upper];
            level_.base_tiles[below] = 48;
            level_.state_tiles[below] = (state & ~7) | 3;
            object_motions_[below] = ObjectMotionState{
                ObjectMotionPhase::FallDown, 18, 0, 0};

            level_.base_tiles[lower] = 48;
            level_.state_tiles[lower] = upper_state | 8;
            object_motions_[lower] = {};
            level_.base_tiles[upper] = kEmpty;
            level_.state_tiles[upper] = -1;
            object_motions_[upper] = {};
            changed = true;
            continue;
        }
        if ((state & 7) == 3 && player_below) {
            static_cast<void>(apply_damage(2));
            changed = true;
        }
        state &= ~7;
    }

    for (std::uint16_t y = 0; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] == 48 &&
                (level_.state_tiles[tile] & 8) != 0) {
                reset_ice_beam_from_emitter(x, y);
            }
        }
    }
    return changed;
}

int GameplaySession::frozen_appearance(std::uint8_t base) noexcept {
    switch (base) {
    case 1: return 34;
    case 19:
    case 43: return 37;
    case 45: return 35;
    case 46: return 36;
    case 49: return 39;
    default: return -1;
    }
}

bool GameplaySession::ice_beam_can_cross(std::size_t tile) const noexcept {
    const auto base = level_.base_tiles[tile];
    return base == kEmpty || base == 31 || frozen_appearance(base) >= 0;
}

bool GameplaySession::freeze_object(std::size_t tile) {
    const auto base = level_.base_tiles[tile];
    const auto appearance = frozen_appearance(base);
    if (appearance < 0) {
        return false;
    }
    const auto original_state = static_cast<std::uint32_t>(level_.state_tiles[tile]);
    const auto preserve_base43 = base == 43 ? kFrozenOriginalBase43 : 0u;
    level_.base_tiles[tile] = 9;
    level_.state_tiles[tile] = static_cast<std::int32_t>(
        (original_state & ~kFrozenAppearanceMask) |
        (static_cast<std::uint32_t>(appearance) << 22u) |
        preserve_base43);
    object_motions_[tile] = {};
    return true;
}

bool GameplaySession::freeze_player() {
    if (player_frozen_ || invulnerability_ticks_ > 0 || chest_tile_ ||
        entering_ || exiting_ || action_active_) {
        return false;
    }
    const auto tile = index(player_x_, player_y_);
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    player_frozen_ = true;
    freeze_inputs_remaining_ = kFreezeEscapeInputs;
    freeze_offset_x_ = 0;
    freeze_offset_y_ = 0;
    player_motion_ticks_ = 0;
    level_.base_tiles[tile] = 9;
    level_.state_tiles[tile] = static_cast<std::int32_t>(
        static_cast<std::uint32_t>(kFrozenPlayerAppearance) << 22u);
    object_motions_[tile] = {};
    pending_events_.push_back(GameplayEvent::HeroHurt);
    return true;
}

void GameplaySession::consume_freeze_input(
    std::optional<MoveDirection> direction) {
    if (!player_frozen_ || freeze_inputs_remaining_ == 0) {
        return;
    }
    freeze_offset_x_ = 0;
    freeze_offset_y_ = 0;
    if (direction) {
        switch (*direction) {
        case MoveDirection::Left: freeze_offset_x_ = -5; break;
        case MoveDirection::Right: freeze_offset_x_ = 5; break;
        case MoveDirection::Up: freeze_offset_y_ = -5; break;
        case MoveDirection::Down: freeze_offset_y_ = 5; break;
        }
    }
    --freeze_inputs_remaining_;
    if (freeze_inputs_remaining_ != 0) {
        return;
    }

    const auto tile = index(player_x_, player_y_);
    const auto appearance = static_cast<std::uint32_t>(level_.state_tiles[tile]) &
        kFrozenAppearanceMask;
    if (level_.base_tiles[tile] == 9 &&
        appearance == (static_cast<std::uint32_t>(kFrozenPlayerAppearance) << 22u)) {
        level_.base_tiles[tile] = kEmpty;
        level_.state_tiles[tile] = -1;
        object_motions_[tile] = {};
    }
    player_frozen_ = false;
    freeze_offset_x_ = 0;
    freeze_offset_y_ = 0;
    invulnerability_ticks_ = kDamageInvulnerabilitySteps;
}

bool GameplaySession::frozen_object_touches_beam(
    std::uint16_t x,
    std::uint16_t y) const noexcept {
    return std::any_of(
        ice_beams_.begin(),
        ice_beams_.end(),
        [x, y](const IceBeamState& beam) {
            return beam.active() && beam.row_y == static_cast<std::int16_t>(y) &&
                (beam.left_x - 1 == static_cast<std::int16_t>(x) ||
                 beam.right_x + 1 == static_cast<std::int16_t>(x));
        });
}

bool GameplaySession::thaw_frozen_object(std::size_t tile) {
    if (level_.base_tiles[tile] != 9) {
        return false;
    }
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    if (frozen_object_touches_beam(x, y)) {
        return true;
    }

    const auto state = static_cast<std::uint32_t>(level_.state_tiles[tile]);
    const auto appearance = static_cast<int>(
        (state & kFrozenAppearanceMask) >> 22u);
    const auto direction = static_cast<std::int32_t>(
        player_x_ == x && player_y_ + 1 == y ? 2 : 1);
    switch (appearance) {
    case 34:
        level_.base_tiles[tile] = 1;
        level_.state_tiles[tile] = 0;
        break;
    case 35:
        level_.base_tiles[tile] = 45;
        level_.state_tiles[tile] = 10;
        break;
    case 36:
        level_.base_tiles[tile] = 46;
        level_.state_tiles[tile] = 0;
        break;
    case 37:
        level_.base_tiles[tile] = (state & kFrozenOriginalBase43) != 0 ? 43 : 19;
        level_.state_tiles[tile] = direction | 0x78;
        break;
    case 39:
        level_.base_tiles[tile] = 49;
        level_.state_tiles[tile] = direction;
        break;
    default:
        return true;
    }
    object_motions_[tile] = {};
    return true;
}

bool GameplaySession::step_ice_beams() {
    bool changed = false;
    for (auto& beam : ice_beams_) {
        if (!beam.active()) {
            continue;
        }
        const auto old_left = beam.left_x;
        const auto old_right = beam.right_x;
        while (beam.left_x > 0) {
            const auto next = index(
                static_cast<std::uint16_t>(beam.left_x - 1),
                static_cast<std::uint16_t>(beam.row_y));
            if (!ice_beam_can_cross(next)) {
                break;
            }
            --beam.left_x;
        }
        while (beam.right_x + 1 < static_cast<std::int16_t>(level_.width)) {
            const auto next = index(
                static_cast<std::uint16_t>(beam.right_x + 1),
                static_cast<std::uint16_t>(beam.row_y));
            if (!ice_beam_can_cross(next)) {
                break;
            }
            ++beam.right_x;
        }
        changed = changed || beam.left_x != old_left || beam.right_x != old_right;
        for (auto x = beam.left_x; x <= beam.right_x; ++x) {
            const auto tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(beam.row_y));
            changed = freeze_object(tile) || changed;
            if (player_x_ == static_cast<std::uint16_t>(x) &&
                player_y_ == static_cast<std::uint16_t>(beam.row_y)) {
                changed = freeze_player() || changed;
            }
        }
    }
    return changed;
}

bool GameplaySession::step_tibet_ice_traps() {
    bool changed = false;
    for (std::uint16_t y = 1; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 36) {
                continue;
            }
            const auto above = index(x, static_cast<std::uint16_t>(y - 1));
            auto& state = level_.state_tiles[tile];
            if (state == 0) {
                if (level_.base_tiles[above] == 11) {
                    state = 1;
                    advance_combat_gate();
                    changed = true;
                }
                continue;
            }
            if (player_x_ == x && player_y_ == y - 1) {
                static_cast<void>(apply_damage(1));
                if (dead_) {
                    return true;
                }
            }
            changed = true;
        }
    }
    return changed;
}

bool GameplaySession::step_falling_icicles() {
    constexpr std::int32_t kPhaseMask = 0x38;
    constexpr std::int32_t kWarningPhase = 1 << 3;
    constexpr std::int32_t kFallingPhase = 3 << 3;
    constexpr std::int32_t kShatterPhase = 4 << 3;
    constexpr std::uint8_t kShatterFrames = 3;

    bool changed = false;
    for (std::uint16_t y = level_.height; y-- > 0;) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 44) {
                continue;
            }

            auto& state = level_.state_tiles[tile];
            auto& motion = object_motions_[tile];
            const auto phase = state & kPhaseMask;
            if (phase == 0) {
                if (player_x_ != x || y + 1 >= level_.height) {
                    continue;
                }
                bool player_below = false;
                for (auto scan_y = static_cast<std::uint16_t>(y + 1);
                     scan_y < level_.height;
                     ++scan_y) {
                    if (player_y_ == scan_y) {
                        player_below = true;
                        break;
                    }
                    const auto obstacle = level_.base_tiles[index(x, scan_y)];
                    if (obstacle != kEmpty &&
                        (obstacle >= 80 || obstacle == 30 || obstacle == 34 ||
                         obstacle == 35 || obstacle == 0)) {
                        break;
                    }
                }
                if (player_below) {
                    state = (state & ~kPhaseMask) | kWarningPhase;
                    motion.progress = 10;
                    changed = true;
                }
                continue;
            }

            if (phase == kWarningPhase) {
                if (motion.progress > 0) {
                    --motion.progress;
                }
                if (motion.progress == 0) {
                    level_.trigger_tiles[tile] = 34;
                    state = (state & ~0x3f) | kFallingPhase | 3;
                    motion = {};
                }
                changed = true;
                continue;
            }

            if (phase == kFallingPhase) {
                if (motion.progress > 0) {
                    motion.progress = static_cast<std::uint8_t>(
                        motion.progress > 5 ? motion.progress - 5 : 0);
                    changed = true;
                    continue;
                }
                if (y + 1 >= level_.height) {
                    state = (state & ~0x3f) | kShatterPhase;
                    motion = {};
                    changed = true;
                    continue;
                }

                const auto below = index(x, static_cast<std::uint16_t>(y + 1));
                bool shatter = false;
                if (player_x_ == x && player_y_ == y + 1) {
                    static_cast<void>(apply_damage(1));
                    shatter = true;
                } else {
                    const auto target = level_.base_tiles[below];
                    if (target != kEmpty) {
                        shatter = true;
                        switch (target) {
                        case 10:
                            level_.base_tiles[below] = kEmpty;
                            level_.state_tiles[below] = -1;
                            object_motions_[below] = {};
                            level_.trigger_tiles[below] = 32;
                            wake_object_physics_near(
                                x, static_cast<std::uint16_t>(y + 1));
                            object_activity_ticks_[below] = kObjectActivityTicks;
                            shatter = false;
                            break;
                        case 19:
                        case 43:
                        case 45:
                        case 46:
                        case 49:
                            remove_enemy_with_effect(below);
                            pending_events_.push_back(GameplayEvent::EnemyHurt);
                            break;
                        case 21:
                            shatter = false;
                            break;
                        case 30:
                            level_.state_tiles[below] = 1;
                            pending_events_.push_back(GameplayEvent::Break);
                            break;
                        default:
                            pending_events_.push_back(GameplayEvent::Boulder);
                            break;
                        }
                    }
                }

                if (shatter) {
                    state = (state & ~0x3f) | kShatterPhase;
                    motion = {};
                    changed = true;
                    continue;
                }

                const auto moved_state = state;
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                object_motions_[tile] = {};
                level_.base_tiles[below] = 44;
                level_.state_tiles[below] = moved_state;
                object_motions_[below] = ObjectMotionState{
                    ObjectMotionPhase::IceFall, 19, 0, 0};
                changed = true;
                continue;
            }

            if (phase == kShatterPhase && (world_ticks_ & 1u) == 0) {
                ++motion.progress;
                if (motion.progress >= kShatterFrames) {
                    level_.base_tiles[tile] = kEmpty;
                    level_.state_tiles[tile] = -1;
                    motion = {};
                }
                changed = true;
            }
        }
    }
    return changed;
}

bool GameplaySession::step_mines() {
    bool changed = false;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 54) {
                continue;
            }

            auto& state = level_.state_tiles[tile];
            const auto elapsed = static_cast<std::uint8_t>(
                std::max(0, state) + 1);
            if (elapsed >= kMineAnimationSteps) {
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                object_motions_[tile] = {};
                changed = true;
                continue;
            }

            if (elapsed == 1) {
                pending_events_.push_back(GameplayEvent::Mine);
            } else if (elapsed == kMineAnimationSteps / 2) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const auto target_x = static_cast<int>(x) + dx;
                        const auto target_y = static_cast<int>(y) + dy;
                        if (!in_bounds(target_x, target_y)) {
                            continue;
                        }
                        const auto target = index(
                            static_cast<std::uint16_t>(target_x),
                            static_cast<std::uint16_t>(target_y));
                        switch (level_.base_tiles[target]) {
                        case 8:
                            level_.base_tiles[target] = 54;
                            level_.state_tiles[target] = 0;
                            object_motions_[target] = {};
                            break;
                        case 10:
                        case 30:
                        case 37:
                            level_.state_tiles[target] = 1;
                            break;
                        case 16:
                        case 19:
                        case 43:
                        case 49:
                            remove_enemy_with_effect(target);
                            break;
                        default:
                            break;
                        }
                        if (player_x_ == static_cast<std::uint16_t>(target_x) &&
                            player_y_ == static_cast<std::uint16_t>(target_y)) {
                            static_cast<void>(apply_damage(1));
                        }
                    }
                }
            }

            state = elapsed;
            object_motions_[tile].progress = 24;
            changed = true;
        }
    }
    return changed;
}

bool GameplaySession::step_sword_knights() {
    bool changed = false;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            const auto top = index(x, y);
            const auto bottom = index(x, static_cast<std::uint16_t>(y + 1));
            if (level_.base_tiles[top] != 16 || level_.base_tiles[bottom] != 16) {
                continue;
            }

            auto& motion = object_motions_[bottom];
            const auto state = level_.state_tiles[bottom];
            const auto direction = (state & 7) == 4 ? 4u : 2u;
            const auto attack_dx = direction == 4 ? 1 : -1;
            const auto attack_x = static_cast<int>(x) + attack_dx;
            const bool player_in_attack_line =
                in_bounds(attack_x, y) &&
                player_x_ == static_cast<std::uint16_t>(attack_x) &&
                (player_y_ == y || player_y_ == y + 1);

            if (motion.progress > 0) {
                motion.progress = static_cast<std::uint8_t>(
                    motion.progress > 1 ? motion.progress - 1 : 0);
                if (player_in_attack_line && motion.progress <= 11) {
                    static_cast<void>(apply_damage(1));
                }
                changed = true;
                continue;
            }

            if (player_in_attack_line && player_motion_ticks_ <= 12) {
                motion.progress = 36;
                motion.phase = ObjectMotionPhase::Idle;
                changed = true;
            }
        }
    }
    return changed;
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
    level_.state_tiles[tile] = 1;
    object_activity_ticks_[tile] = kObjectActivityTicks;
    return true;
}

bool GameplaySession::is_pushable(std::uint8_t base) const noexcept {
    return base == 0 || base == 8 || base == 9 || base == 47;
}

bool GameplaySession::is_falling(std::uint8_t base) const noexcept {
    return base == 0 || base == 1 || base == 8 || base == 9 || base == 47;
}

bool GameplaySession::crush_falling_target(std::size_t tile) {
    switch (level_.base_tiles[tile]) {
    case 11:
    case 19:
    case 43:
    case 45:
    case 46:
    case 49:
        remove_enemy_with_effect(tile);
        pending_events_.push_back(GameplayEvent::EnemyHurt);
        return true;
    case 10:
        if (level_.state_tiles[tile] <= 0) {
            level_.state_tiles[tile] = 1;
        }
        return false;
    default:
        return false;
    }
}

void GameplaySession::remove_enemy_with_effect(std::size_t tile) {
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    level_.base_tiles[tile] = kEmpty;
    level_.state_tiles[tile] = -1;
    object_motions_[tile] = {};
    spawn_effect(
        GameplayEffectKind::EnemyDeath,
        x,
        y,
        0,
        kEnemyDeathEffectSteps);
    // The original decrements the currently active arena, not a per-enemy tag.
    advance_combat_gate();
}

bool GameplaySession::is_patroller(std::uint8_t base) const noexcept {
    return base == 19 || base == 43 || base == 49;
}

void GameplaySession::wake_object_physics_near(
    std::uint16_t center_x,
    std::uint16_t center_y) {
    constexpr int radius = 1;
    for (int y = static_cast<int>(center_y) - radius;
         y <= static_cast<int>(center_y) + radius;
         ++y) {
        for (int x = static_cast<int>(center_x) - radius;
             x <= static_cast<int>(center_x) + radius;
             ++x) {
            if (!in_bounds(x, y)) {
                continue;
            }
            const auto tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(y));
            // cGame.method_345() writes field_336 for every cell in the
            // complete 3x3 neighborhood. The dispatcher decides which of
            // those cells has behavior; this helper must not filter types.
            object_activity_ticks_[tile] = kObjectActivityWakeTicks;
        }
    }
}

void GameplaySession::move_object(
    std::size_t source,
    std::size_t destination,
    ObjectMotionPhase phase,
    std::uint8_t progress,
    std::uint8_t fall_chain) {
    if (source >= level_.tile_count() || destination >= level_.tile_count() ||
        source == destination || level_.base_tiles[source] == kEmpty) {
        return;
    }
    const auto destination_x = static_cast<std::uint16_t>(destination % level_.width);
    const auto destination_y = static_cast<std::uint16_t>(destination / level_.width);
    const auto source_x = static_cast<std::uint16_t>(source % level_.width);
    const auto source_y = static_cast<std::uint16_t>(source / level_.width);
    if ((destination_x == player_x_ && destination_y == player_y_) ||
        level_.base_tiles[destination] != kEmpty) {
        // cGame only commits a move after method_310/method_309 has observed
        // an empty destination. Never overwrite a late-arriving object.
        return;
    }
    const auto moved_base = level_.base_tiles[source];
    auto moved_state = level_.state_tiles[source];
    std::int8_t rotation_steps = 0;
    const auto is_rock_transfer = moved_base == 0 || moved_base == 1 ||
        moved_base == 8 || moved_base == 9 || moved_base == 47;
    const auto writes_transfer_marker =
        phase == ObjectMotionPhase::FallDown ||
        phase == ObjectMotionPhase::RollDownLeft ||
        phase == ObjectMotionPhase::RollDownRight ||
        phase == ObjectMotionPhase::PushedLeft ||
        phase == ObjectMotionPhase::PushedRight;
    if (is_rock_transfer && writes_transfer_marker) {
        // cGame.method_351() writes Integer.MIN_VALUE when an object is
        // committed to a new tile. Keep that activity marker in the raw
        // state; the low direction bits remain independently readable.
        moved_state |= std::numeric_limits<std::int32_t>::min();
    }
    if (is_rock_transfer) {
        // The handset stores the movement direction in the low three bits.
        // The sprite animation supplies the rolling frames; the 0x38 bits
        // are not a free-running rotation accumulator.
        switch (phase) {
        case ObjectMotionPhase::FallDown:
            moved_state = (moved_state & ~7) | 3;
            break;
        case ObjectMotionPhase::PushedLeft:
            moved_state = (moved_state & ~7) | 4;
            break;
        case ObjectMotionPhase::PushedRight:
            moved_state = (moved_state & ~7) | 2;
            break;
        case ObjectMotionPhase::RollDownLeft:
            moved_state = (moved_state & ~7) | 4;
            break;
        case ObjectMotionPhase::RollDownRight:
            moved_state = (moved_state & ~7) | 2;
            break;
        default:
            break;
        }
    }
    level_.base_tiles[destination] = moved_base;
    level_.state_tiles[destination] = moved_state;
    object_motions_[destination] =
        ObjectMotionState{phase, progress, fall_chain, rotation_steps};
    object_activity_ticks_[destination] = kObjectActivityTicks;
    level_.base_tiles[source] = kEmpty;
    level_.state_tiles[source] = -1;
    object_motions_[source] = {};
    object_activity_ticks_[source] = 0;
    // method_351() calls method_345(source), then writes one extra cell at
    // source_y + 2*direction to activity 24. It does not wake a second
    // destination-centered 3x3 region.
    wake_object_physics_near(source_x, source_y);
    if (is_rock_transfer &&
        (phase == ObjectMotionPhase::FallDown ||
         phase == ObjectMotionPhase::RollDownLeft ||
         phase == ObjectMotionPhase::RollDownRight)) {
        const auto extra_y = static_cast<int>(source_y) + 2;
        if (in_bounds(source_x, extra_y)) {
            object_activity_ticks_[index(
                source_x, static_cast<std::uint16_t>(extra_y))] =
                kObjectActivityTicks;
        }
    } else {
        wake_object_physics_near(destination_x, destination_y);
    }
}

void GameplaySession::initialize_combat_gates() {
    combat_gate_remaining_.fill(0);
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
            } else if (target_code == 14 || target_code == 33) {
                target_trigger = (0xff << 8) | target_code;
            }
        }
    }
}

void GameplaySession::activate_combat_gate(std::size_t tile) {
    auto& trigger = level_.trigger_tiles[tile];
    const auto group_state = trigger >> 8;
    trigger = -1;
    if (group_state < 0 || group_state > 255) {
        return;
    }

    const auto group = static_cast<std::uint8_t>(group_state);
    active_combat_gate_ = group;
    pending_events_.push_back(GameplayEvent::Riddle);
    set_combat_gate_targets(group, false);

    int dx = 0;
    int dy = 0;
    switch (player_motion_direction_) {
    case MoveDirection::Left: dx = -1; break;
    case MoveDirection::Right: dx = 1; break;
    case MoveDirection::Up: dy = -1; break;
    case MoveDirection::Down: dy = 1; break;
    }
    const auto adjacent_x = static_cast<int>(player_x_) + dx;
    const auto adjacent_y = static_cast<int>(player_y_) + dy;
    if (in_bounds(adjacent_x, adjacent_y)) {
        close_door(
            static_cast<std::uint16_t>(adjacent_x),
            static_cast<std::uint16_t>(adjacent_y));
    }

    if (combat_gate_remaining_[group] == 0) {
        set_combat_gate_targets(group, true);
        active_combat_gate_ = -1;
    }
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
                const auto state = target_trigger >> 8;
                const auto next_state = open ? 0 : 0xff;
                if (state != next_state) {
                    target_trigger = (next_state << 8) | code;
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

void GameplaySession::advance_combat_gate() {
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
            case 35:
            case 37:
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
        case 9:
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
        // The final entrance step already placed the hero on the spawn tile.
        // Do not leave a one-tile interpolation counter behind; that counter
        // is only for an in-flight step and otherwise renders a backward hop.
        player_motion_ticks_ = 0;
        player_motion_started_tick_.reset();
        transition_ticks_ = 0;
        if (player_x_ >= 2) {
            close_door(static_cast<std::uint16_t>(player_x_ - 2), player_y_);
        }
        const auto trigger = level_.trigger_tiles[index(player_x_, player_y_)];
        if ((trigger & 0xff) == 4) {
            const auto checkpoint_order = static_cast<std::uint16_t>(
                std::max(0, trigger >> 8));
            next_checkpoint_order_ = std::max<std::uint16_t>(
                next_checkpoint_order_,
                static_cast<std::uint16_t>(checkpoint_order + 1u));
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
        if ((state & 0xf0) == 0) {
            return;
        }
        trigger = ((state & ~0xf0) << 8) | kDoorTrigger;
        if ((state & kRuntimeDoorState) != 0 &&
            (state & kCombatDoorState) == 0) {
            set_linked_lock_animation(
                static_cast<std::uint8_t>((state >> 8) & 0xff),
                false);
        }
        pending_events_.push_back(GameplayEvent::DoorClose);
    }
}

void GameplaySession::capture_checkpoint(bool emit_event) {
    checkpoint_level_ = level_;
    checkpoint_player_x_ = player_x_;
    checkpoint_player_y_ = player_y_;
    checkpoint_next_checkpoint_order_ = next_checkpoint_order_;
    checkpoint_diamonds_collected_ = diamonds_collected_;
    checkpoint_special_collectibles_collected_ = special_collectibles_collected_;
    checkpoint_gold_keys_ = gold_keys_;
    checkpoint_silver_keys_ = silver_keys_;
    checkpoint_special_collectible_markers_ = special_collectible_markers_;
    checkpoint_processed_markers_ = processed_markers_;
    checkpoint_object_motions_ = object_motions_;
    checkpoint_object_activity_ticks_ = object_activity_ticks_;
    checkpoint_ice_beams_ = ice_beams_;
    checkpoint_diamond_gate_tile_ = diamond_gate_tile_;
    checkpoint_diamond_gate_remaining_ = diamond_gate_remaining_;
    checkpoint_color_switch_progress_ = color_switch_progress_;
    checkpoint_color_switch_direction_ = color_switch_direction_;
    checkpoint_combat_gate_remaining_ = combat_gate_remaining_;
    checkpoint_active_combat_gate_ = active_combat_gate_;
    if (emit_event) {
        pending_events_.push_back(GameplayEvent::Checkpoint);
    }
}

}  // namespace dr
