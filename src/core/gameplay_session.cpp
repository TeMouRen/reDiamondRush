#include "core/gameplay_session.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>

#include "core/chest_rules.hpp"
#include "core/player_animation_rules.hpp"

namespace dr {
namespace {

constexpr std::uint8_t kEmpty = 0xff;
constexpr std::int32_t kTileSize = 24;
constexpr std::uint8_t kEntrance = 79;
constexpr std::uint8_t kDiamond = 1;
constexpr std::uint8_t kSpecialCollectible = 2;
constexpr std::uint8_t kExitTrigger = 5;
constexpr std::uint8_t kAutoWalkExitTrigger = 28;
constexpr std::uint8_t kDoorTrigger = 7;
constexpr std::uint8_t kStateGateTrigger = 3;
constexpr std::array<std::uint8_t, 3> kDiggableTerrainFramesByWorld{8, 6, 7};
constexpr std::int32_t kRuntimeDoorState = 0x10000;
constexpr std::int32_t kCombatDoorState = 0x20000;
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
constexpr std::uint8_t kToolImpactEffectSteps = 8;
// gen0.f[3], animation 0 has durations 2+2+1+1+2+2+2 in the source asset.
constexpr std::uint8_t kMineAnimationSteps = 12;
constexpr std::uint8_t kHookStep = 6;
constexpr std::uint8_t kHookMotionUnits = 18;
constexpr std::uint8_t kHookSegmentStartActivityTicks = 30;
constexpr std::uint8_t kUnlockCommitStep = 2;
constexpr std::uint8_t kUnlockAnimationSteps = 17;
constexpr std::uint8_t kUpStrikeAnimationSteps = 11;
constexpr std::uint8_t kHorizontalStrikeAnimationSteps = 12;
constexpr std::uint8_t kVerticalBlockedStrikeAnimationSteps = 16;
constexpr std::uint8_t kHorizontalBlockedStrikeAnimationSteps = 17;
constexpr std::uint8_t kIceProjectileStep = 12;
constexpr std::uint8_t kIceProjectileSpawnOffset = 18;
constexpr std::uint8_t kIceProjectileImpactSteps = 14;
constexpr std::uint8_t kPatrollerMotionUnits = 21;
constexpr std::uint8_t kPatrollerMotionStep = 3;
constexpr std::uint8_t kWallCrawlerMotionUnits = 18;
constexpr std::uint8_t kWallCrawlerMotionStep = 5;
constexpr std::int32_t kPatrollerStoredDirectionMask = 0x7000;
constexpr std::int32_t kPatrollerTargetXMask = 0x00fe0000;
constexpr std::int32_t kPatrollerTargetYMask = 0x7f000000;
constexpr std::int32_t kMonkeyAnimationTickMask = 0x001fe000;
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

constexpr std::uint8_t opposite_direction(std::uint8_t direction) noexcept {
    switch (direction) {
    case 1: return 3;
    case 2: return 4;
    case 3: return 1;
    case 4: return 2;
    default: return 0;
    }
}

constexpr std::uint8_t direction_code(MoveDirection direction) noexcept {
    switch (direction) {
    case MoveDirection::Up: return 1;
    case MoveDirection::Right: return 2;
    case MoveDirection::Down: return 3;
    case MoveDirection::Left: return 4;
    }
    return 0;
}

constexpr MoveDirection move_direction(std::uint8_t direction) noexcept {
    switch (direction) {
    case 1: return MoveDirection::Up;
    case 2: return MoveDirection::Right;
    case 3: return MoveDirection::Down;
    case 4: return MoveDirection::Left;
    default: return MoveDirection::Up;
    }
}

constexpr std::uint8_t monkey_animation_duration(std::uint8_t animation) noexcept {
    constexpr std::array<std::uint8_t, 11> kDurations{
        16, 16, 6, 6, 12, 12, 12, 12, 12, 12, 100};
    return animation < kDurations.size() ? kDurations[animation] : 1;
}

constexpr std::uint8_t ice_wasp_animation_duration(std::uint8_t animation) noexcept {
    switch (animation) {
    case 0:
    case 1:
    case 2:
    case 3:
        return 28;
    case 4:
    case 5:
    case 6:
    case 7:
        return 16;
    case 8:
    case 9:
    case 15:
    case 16:
    case 17:
        return 2;
    case 10:
    case 11:
        return 8;
    default:
        return 1;
    }
}

constexpr std::uint8_t ice_wasp_projectile_tick(std::uint8_t animation) noexcept {
    // gen3.f entry 7 animations 4..7 begin with a two-tick AFrame.
    // cGame.method_312() fires at method_205(sprite, animation, 1), the end
    // of that first AFrame, rather than at an arbitrary global tick.
    return animation >= 4 && animation <= 7 ? 2 : 0;
}

bool is_contact_enemy(std::uint8_t base) noexcept {
    return base == 19 || base == 43 || base == 45 || base == 46 || base == 49;
}

bool is_crushable_enemy(std::uint8_t base) noexcept {
    // cGame.method_351() has one additional rock-only target (base 11).
    // It remains a solid tile for hero movement, so it must not be folded
    // into is_contact_enemy().
    return base == 11 || base == 16 || is_contact_enemy(base);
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

std::uint8_t combat_gate_enemy_message(const WorldLevel& level) noexcept {
    if (level.world_index == 0 && level.archive_level_index == 8) {
        return 51;
    }
    if (level.world_index == 1 && level.archive_level_index == 9) {
        return 52;
    }
    if (level.world_index == 2 && level.archive_level_index == 10) {
        return 53;
    }
    return 56;
}

}  // namespace

GameplaySession::GameplaySession(
    WorldLevel level,
    bool play_door_transitions,
    std::uint8_t max_health,
    std::uint8_t tool_state,
    std::uint8_t player_lives,
    bool diving_gear)
    : level_(std::move(level)),
      max_health_(std::max<std::uint8_t>(1, max_health)),
      tool_state_(tool_state),
      diving_gear_(diving_gear),
      lives_(player_lives),
      play_door_transitions_(play_door_transitions) {
    if (level_.environment_tiles.size() != level_.tile_count()) {
        level_.environment_tiles.assign(level_.tile_count(), 0);
    }
    health_ = max_health_;
    normalize_loaded_level();
    initialize_water();
    initialize_combat_gates();
    initialize_ice_lasers();
    rebuild_linked_door_states();
    object_motions_.assign(level_.tile_count(), {});
    object_activity_ticks_.assign(level_.tile_count(), 0);
    if (is_angkor_boss() && level_.width == 35 && level_.height == 14) {
        // cGame.loadLevelData() selects special type 4 for w0/l8 and
        // initializes field_180=0, field_182=3, field_183=0.
        angkor_boss_.active = true;
        angkor_boss_.health = 3;
        angkor_boss_.phase = 0;
        angkor_boss_.animation = 0;
        angkor_boss_.anchor_x = 10 * kTileSize;
        // method_186() uses var4=-1000 in phases 0 and 6, so the b0.f
        // sprite begins 1000 pixels below its arena anchor.
        angkor_boss_.anchor_y = 1256;
    }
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
        case 9:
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
    if (hurt_ticks_ > 0 || burn_ticks_ > 0 || death_ticks_ > 0 || suicide_ticks_ > 0 ||
        health_ == 0) {
        return MoveResult::Blocked;
    }
    push_attempted_ = false;
    if (player_frozen_) {
        consume_freeze_input(direction);
        return MoveResult::Moved;
    }
    if (entering_ || exiting_ || combat_gate_cutscene_phase_ != 0 ||
        chest_tile_ || treasure_completion_ticks_ || action_active_) {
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
    const auto target_trigger_value = level_.trigger_tiles[target_index];
    const auto target_trigger = static_cast<std::uint8_t>(target_trigger_value & 0xff);
    const bool water_blocks_base_dispatch =
        level_.environment_tiles[target_index] != 0 && !diving_gear_;
    const bool foreground_already_allows_entry =
        (target_trigger == kStateGateTrigger && (target_trigger_value >> 8) < 3) ||
        target_trigger == kExitTrigger;
    if (water_blocks_base_dispatch && !foreground_already_allows_entry) {
        // a_boolean_int_int_boolean()/method_288(): field_330[10] is the
        // persistent diving-equipment flag. Without it a non-zero field_500
        // target skips the base-layer switch. Foreground 3 below state 3 and
        // foreground 5 may already have accepted entry before that skip.
        return MoveResult::Blocked;
    }
    // Java aBoolean() lets foreground-3 states below 3 continue into the
    // player-layer switch, but state 3 and above skip that switch and block.
    if (target_trigger == kStateGateTrigger && (target_trigger_value >> 8) >= 3) {
        return MoveResult::Blocked;
    }
    // Java aBoolean() handles a closed foreground-7 door before dispatching
    // the player layer. Keep that gate ahead of enemy entry and pushing too;
    // otherwise a rock or dynamic enemy can bypass the closed door.
    if (is_closed_door(target_x, target_y)) {
        return MoveResult::Blocked;
    }
    if (!water_blocks_base_dispatch && (target_base == 46 || target_base == 49)) {
        // Java aBoolean() blocks player-layer 49 explicitly; base 46 reaches
        // the same blocked result through its default branch. Their object
        // dispatch and hazard collision paths remain separate from entry.
        return MoveResult::Blocked;
    }
    if (!water_blocks_base_dispatch &&
        (target_base == 19 || target_base == 43 || target_base == 45)) {
        // cGame.method_288() enters these dynamic enemy tiles. Contact is
        // resolved by the following method_304() object-dispatch frame, not
        // by the input method before the player changes tiles. This is what
        // permits a player to cross an enemy during the hurt invulnerability
        // window and keeps stunned enemies non-solid.
        player_x_ = static_cast<std::uint16_t>(target_x);
        player_y_ = static_cast<std::uint16_t>(target_y);
        player_motion_ticks_ = 18;
        player_motion_started_tick_ = world_ticks_ + 1;
        player_motion_direction_ = direction;
        crush_ticks_ = 0;
        crush_timeout_ticks_ = kCrushTimeoutSteps;
        crush_pressure_active_ = false;
        wake_object_physics_near(source_x, source_y);
        wake_object_physics_near(player_x_, player_y_);
        return MoveResult::Moved;
    }
    if (water_blocks_base_dispatch) {
        // The accepting foreground branch owns var15 in method_288(); the
        // water flag keeps the player-layer switch from overriding it.
    } else if (target_base == 48) {
        pushed = try_push_two_cell_ice_object(target_x, target_y, dx, dy);
        if (!pushed) {
            push_attempted_ = dx != 0;
            return MoveResult::Blocked;
        }
    } else if (is_pushable(target_base)) {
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
        // Java's empty-target branch also rejects the cell immediately next
        // to an extended retractable spike before committing the move. The
        // original stores the slow and fast extension as two global timers,
        // so reproduce that predicate instead of using rendered occupancy.
        const auto target_blocked_by_retractable_spike =
            target_base == kEmpty &&
            retractable_spike_blocks_player_entry(target_x, target_y);
        if (!can_enter(target_x, target_y) ||
            below_target_is_falling_rock ||
            target_blocked_by_retractable_spike) {
            // The original method_288 keeps the hero in place but carries the
            // horizontal push bit through to the push animation when a
            // falling rock owns the landing cell below the empty target.
            if (below_target_is_falling_rock) {
                push_attempted_ = true;
            }
            return MoveResult::Blocked;
        }
    }

    player_x_ = static_cast<std::uint16_t>(target_x);
    player_y_ = static_cast<std::uint16_t>(target_y);
    player_turning_ = false;
    player_motion_ticks_ = 18;
    player_motion_started_tick_ = world_ticks_ + 1;
    player_motion_direction_ = direction;
    crush_ticks_ = 0;
    crush_timeout_ticks_ = kCrushTimeoutSteps;
    crush_pressure_active_ = false;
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
            chest_reward_amount_ = 0;
        }
    } else {
        collected = collect_at_player();
    }
    if (is_angkor_level5() &&
        (level_.trigger_tiles[player_tile] & 0xff) == 1) {
        trigger_angkor_level5_line(player_tile);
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
    const auto exit_trigger = static_cast<std::uint8_t>(
        level_.trigger_tiles[player_tile] & 0xff);
    if (exit_trigger == kExitTrigger || exit_trigger == kAutoWalkExitTrigger) {
        if (!play_door_transitions_) {
            completed_ = true;
            return MoveResult::Completed;
        }
        // Java case 28 sets xBoolean just like case 5. The update loop then
        // owns the player's direction until the hero leaves the stage; the
        // existing transition state provides the same input lock here.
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
    if (completed_ || dead_ || hurt_ticks_ > 0 || burn_ticks_ > 0 || death_ticks_ > 0 ||
        suicide_ticks_ > 0 ||
        health_ == 0 || entering_ || exiting_ || combat_gate_cutscene_phase_ != 0 ||
        chest_tile_ || treasure_completion_ticks_ ||
        player_motion_ticks_ > 0 || action_active_) {
        return false;
    }
    const auto tile = index(player_x_, player_y_);
    if (player_x_ != checkpoint_player_x_ || player_y_ != checkpoint_player_y_ ||
        (level_.trigger_tiles[tile] & 0xff) != 4) {
        // cGame.method_227() refuses to enter the tool-target scan while the
        // player's current segment-0 water visual is the settled head (7/8).
        // This gate is after the checkpoint branch: a checkpoint action still
        // restores even when an old water segment overlaps the checkpoint.
        const auto current_water_visual = level_.environment_tiles.size() ==
                level_.tile_count()
            ? water_segment_state(level_.environment_tiles[tile], 0).visual_state
            : std::uint8_t{0};
        if (current_water_visual == 7 || current_water_visual == 8) {
            return false;
        }
        if (tool_state_ == 0) {
            return false;
        }
        return begin_tool_action(direction);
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
    crush_timeout_returned_this_step_ = false;
    player_animation_gated_this_step_ =
        hurt_ticks_ > 0 || burn_ticks_ > 0 || death_ticks_ > 0 ||
        suicide_ticks_ > 0 || entering_ || exiting_ || player_frozen_ ||
        combat_gate_cutscene_phase_ != 0 || chest_tile_.has_value() ||
        action_active_;
    enemy_attack_locked_this_step_ = action_active_ &&
        player_hammer_animation_is_active(player_animation_for_enemy_logic());
    if (crush_pressure_active_ && crush_timeout_ticks_ > 0) {
        --crush_timeout_ticks_;
    }
    if (combat_gate_message_ticks_ > 0) {
        --combat_gate_message_ticks_;
    }
    advance_effects();
    static_cast<void>(step_linked_doors());
    if (treasure_completion_ticks_) {
        ++*treasure_completion_ticks_;
        if (*treasure_completion_ticks_ > 140) {
            completed_ = true;
            return MoveResult::Completed;
        }
    }
    const bool burn_was_active = burn_ticks_ > 0;
    const bool hurt_was_active = hurt_ticks_ > 0;
    bool death_started_this_step = false;
    if (burn_was_active) {
        --burn_ticks_;
        if (burn_ticks_ == 0) {
            if (health_ == 0) {
                death_ticks_ = kDeathTransitionSteps;
                death_started_this_step = true;
                pending_events_.push_back(GameplayEvent::HeroDeath);
            } else {
                invulnerability_ticks_ = kDamageInvulnerabilitySteps;
            }
        }
    } else if (hurt_was_active) {
        --hurt_ticks_;
        invulnerability_ticks_ = kDamageInvulnerabilitySteps;
        if (hurt_ticks_ == 0 && health_ == 0) {
            death_ticks_ = kDeathTransitionSteps;
            death_started_this_step = true;
            pending_events_.push_back(GameplayEvent::HeroDeath);
        }
    } else if (invulnerability_ticks_ > 0) {
        --invulnerability_ticks_;
    }
    if (death_ticks_ > 0 && !death_started_this_step) {
        --death_ticks_;
        if (death_ticks_ == 0) {
            return finish_player_death();
        }
    }
    if (suicide_ticks_ > 0) {
        --suicide_ticks_;
        if (suicide_ticks_ == 0) {
            return finish_player_death();
        }
    }
    if (entering_ || exiting_) {
        return step_transition();
    }
    const auto advance_player_motion = [this]() {
        if (player_motion_ticks_ == 0) {
            player_motion_started_tick_.reset();
            player_turning_ = false;
            return;
        }
        // A hit can start knockback from inside the same world scan. In that
        // case the scheduled start is one tick ahead and must not be consumed
        // by the tail of the current frame. Input-driven movement schedules
        // the same boundary at the beginning of the next frame.
        if (player_motion_started_tick_ &&
            *player_motion_started_tick_ >= world_ticks_) {
            player_motion_started_tick_.reset();
            return;
        }
        player_motion_ticks_ = static_cast<std::uint8_t>(
            player_motion_ticks_ > 6 ? player_motion_ticks_ - 6 : 0);
        if (player_motion_ticks_ == 0) {
            player_motion_started_tick_.reset();
            player_turning_ = false;
        }
    };
    if (combat_gate_cutscene_phase_ != 0) {
        // Target i.aO() keeps scanning nearby map objects while i.aN()
        // advances the combat-gate camera later in the same frame.
        static_cast<void>(settle_world());
        if (crush_timeout_returned_this_step_) {
            return dead_ ? MoveResult::Died : MoveResult::Moved;
        }
        advance_player_motion();
        const auto result = step_combat_gate_cutscene();
        return dead_ ? MoveResult::Died : result;
    }
    if (player_motion_ticks_ <= 6) {
        static_cast<void>(try_unlock_adjacent_lock());
    }
    if (action_active_) {
        static_cast<void>(step_action());
        // cGame.method_263() is followed by method_304() in the same update,
        // including the frame that finishes the hook pull. Do not defer the
        // freshly transferred boulder's falling scan to the next tick.
        static_cast<void>(settle_world());
        if (crush_timeout_returned_this_step_) {
            return dead_ ? MoveResult::Died : MoveResult::Moved;
        }
        advance_player_motion();
        if (combat_gate_cutscene_phase_ != 0) {
            const auto result = step_combat_gate_cutscene();
            return dead_ ? MoveResult::Died : result;
        }
        return dead_ ? MoveResult::Died : MoveResult::Moved;
    }
    if (chest_tile_) {
        const auto collected = step_chest();
        static_cast<void>(settle_world());
        if (crush_timeout_returned_this_step_) {
            return dead_ ? MoveResult::Died : MoveResult::Moved;
        }
        advance_player_motion();
        if (combat_gate_cutscene_phase_ != 0) {
            const auto result = step_combat_gate_cutscene();
            return dead_ ? MoveResult::Died : result;
        }
        if (dead_) {
            return MoveResult::Died;
        }
        return collected ? MoveResult::Collected : MoveResult::Moved;
    }
    static_cast<void>(settle_world());
    if (crush_timeout_returned_this_step_) {
        return dead_ ? MoveResult::Died : MoveResult::Moved;
    }
    advance_player_motion();
    if (combat_gate_cutscene_phase_ != 0) {
        const auto result = step_combat_gate_cutscene();
        return dead_ ? MoveResult::Died : result;
    }
    return dead_ ? MoveResult::Died : MoveResult::Moved;
}

bool GameplaySession::suicide() {
    if (dead_ || completed_ || health_ == 0 || hurt_ticks_ > 0 || burn_ticks_ > 0 ||
        death_ticks_ > 0 || suicide_ticks_ > 0 || crush_ticks_ > 0 ||
        player_frozen_ || entering_ || exiting_ || combat_gate_cutscene_phase_ != 0 ||
        chest_tile_ || treasure_completion_ticks_ ||
        player_motion_ticks_ > 0 || action_active_) {
        return false;
    }
    suicide_ticks_ = kSuicideAnimationSteps;
    pending_events_.push_back(GameplayEvent::HeroDeath);
    return true;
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
    diving_gear_ = checkpoint_diving_gear_;
    special_collectible_markers_ = checkpoint_special_collectible_markers_;
    processed_markers_ = checkpoint_processed_markers_;
    object_motions_ = checkpoint_object_motions_;
    object_activity_ticks_ = checkpoint_object_activity_ticks_;
    if (object_activity_ticks_.size() != level_.tile_count()) {
        object_activity_ticks_.assign(level_.tile_count(), 0);
    }
    ice_beams_ = checkpoint_ice_beams_;
    water_flows_ = checkpoint_water_flows_;
    water_sources_ = checkpoint_water_sources_;
    water_controller_ = checkpoint_water_controller_;
    water_flow_directions_ = checkpoint_water_flow_directions_;
    water_reflow_queue_ = checkpoint_water_reflow_queue_;
    diamond_gate_tile_ = checkpoint_diamond_gate_tile_;
    diamond_gate_remaining_ = checkpoint_diamond_gate_remaining_;
    color_switch_progress_ = checkpoint_color_switch_progress_;
    color_switch_direction_ = checkpoint_color_switch_direction_;
    combat_gate_remaining_ = checkpoint_combat_gate_remaining_;
    active_combat_gate_ = checkpoint_active_combat_gate_;
    combat_gate_cutscene_target_x_ = -1;
    combat_gate_cutscene_target_y_ = -1;
    combat_gate_cutscene_phase_ = 0;
    combat_gate_cutscene_delay_ = 0;
    combat_gate_message_text_ = 57;
    combat_gate_message_ticks_ = 0;
    combat_camera_focus_x_ = static_cast<std::int32_t>(player_x_) * kTileSize;
    combat_camera_focus_y_ = static_cast<std::int32_t>(player_y_) * kTileSize;
    combat_camera_target_x_ = combat_camera_focus_x_;
    combat_camera_target_y_ = combat_camera_focus_y_;
    angkor_level5_stage_ = checkpoint_angkor_level5_stage_;
    angkor_level5_fire_line_ = checkpoint_angkor_level5_fire_line_;
    angkor_level5_flash_ticks_ = 0;
    angkor_level5_pillar_animation_ = 0;
    angkor_level5_pillar_animation_tick_ = 0;
    angkor_level5_fire_animation_ = 2;
    angkor_level5_fire_animation_tick_ = 0;
    angkor_boss_ = checkpoint_angkor_boss_;
    if (is_angkor_level5() && in_bounds(18, 63)) {
        // cGame.method_347() removes the pressure boulder when restoring a
        // checkpoint, so the trigger cannot immediately restart the chase.
        const auto pressure_tile = index(18, 63);
        level_.base_tiles[pressure_tile] = kEmpty;
        level_.state_tiles[pressure_tile] = -1;
        object_motions_[pressure_tile] = {};
        object_activity_ticks_[pressure_tile] = 0;
    }
    color_switch_advanced_tick_ = world_ticks_;
    health_ = max_health_;
    invulnerability_ticks_ = 0;
    hurt_ticks_ = 0;
    burn_ticks_ = 0;
    death_ticks_ = 0;
    suicide_ticks_ = 0;
    crush_ticks_ = 0;
    crush_timeout_ticks_ = kCrushTimeoutSteps;
    crush_pressure_active_ = false;
    player_animation_gated_this_step_ = false;
    enemy_attack_locked_this_step_ = false;
    crush_timeout_returned_this_step_ = false;
    player_motion_ticks_ = 0;
    player_motion_started_tick_.reset();
    player_turning_ = false;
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
    chest_reward_amount_ = 0;
    treasure_completion_ticks_.reset();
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

bool GameplaySession::diving_gear() const noexcept {
    return diving_gear_;
}

std::uint8_t GameplaySession::invulnerability_ticks() const noexcept {
    return invulnerability_ticks_;
}

std::uint8_t GameplaySession::hurt_ticks() const noexcept {
    return hurt_ticks_;
}

std::uint8_t GameplaySession::burn_ticks() const noexcept {
    return burn_ticks_;
}

std::uint8_t GameplaySession::death_ticks() const noexcept {
    return death_ticks_;
}

std::uint8_t GameplaySession::suicide_ticks() const noexcept {
    return suicide_ticks_;
}

std::uint8_t GameplaySession::crush_ticks() const noexcept {
    return crush_ticks_;
}

std::uint8_t GameplaySession::player_motion_ticks() const noexcept {
    return player_motion_ticks_;
}

bool GameplaySession::player_turning() const noexcept {
    return player_turning_;
}

MoveDirection GameplaySession::player_motion_direction() const noexcept {
    return player_motion_direction_;
}

void GameplaySession::begin_player_turn(MoveDirection direction) {
    player_motion_direction_ = direction;
    player_motion_ticks_ = 18;
    player_motion_started_tick_ = world_ticks_ + 1;
    player_turning_ = true;
}

void GameplaySession::mark_player_input_committed_after_world_step() noexcept {
    if (player_motion_started_tick_ &&
        *player_motion_started_tick_ == world_ticks_ + 1) {
        *player_motion_started_tick_ = world_ticks_;
    }
}

void GameplaySession::reset_push_hold_counter() noexcept {
    // Source aXInt is reset by UVoid's no-direction branch. A push is
    // accepted only after aBoolean() has decremented 6 through -1.
    push_hold_counter_ = 6;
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

const std::array<WaterFlowState, 16>&
GameplaySession::water_flows() const noexcept {
    return water_flows_;
}

const std::array<std::int8_t, 16>&
GameplaySession::water_flow_directions() const noexcept {
    return water_flow_directions_;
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

std::uint16_t GameplaySession::chest_reward_amount() const noexcept {
    return chest_reward_amount_;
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

bool GameplaySession::combat_gate_cutscene_active() const noexcept {
    return combat_gate_cutscene_phase_ != 0;
}

std::int32_t GameplaySession::combat_camera_focus_x() const noexcept {
    return combat_camera_focus_x_;
}

std::int32_t GameplaySession::combat_camera_focus_y() const noexcept {
    return combat_camera_focus_y_;
}

std::uint8_t GameplaySession::combat_gate_message_text() const noexcept {
    return combat_gate_message_text_;
}

std::uint8_t GameplaySession::combat_gate_message_ticks() const noexcept {
    return combat_gate_message_ticks_;
}

AngkorLevel5State GameplaySession::angkor_level5_state() const noexcept {
    return AngkorLevel5State{
        is_angkor_level5(),
        angkor_level5_stage_,
        angkor_level5_fire_line_,
        angkor_level5_pillar_animation_,
        angkor_level5_pillar_animation_tick_,
        angkor_level5_fire_animation_,
        angkor_level5_flash_ticks_};
}

AngkorBossState GameplaySession::angkor_boss_state() const noexcept {
    return angkor_boss_;
}

std::uint64_t GameplaySession::state_fingerprint() const noexcept {
    constexpr std::uint64_t offset = 1469598103934665603ull;
    constexpr std::uint64_t prime = 1099511628211ull;
    auto hash = offset;
    const auto mix = [&hash](std::uint8_t value) {
        hash ^= value;
        hash *= prime;
    };
    const auto mix_int32 = [&mix](std::int32_t value) {
        const auto bits = static_cast<std::uint32_t>(value);
        mix(static_cast<std::uint8_t>(bits));
        mix(static_cast<std::uint8_t>(bits >> 8u));
        mix(static_cast<std::uint8_t>(bits >> 16u));
        mix(static_cast<std::uint8_t>(bits >> 24u));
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
    mix(static_cast<std::uint8_t>(diving_gear_));
    mix(level_.world_index);
    mix(invulnerability_ticks_);
    mix(hurt_ticks_);
    mix(burn_ticks_);
    mix(death_ticks_);
    mix(suicide_ticks_);
    mix(crush_ticks_);
    mix(crush_timeout_ticks_);
    mix(static_cast<std::uint8_t>(crush_pressure_active_));
    mix(player_motion_ticks_);
    mix(static_cast<std::uint8_t>(player_turning_));
    mix_int32(push_hold_counter_);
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
    mix(static_cast<std::uint8_t>(chest_reward_amount_));
    mix(static_cast<std::uint8_t>(chest_reward_amount_ >> 8u));
    mix(static_cast<std::uint8_t>(treasure_completion_ticks_.has_value()));
    mix(static_cast<std::uint8_t>(treasure_completion_ticks_.value_or(0)));
    mix(static_cast<std::uint8_t>(treasure_completion_ticks_.value_or(0) >> 8u));
    mix(static_cast<std::uint8_t>(action_active_));
    mix(static_cast<std::uint8_t>(action_kind_));
    mix(static_cast<std::uint8_t>(action_hit_applied_));
    mix(action_ticks_);
    mix(action_animation_);
    mix(static_cast<std::uint8_t>(action_direction_));
    mix(static_cast<std::uint8_t>(unlock_tile_.value_or(level_.tile_count())));
    mix(static_cast<std::uint8_t>(active_combat_gate_));
    mix(static_cast<std::uint8_t>(combat_gate_cutscene_target_x_));
    mix(static_cast<std::uint8_t>(combat_gate_cutscene_target_y_));
    mix(combat_gate_cutscene_phase_);
    mix(combat_gate_cutscene_delay_);
    mix(combat_gate_message_text_);
    mix(combat_gate_message_ticks_);
    mix_int32(combat_camera_focus_x_);
    mix_int32(combat_camera_focus_y_);
    mix_int32(combat_camera_target_x_);
    mix_int32(combat_camera_target_y_);
    for (const auto remaining : combat_gate_remaining_) {
        mix(remaining);
    }
    for (const auto text : combat_gate_message_text_by_group_) {
        mix(text);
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
    mix(angkor_level5_stage_);
    mix(static_cast<std::uint8_t>(angkor_level5_fire_line_));
    mix(static_cast<std::uint8_t>(angkor_level5_fire_line_ >> 8));
    mix(angkor_level5_pillar_animation_);
    mix(static_cast<std::uint8_t>(angkor_level5_pillar_animation_tick_));
    mix(static_cast<std::uint8_t>(angkor_level5_pillar_animation_tick_ >> 8));
    mix(angkor_level5_fire_animation_);
    mix(static_cast<std::uint8_t>(angkor_level5_flash_ticks_));
    mix(static_cast<std::uint8_t>(angkor_level5_flash_ticks_ >> 8));
    mix(static_cast<std::uint8_t>(angkor_boss_.active));
    mix(static_cast<std::uint8_t>(angkor_boss_.defeated));
    mix(angkor_boss_.phase);
    const auto boss_phase_ticks = static_cast<std::uint16_t>(
        angkor_boss_.phase_ticks);
    mix(static_cast<std::uint8_t>(boss_phase_ticks));
    mix(static_cast<std::uint8_t>(boss_phase_ticks >> 8));
    mix(angkor_boss_.health);
    mix(angkor_boss_.lane);
    mix(angkor_boss_.animation);
    mix(static_cast<std::uint8_t>(angkor_boss_.animation_tick));
    mix(static_cast<std::uint8_t>(angkor_boss_.animation_tick >> 8));
    mix(static_cast<std::uint8_t>(angkor_boss_.attack_ticks));
    mix(angkor_boss_.damage_phase);
    mix(static_cast<std::uint8_t>(angkor_boss_.auxiliary_active));
    mix(angkor_boss_.auxiliary_animation);
    mix(static_cast<std::uint8_t>(angkor_boss_.auxiliary_animation_tick));
    mix(static_cast<std::uint8_t>(angkor_boss_.auxiliary_animation_tick >> 8));
    mix(static_cast<std::uint8_t>(angkor_boss_.attack_locked));
    mix(static_cast<std::uint8_t>(angkor_boss_.attack_active));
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
    for (const auto value : level_.environment_tiles) {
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
    for (const auto& flow : water_flows_) {
        mix(static_cast<std::uint8_t>(flow.active));
        mix(flow.mode);
        mix(static_cast<std::uint8_t>(flow.x));
        mix(static_cast<std::uint8_t>(flow.x >> 8));
        mix(static_cast<std::uint8_t>(flow.y));
        mix(static_cast<std::uint8_t>(flow.y >> 8));
        mix(flow.segment);
        mix(static_cast<std::uint8_t>(flow.direction));
        mix(flow.volume_capacity);
        mix(flow.volume_filled);
        mix(static_cast<std::uint8_t>(flow.pool_right_x));
        mix(static_cast<std::uint8_t>(flow.pool_right_x >> 8));
        mix(static_cast<std::uint8_t>(flow.pool_y));
        mix(static_cast<std::uint8_t>(flow.pool_y >> 8));
        mix(flow.fill_segment);
        mix(flow.fill_phase);
        mix(flow.run_width);
        mix(flow.partial_segment);
        mix(flow.source_slot);
        mix(static_cast<std::uint8_t>(flow.overflow));
    }
    for (const auto direction : water_flow_directions_) {
        mix(static_cast<std::uint8_t>(direction));
    }
    const auto reflow_queue_size = static_cast<std::uint64_t>(
        water_reflow_queue_.size());
    for (std::size_t byte = 0; byte < sizeof(reflow_queue_size); ++byte) {
        mix(static_cast<std::uint8_t>(reflow_queue_size >> (byte * 8u)));
    }
    for (const auto& request : water_reflow_queue_) {
        mix(static_cast<std::uint8_t>(request.x));
        mix(static_cast<std::uint8_t>(request.x >> 8));
        mix(static_cast<std::uint8_t>(request.y));
        mix(static_cast<std::uint8_t>(request.y >> 8));
        mix(static_cast<std::uint8_t>(request.direction));
    }
    for (const auto& source : water_sources_) {
        mix(source.mode);
        mix(source.direction);
        mix(source.remaining);
        mix(source.initial);
        mix(static_cast<std::uint8_t>(source.x));
        mix(static_cast<std::uint8_t>(source.x >> 8));
        mix(static_cast<std::uint8_t>(source.y));
        mix(static_cast<std::uint8_t>(source.y >> 8));
    }
    mix(water_controller_.dispatcher_mode);
    mix(static_cast<std::uint8_t>(water_controller_.activate_sources));
    mix(static_cast<std::uint8_t>(water_controller_.pool_tick));
    mix(static_cast<std::uint8_t>(water_controller_.pool_tick >> 8));
    mix(water_controller_.partial_segment);
    mix(static_cast<std::uint8_t>(water_controller_.active_pool_flow));
    mix(static_cast<std::uint8_t>(water_controller_.reflow_flow));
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
    const bool supported_by_water_surface =
        level_.environment_tiles.size() == level_.tile_count() &&
        level_.environment_tiles[source] != 0 &&
        level_.environment_tiles[above] == 0;
    if (level_.base_tiles[below] == kEmpty && !supported_by_water_surface) {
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

bool GameplaySession::step_wind_foregrounds(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = false;
    if (min_x > max_x || min_y > max_y) {
        return false;
    }

    // cGame.ahVoid() scans the foreground layer from bottom to top. Its
    // trigger-35/37 handler is method_307(): the 18-pixel counter first
    // advances the wind column, then transfers an object into the cell above
    // when that cell already contains the wind foreground.
    for (std::uint16_t y = max_y;; --y) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto tile = index(x, y);
            const auto foreground = static_cast<std::uint8_t>(
                level_.trigger_tiles[tile] & 0xff);
            if (foreground != 35 && foreground != 37) {
                continue;
            }
            if (object_activity_ticks_[tile] == 0 || is_hook_target(tile)) {
                continue;
            }

            auto& activity = object_activity_ticks_[tile];
            activity = activity > kObjectStep
                ? static_cast<std::uint8_t>(activity - kObjectStep)
                : 0;
            // method_307() refreshes the current foreground cell after the
            // dispatch, keeping an active wind column alive for its next
            // six-pixel step.
            activity = kObjectActivityTicks;
            auto& motion = object_motions_[tile];
            if (motion.progress > 0) {
                motion.progress = motion.progress > kObjectStep
                    ? static_cast<std::uint8_t>(motion.progress - kObjectStep)
                    : 0;
                changed = true;
                continue;
            }

            if (y == 0 || y + 1 >= level_.height) {
                continue;
            }
            const auto above = index(x, static_cast<std::uint16_t>(y - 1));
            const auto below = index(x, static_cast<std::uint16_t>(y + 1));
            const auto above_foreground = static_cast<std::uint8_t>(
                level_.trigger_tiles[above] & 0xff);
            if (above_foreground != 34 && above_foreground != 37) {
                if (above_foreground != 35 &&
                    can_special_object_enter(x, static_cast<int>(y) - 1)) {
                    level_.trigger_tiles[above] = 35;
                    object_motions_[above].progress = kRockFallMotionUnits;
                    changed = true;
                }
            } else {
                level_.trigger_tiles[above] = 37;
                changed = true;
            }

            const auto current_base = level_.base_tiles[tile];
            const bool can_lift_object =
                level_.base_tiles[above] == kEmpty &&
                !(player_x_ == x && player_y_ == y - 1) &&
                above_foreground == 35 && current_base != 32 &&
                current_base != 21 && current_base != kEmpty;
            if (can_lift_object) {
                level_.base_tiles[above] = current_base;
                level_.state_tiles[above] =
                    (level_.state_tiles[tile] & ~7) | 1;
                object_motions_[above] = ObjectMotionState{
                    ObjectMotionPhase::WindUp,
                    kRockFallMotionUnits,
                    0,
                    0};
                object_activity_ticks_[above] = kObjectActivityTicks;
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = -1;
                object_motions_[tile] = {};
                changed = true;
            }

            const auto below_foreground = static_cast<std::uint8_t>(
                level_.trigger_tiles[below] & 0xff);
            if (below_foreground != 35 &&
                level_.base_tiles[below] != 47) {
                level_.trigger_tiles[tile] = foreground == 37 ? 34 : -1;
                changed = true;
            }
            object_activity_ticks_[above] = kObjectActivityTicks;
            if (level_.base_tiles[tile] == kEmpty) {
                // This is field_335[x][y] after method_307() has moved the
                // object or left an empty wind segment behind it.
                object_motions_[tile].progress = kRockFallMotionUnits;
            }
            changed = true;
        }
        if (y == min_y) {
            break;
        }
    }
    return changed;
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
    // A handset push is committed only while the hero is standing still.
    // Keeping this guard in the session as well as Runtime prevents direct
    // callers from chaining a second push through the first motion frame.
    if (player_motion_ticks_ > 0) {
        return false;
    }
    // Java aBoolean() decrements aXInt for every contact with player-layer
    // 0/8/9/47. Ordinary play resets it to 6 on an idle no-direction frame,
    // so six attempts only brace against the object and the seventh can push.
    --push_hold_counter_;
    if (push_hold_counter_ >= 0 || dx == 0 || dy != 0) {
        return false;
    }
    const auto source = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const auto support_y = y + 1;
    if (in_bounds(x, support_y)) {
        const auto support = index(
            static_cast<std::uint16_t>(x),
            static_cast<std::uint16_t>(support_y));
        // cGame.method_288() only rejects the special moving-enemy support
        // case. It does not require a non-empty support tile below the rock;
        // the ordinary falling dispatcher resolves that state on its own.
        if (is_contact_enemy(level_.base_tiles[support]) &&
            (level_.trigger_tiles[support] & 0xff) != 35) {
            return false;
        }
    }
    const int destination_x = x + dx;
    const int destination_y = y + dy;
    if (!in_bounds(destination_x, destination_y)) {
        return false;
    }
    const auto destination = index(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(destination_y));
    const auto destination_trigger_value = level_.trigger_tiles[destination];
    const auto destination_trigger = static_cast<std::uint8_t>(
        destination_trigger_value & 0xff);
    // Java aBoolean() applies this extra foreground-7 check only to the
    // two-cell rock destination. It is separate from eBoolean(), whose
    // trigger exclusion list intentionally does not include code 7.
    const bool destination_foreground_door_closed =
        destination_trigger == kDoorTrigger &&
        ((destination_trigger_value >> 8) & 0xf0) == 0;
    const bool destination_accepts_push =
        level_.base_tiles[destination] == kEmpty &&
        destination_trigger != 14 && destination_trigger != 33 &&
        destination_trigger != 5 && destination_trigger != 28 &&
        !destination_foreground_door_closed;
    if (!destination_accepts_push ||
        (static_cast<std::uint16_t>(destination_x) == player_x_ &&
         static_cast<std::uint16_t>(destination_y) == player_y_)) {
        return false;
    }
    move_object(
        source,
        destination,
        dx < 0 ? ObjectMotionPhase::PushedLeft : ObjectMotionPhase::PushedRight,
        18);
    return true;
}

bool GameplaySession::try_push_two_cell_ice_object(
    int x,
    int y,
    int dx,
    int dy) {
    // Java aBoolean()'s player-layer 48 branch moves the complete vertical
    // pair, rather than treating the adjacent cell as an ordinary wall.
    if (player_motion_ticks_ > 0) {
        return false;
    }
    --push_hold_counter_;
    if (push_hold_counter_ >= 0 || dx == 0 || dy != 0) {
        return false;
    }

    const auto target = index(
        static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    const bool target_is_upper = (level_.state_tiles[target] & 8) != 0;
    const int first_offset = target_is_upper ? 0 : -1;
    const int second_offset = target_is_upper ? 1 : 0;
    const int destination_x = x + dx * 2;
    if (!in_bounds(destination_x, y + first_offset) ||
        !in_bounds(destination_x, y + second_offset) ||
        !in_bounds(x, y + second_offset + 1)) {
        return false;
    }

    const auto source_first = index(
        static_cast<std::uint16_t>(x),
        static_cast<std::uint16_t>(y + first_offset));
    const auto source_second = index(
        static_cast<std::uint16_t>(x),
        static_cast<std::uint16_t>(y + second_offset));
    const auto destination_first = index(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(y + first_offset));
    const auto destination_second = index(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(y + second_offset));
    const auto support = index(
        static_cast<std::uint16_t>(x),
        static_cast<std::uint16_t>(y + second_offset + 1));
    // The source checks both destination player-layer cells and requires a
    // non-empty cell beneath the pair before committing the transfer.
    if (level_.base_tiles[source_first] != 48 ||
        level_.base_tiles[source_second] != 48 ||
        level_.base_tiles[destination_first] != kEmpty ||
        level_.base_tiles[destination_second] != kEmpty ||
        level_.base_tiles[support] == kEmpty) {
        return false;
    }

    const auto first_state = level_.state_tiles[source_first];
    const auto second_state = level_.state_tiles[source_second];
    const auto emitter = static_cast<std::size_t>(
        static_cast<std::uint32_t>(first_state) >> 24u);
    if (emitter < ice_beams_.size()) {
        // The upper half carries the emitter index. Clear the old beam before
        // rebuilding it from the pair's new upper cell below.
        ice_beams_[emitter] = {};
    }

    level_.base_tiles[destination_first] = 48;
    level_.base_tiles[destination_second] = 48;
    level_.state_tiles[destination_first] = first_state;
    level_.state_tiles[destination_second] =
        (second_state & ~0xf) | (dx > 0 ? 2 : 4);
    level_.base_tiles[source_first] = kEmpty;
    level_.base_tiles[source_second] = kEmpty;
    level_.state_tiles[source_first] = -1;
    level_.state_tiles[source_second] = -1;
    object_motions_[source_first] = {};
    object_motions_[source_second] = {};
    object_activity_ticks_[source_first] = 0;
    object_activity_ticks_[source_second] = 0;
    object_motions_[destination_first] = {};
    object_motions_[destination_second] = ObjectMotionState{
        dx > 0 ? ObjectMotionPhase::PushedRight
               : ObjectMotionPhase::PushedLeft,
        kRockFallMotionUnits,
        0,
        0};
    wake_object_physics_near(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(y + second_offset));
    reset_ice_beam_from_emitter(
        static_cast<std::uint16_t>(destination_x),
        static_cast<std::uint16_t>(y + first_offset));
    return true;
}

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

bool GameplaySession::settle_world() {
    if (world_settle_tick_ && *world_settle_tick_ == world_ticks_) {
        return false;
    }
    world_settle_tick_ = world_ticks_;
    if (level_.width < 3 || level_.height < 3) {
        return false;
    }
    bool changed = false;
    if (is_angkor_boss() && level_.width == 35 && level_.height == 14) {
        // Keep the special b0.f state machine in the same 20 Hz slot as the
        // source dispatcher. Door/foreground triggers still need the regular
        // scan in this port because the archive gate is represented there.
        changed = step_angkor_boss() || changed;
    }
    bool player_under_pressure = false;
    const auto min_x = static_cast<std::uint16_t>(
        std::max(1, static_cast<int>(player_x_) - 8));
    const auto max_x = static_cast<std::uint16_t>(
        std::min(static_cast<int>(level_.width) - 2, static_cast<int>(player_x_) + 8));
    const auto min_y = static_cast<std::uint16_t>(
        std::max(1, static_cast<int>(player_y_) - 8));
    const auto max_y = static_cast<std::uint16_t>(
        std::min(static_cast<int>(level_.height) - 2, static_cast<int>(player_y_) + 8));
    const auto player_tile = index(player_x_, player_y_);
    const auto player_water_visual =
        level_.environment_tiles.size() == level_.tile_count()
        ? water_segment_state(level_.environment_tiles[player_tile], 0).visual_state
        : std::uint8_t{0};
    const bool player_water_blocks_crush = player_water_visual != 0;
    if (player_motion_ticks_ <= 6 &&
        (level_.trigger_tiles[player_tile] & 0xff) == 26) {
        // Target i.aO() dispatches trigger 26 only after the hero overlaps
        // it with at most six movement pixels remaining.
        activate_combat_gate(player_tile);
        changed = true;
    }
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
    changed = step_ice_combat_objects(min_x, max_x, min_y, max_y) || changed;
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
    const auto diamond_overlaps_player = [this](
        std::uint16_t object_x,
        std::uint16_t object_y,
        std::int32_t object_state,
        std::uint8_t object_progress) noexcept {
        constexpr int direction_x[5]{0, 0, -1, 0, 1};
        constexpr int direction_y[5]{0, 1, 0, -1, 0};
        const auto object_direction = static_cast<std::uint8_t>(object_state & 7);
        const auto player_direction = player_turning_
            ? 0u
            : direction_code(player_motion_direction_);
        const auto player_progress = static_cast<int>(
            player_turning_ ? 0u : player_motion_ticks_);
        const auto object_pixel_x = static_cast<int>(object_x) * 24 +
            (object_direction <= 4
                 ? direction_x[object_direction] * object_progress
                 : 0);
        const auto object_pixel_y = static_cast<int>(object_y) * 24 +
            (object_direction <= 4
                 ? direction_y[object_direction] * object_progress
                 : 0);
        const auto player_pixel_x = static_cast<int>(player_x_) * 24 +
            direction_x[player_direction] * player_progress;
        const auto player_pixel_y = static_cast<int>(player_y_) * 24 +
            direction_y[player_direction] * player_progress;
        return std::abs(static_cast<int>(object_pixel_x - player_pixel_x)) < 24 &&
            std::abs(static_cast<int>(object_pixel_y - player_pixel_y)) < 24;
    };
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto source = index(x, y);
            if (!is_falling(level_.base_tiles[source]) || y + 1 >= level_.height) {
                continue;
            }
            auto& activity_ticks = object_activity_ticks_[source];
            const auto hook_target = is_hook_target(source);
            if (activity_ticks == 0) {
                // The original map pass only visits tiles whose field_336
                // timer was woken by a nearby interaction or object move.
                continue;
            }
            if (player_frozen_ && x == player_x_ && y == player_y_) {
                continue;
            }
            // Java ahVoid() resolves the hook-target branch before its
            // field_336 decrement. A rock being pulled must keep its wake
            // timer until method_263() has finished the transfer; otherwise
            // the final hook frame leaves an unsupported rock dormant.
            if (hook_target) {
                changed = true;
                continue;
            }
            activity_ticks = activity_ticks > kObjectStep
                ? static_cast<std::uint8_t>(activity_ticks - kObjectStep)
                : 0;

            // cGame.bn() runs all five falling-object bases through the same
            // fall/side-roll state machine. They may only start a side roll
            // when another falling object supports them; solid terrain is
            // support, not a reason to slide sideways across the level.
            if (level_.base_tiles[source] == 0 ||
                level_.base_tiles[source] == kDiamond ||
                level_.base_tiles[source] == 8 ||
                level_.base_tiles[source] == 9 ||
                level_.base_tiles[source] == 47) {
                const auto falling_base = level_.base_tiles[source];
                auto& falling_state = level_.state_tiles[source];
                auto& motion = object_motions_[source];
                const auto run_base47_followup =
                    [this, x, y, source, falling_base, &changed]() {
                        if (falling_base == 47 &&
                            level_.base_tiles[source] == 47) {
                            changed = step_base47_followup_at(x, y) || changed;
                        }
                    };
                if (falling_state == -1) {
                    // A populated target-JAR cell always has a state word;
                    // -1 is only the empty-cell sentinel used by synthetic
                    // and partially normalized archive data.
                    falling_state = 0;
                }
                const auto encoded_fall_chain = static_cast<std::uint8_t>(
                    std::min(31, std::max(0, (falling_state & 0x3e0000) >> 17)));
                if (motion.fall_chain < encoded_fall_chain) {
                    motion.fall_chain = encoded_fall_chain;
                }
                // method_304() dispatches trigger-35 foregrounds before the
                // falling-object handler. Leave that object to the wind pass;
                // otherwise the port can move it downward and upward in the
                // same logical frame.
                if ((level_.trigger_tiles[source] & 0xff) == 35) {
                    run_base47_followup();
                    continue;
                }
                // cGame.method_351() can collect a diamond that is moving
                // through the hero's current cell. It must not collect an
                // adjacent diamond merely because the two 24-pixel sprites
                // overlap while the hero is walking away from the lower
                // member of a vertical stack; that is the false pickup seen
                // on the handset layout.
                if (falling_base == kDiamond && x == player_x_ &&
                    y == player_y_ && diamond_overlaps_player(
                        x, y, falling_state, motion.progress)) {
                    collect_falling_diamond(source);
                    changed = true;
                    continue;
                }

                const auto water_cell = level_.environment_tiles[source];
                const bool buoyant =
                    water_cell != 0 && water_cell != 3 && y > 0;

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
                    const auto vertical_delta = buoyant ? -1 : 1;
                    const auto vertical_y =
                        static_cast<int>(y) + vertical_delta;
                    const auto side_x = static_cast<int>(x) + roll_dx;
                    const auto side_free = can_falling_object_enter(side_x, y);
                    const auto diagonal_free = can_falling_object_enter(
                        side_x, vertical_y);
                    const auto vertical_free = can_falling_object_enter(
                        x, vertical_y);
                    const auto support_not_preparing_roll =
                        (level_.state_tiles[index(
                             x,
                             static_cast<std::uint16_t>(vertical_y))] &
                         0x200) == 0;
                    if (vertical_free) {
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
                        }
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                        run_base47_followup();
                        continue;
                    }
                    if (side_free && diagonal_free && support_not_preparing_roll) {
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
                            const auto vertical_direction =
                                buoyant ? 1 : 3;
                            falling_state = (falling_state & ~0x200) |
                                vertical_direction;
                            const auto destination = index(
                                static_cast<std::uint16_t>(side_x),
                                static_cast<std::uint16_t>(vertical_y));
                            move_object(
                                source,
                                destination,
                                roll_dx < 0
                                    ? ObjectMotionPhase::RollDownLeft
                                    : ObjectMotionPhase::RollDownRight,
                                12,
                                0);
                            level_.state_tiles[destination] =
                                (level_.state_tiles[destination] & ~7) |
                                vertical_direction;
                            changed = true;
                            run_base47_followup();
                            continue;
                        }
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                        run_base47_followup();
                        continue;
                    }

                    motion.progress = motion.progress > kObjectStep
                        ? static_cast<std::uint8_t>(motion.progress - kObjectStep)
                        : 0;
                    if (motion.progress == 0) {
                        motion.phase = ObjectMotionPhase::Idle;
                        falling_state = (falling_state & ~0x200) & ~7;
                    }
                    activity_ticks = kObjectActivityTicks;
                    changed = true;
                    run_base47_followup();
                    continue;
                }

                if (motion.progress > 0) {
                    const auto phase = motion.phase;
                    const auto progress_step = object_motion_step(
                        source, motion.progress);
                    motion.progress = static_cast<std::uint8_t>(
                        motion.progress > progress_step
                            ? motion.progress - progress_step
                            : 0);
                    const auto vertical_direction = buoyant ? 1 : 3;
                    const auto vertical_delta = buoyant ? -1 : 1;
                    const bool vertical_motion =
                        phase == ObjectMotionPhase::FallDown ||
                        phase == ObjectMotionPhase::RollDownLeft ||
                        phase == ObjectMotionPhase::RollDownRight ||
                        phase == ObjectMotionPhase::WindUp;
                    const auto vertical_landing =
                        vertical_motion && motion.progress == 0 &&
                        (falling_state & 7) == vertical_direction;
                    const auto downward_landing =
                        vertical_landing && vertical_delta > 0;
                    const auto angle_direction = falling_state & 0xc00;
                    const bool angled_rock_motion =
                        phase == ObjectMotionPhase::FallDown ||
                        phase == ObjectMotionPhase::RollDownLeft ||
                        phase == ObjectMotionPhase::RollDownRight ||
                        phase == ObjectMotionPhase::PushedLeft ||
                        phase == ObjectMotionPhase::PushedRight;
                    if (angled_rock_motion &&
                        (angle_direction == 0x400 || angle_direction == 0x800) &&
                        (motion.progress == 12 || motion.progress == 0)) {
                        // method_351 switches on the state marker, not the
                        // current C++ phase. The complete state word is
                        // advanced before the eight-pixel angle field is
                        // masked, so the low direction bits participate.
                        const auto next_angle = angle_direction == 0x400
                            ? (falling_state + 8) & 0x38
                            : (falling_state - 8) & 0x38;
                        falling_state = (falling_state & ~0x38) | next_angle;
                    }
                    if (motion.progress == 0 &&
                        (level_.trigger_tiles[source] & 0xff) == 6) {
                        // cGame.method_351() clears the pressure-plate
                        // transition bits on the frame a vertical object
                        // finishes its last 12 pixels. They are not the
                        // boulder's persistent roll angle (bits 0x38);
                        // the impact branch below may re-add only 0x40.
                        falling_state &= ~0x1c0;
                    }
                    if (vertical_landing) {
                        const auto landing_y =
                            static_cast<int>(y) + vertical_delta;
                        // method_351 emits the boulder sound when the
                        // method_309 destination test fails. That test is
                        // about the target trigger too, so an empty tile
                        // carrying a forbidden trigger is still an impact.
                        if (downward_landing &&
                            (level_.base_tiles[source] == 0 ||
                             level_.base_tiles[source] == 9) &&
                            !can_rock_enter(x, landing_y)) {
                            const auto landing_tile = index(
                                x, static_cast<std::uint16_t>(landing_y));
                            const auto landing_base =
                                level_.base_tiles[landing_tile];
                            pending_events_.push_back(GameplayEvent::Boulder);
                            if (!is_rock_support(landing_base)) {
                                falling_state |= 64;
                            }
                        }
                        if (!is_player_tile(x, landing_y)) {
                            falling_state &= ~7;
                        }
                    }
                    if (motion.progress == 0) {
                        motion.phase = ObjectMotionPhase::Idle;
                    }
                    activity_ticks = vertical_landing
                        ? kRockLandingActivityTicks
                        : kObjectActivityTicks;
                    changed = true;
                    run_base47_followup();
                    continue;
                }

                // cGame.method_351() treats a rock occupying a live water
                // cell as buoyant: its candidate direction becomes upward
                // (var6=-1/var7=1) instead of the ordinary falling target.
                // The exact packed value 3 is the reference exception used
                // for a just-created segment, so leave that head to settle.
                const auto above_y = static_cast<int>(y) - 1;
                const auto above = buoyant
                    ? index(x, static_cast<std::uint16_t>(above_y))
                    : source;
                const auto above_is_spear =
                    buoyant && level_.base_tiles[above] == 21;
                const auto above_enterable =
                    can_falling_object_enter(x, above_y) ||
                    (above_is_spear && !is_player_tile(x, above_y));
                if (buoyant && above_enterable) {
                    if (level_.environment_tiles[above] == 0) {
                        // method_351 stops buoyant objects in the highest
                        // water cell. An enterable but dry cell above only
                        // clears the transient direction/fall count; the
                        // object is not transferred out of the surface.
                        falling_state =
                            (falling_state & ~0x3e0000) & ~7;
                        motion = {};
                        if (above_is_spear) {
                            // A dry base-21 target keeps its projectile state;
                            // Java only writes field_335[target] = 0 here.
                            object_motions_[above].progress = 0;
                        } else {
                            object_motions_[above] = {};
                        }
                        activity_ticks = kObjectActivityTicks;
                        changed = true;
                        run_base47_followup();
                        continue;
                    }
                    move_object(
                        source,
                        above,
                        ObjectMotionPhase::WindUp,
                        kRockFallMotionUnits,
                        motion.fall_chain,
                        false,
                        above_is_spear);
                    level_.state_tiles[above] =
                        (level_.state_tiles[above] & ~7) | 1;
                    changed = true;
                    run_base47_followup();
                    continue;
                }
                if (buoyant) {
                    const auto support_above = index(
                        x,
                        static_cast<std::uint16_t>(y - 1));
                    if (is_rock_support(level_.base_tiles[support_above])) {
                        const auto below = index(
                            x, static_cast<std::uint16_t>(y + 1));
                        if (level_.environment_tiles[support_above] == 0 &&
                            level_.base_tiles[below] == kEmpty) {
                            // When the upper support has left the water,
                            // method_351 lets the lower object yield downward.
                            // This special transfer preserves the encoded fall
                            // count instead of incrementing it like gravity.
                            move_object(
                                source,
                                below,
                                ObjectMotionPhase::FallDown,
                                kRockFallMotionUnits,
                                encoded_fall_chain,
                                true);
                            changed = true;
                            run_base47_followup();
                            continue;
                        }
                        if (object_motions_[support_above].progress > 0) {
                            run_base47_followup();
                            continue;
                        }
                        const auto fall_chain = std::max(
                            motion.fall_chain,
                            static_cast<std::uint8_t>(
                                (falling_state & 0x3e0000) >> 17));
                        if (fall_chain >= 2 &&
                            (falling_base == 8 ||
                             level_.base_tiles[support_above] == 8)) {
                            const auto shatter = falling_base == 8
                                ? source
                                : support_above;
                            level_.base_tiles[shatter] = 54;
                            level_.state_tiles[shatter] = 0;
                            object_motions_[shatter] = {};
                            object_activity_ticks_[shatter] =
                                kObjectActivityWakeTicks;
                            wake_object_physics_near(
                                static_cast<std::uint16_t>(
                                    shatter % level_.width),
                                static_cast<std::uint16_t>(
                                    shatter / level_.width));
                            changed = true;
                            run_base47_followup();
                            continue;
                        }

                        falling_state &= ~0x3e0000;
                        motion.fall_chain = 0;
                        const auto can_prepare_buoyant_roll =
                            [this, x, y, &is_player_tile](int dx) {
                                const auto side_x = static_cast<int>(x) + dx;
                                const auto upper_y = static_cast<int>(y) - 1;
                                return can_rock_enter(side_x, y) &&
                                    can_rock_enter(side_x, upper_y) &&
                                    !is_player_tile(side_x, y) &&
                                    !is_player_tile(side_x, upper_y);
                            };
                        const auto roll_dx = can_prepare_buoyant_roll(-1)
                            ? -1
                            : can_prepare_buoyant_roll(1) ? 1 : 0;
                        if (roll_dx != 0 &&
                            (level_.state_tiles[support_above] & 0x200) == 0) {
                            motion.phase = roll_dx < 0
                                ? ObjectMotionPhase::RollPrepLeft
                                : ObjectMotionPhase::RollPrepRight;
                            motion.progress = static_cast<std::uint8_t>(
                                std::min<unsigned int>(
                                    12u,
                                    ((falling_state & 0x7000) >> 12) + 1u));
                            falling_state = (falling_state & ~0xe07) |
                                (roll_dx < 0 ? 4 : 2) | 0x200 |
                                (roll_dx < 0 ? 0x800 : 0x400);
                            activity_ticks = kObjectActivityTicks;
                        }
                        changed = true;
                        run_base47_followup();
                        continue;
                    } else {
                        const auto fall_chain = std::max(
                            motion.fall_chain,
                            static_cast<std::uint8_t>(
                                (falling_state & 0x3e0000) >> 17));
                        if (falling_base == 8 && fall_chain >= 2) {
                            level_.base_tiles[source] = 54;
                            level_.state_tiles[source] = 0;
                            object_motions_[source] = {};
                            object_activity_ticks_[source] =
                                kObjectActivityWakeTicks;
                            wake_object_physics_near(x, y);
                            changed = true;
                            continue;
                        }
                        // method_351 keeps the upward candidate when the
                        // target is blocked. Non-rock support clears the
                        // transient fall/angle/direction state in place; it
                        // never falls through to the empty cell below.
                        falling_state =
                            (falling_state & ~0x3e0000 & ~0xc00) & ~7;
                        motion.fall_chain = 0;
                        run_base47_followup();
                        continue;
                    }
                }

                const auto below = index(x, static_cast<std::uint16_t>(y + 1));
                if (x == player_x_ && static_cast<std::uint16_t>(y + 1) == player_y_) {
                    activity_ticks = kObjectActivityTicks;
                    if (falling_base == kDiamond) {
                        // bn() moves only an already downward-moving diamond
                        // into the player's grid cell. The next frame's
                        // 24-pixel overlap test above performs collection;
                        // an idle diamond remains supported by the occupied
                        // tile and never auto-collects from overhead.
                        if ((falling_state & 7) == 3 &&
                            can_rock_enter(x, static_cast<int>(y) + 1)) {
                            move_object(
                                source,
                                below,
                                ObjectMotionPhase::FallDown,
                                kRockFallMotionUnits,
                                motion.fall_chain,
                                true);
                        }
                        changed = true;
                        continue;
                    }
                    motion = {};
                    player_under_pressure = true;
                    if ((falling_state & 7) == 3) {
                        if (falling_base == 0 || falling_base == 9) {
                            // method_351() uses the same state48 two-point hit
                            // for ordinary and frozen falling objects. This is
                            // normal damage, not an instant max-health crush.
                            static_cast<void>(apply_damage(2));
                        }
                        falling_state &= ~7;
                    }
                    const bool crush_animation_active =
                        player_motion_ticks_ == 0 && hurt_ticks_ == 0 &&
                        burn_ticks_ == 0 && death_ticks_ == 0 &&
                        suicide_ticks_ == 0 && !player_frozen_ &&
                        !entering_ && !exiting_ &&
                        combat_gate_cutscene_phase_ == 0 && !chest_tile_ &&
                        !action_active_ && !player_animation_gated_this_step_ &&
                        !player_water_blocks_crush;
                    if (!crush_animation_active) {
                        crush_ticks_ = 0;
                    } else {
                        crush_pressure_active_ = true;
                        if (crush_timeout_ticks_ == 0) {
                            // av() resets l to 40 and clears f88b before its
                            // max-health pressure damage. This independent
                            // timeout guarantees that animation-end damage
                            // rejected by invulnerability is retried.
                            crush_timeout_ticks_ = kCrushTimeoutSteps;
                            invulnerability_ticks_ = 0;
                            static_cast<void>(apply_damage(max_health_));
                            crush_ticks_ = 0;
                            crush_timeout_returned_this_step_ = true;
                            return true;
                        } else {
                            if (crush_ticks_ < kCrushGraceSteps) {
                                ++crush_ticks_;
                            }
                            if (crush_ticks_ == kCrushGraceSteps) {
                                // aB() case 11 checks b.a() before the final
                                // animation update and calls
                                // a(f116i[8], 32, 0) while pressure remains.
                                static_cast<void>(apply_damage(max_health_));
                                crush_ticks_ = 0;
                            }
                        }
                    }
                    changed = true;
                    run_base47_followup();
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
                // cGame.method_351() explicitly treats a base-21 spear as a
                // transferable target. It is not method_344() support: the
                // falling object overwrites the spear cell and keeps moving.
                if (level_.base_tiles[below] == 21) {
                    const auto fall_chain = static_cast<std::uint8_t>(
                        std::min(31, static_cast<int>(motion.fall_chain) + 1));
                    move_object(
                        source,
                        below,
                        ObjectMotionPhase::FallDown,
                        kRockFallMotionUnits,
                        fall_chain,
                        false,
                        true);
                    changed = true;
                    continue;
                }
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
                        run_base47_followup();
                        continue;
                    }
                    const auto fall_chain = std::max(
                        motion.fall_chain,
                        static_cast<std::uint8_t>(
                            (falling_state & 0x3e0000) >> 17));
                    if (fall_chain >= 2) {
                        // The target bn() turns a base-8 object into base 54
                        // after two completed falls. If the supporting object
                        // is base 8, it is the one that shatters instead.
                        const auto shatter = falling_base == 8
                            ? source
                            : (level_.base_tiles[below] == 8 ? below : source);
                        if (falling_base == 8 ||
                            level_.base_tiles[below] == 8) {
                            level_.base_tiles[shatter] = 54;
                            level_.state_tiles[shatter] = 0;
                            object_motions_[shatter] = {};
                            object_activity_ticks_[shatter] =
                                kObjectActivityWakeTicks;
                            wake_object_physics_near(
                                static_cast<std::uint16_t>(shatter % level_.width),
                                static_cast<std::uint16_t>(shatter / level_.width));
                            changed = true;
                            run_base47_followup();
                            continue;
                        }
                    }
                    falling_state &= ~0x3e0000;
                    motion.fall_chain = 0;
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
                } else {
                    const auto fall_chain = std::max(
                        motion.fall_chain,
                        static_cast<std::uint8_t>(
                            (falling_state & 0x3e0000) >> 17));
                    if (falling_base == 8 && fall_chain >= 2) {
                        // With no falling-object support, the original also
                        // shatters a base-8 object after two falls.
                        level_.base_tiles[source] = 54;
                        level_.state_tiles[source] = 0;
                        object_motions_[source] = {};
                        object_activity_ticks_[source] =
                            kObjectActivityWakeTicks;
                        wake_object_physics_near(x, y);
                        changed = true;
                        continue;
                    }
                    // method_351 clears the transient fall count, angle and
                    // direction when a falling object meets non-supporting
                    // terrain instead of silently retaining a stale state.
                    falling_state = (falling_state & ~0x3e0000 & ~0xc00) & ~7;
                    motion.fall_chain = 0;
                }
                run_base47_followup();
                continue;
            }

        }
    }
    }
    changed = step_wind_foregrounds(min_x, max_x, min_y, max_y) || changed;
    if (!player_under_pressure && crush_ticks_ != 0) {
        crush_ticks_ = 0;
        changed = true;
    }
    changed = step_angkor_level5() || changed;
    if (dead_) {
        return true;
    }
    changed = step_ice_beams() || changed;
    changed = step_water() || changed;
    changed = apply_flame_damage() || changed;
    return changed;
}

bool GameplaySession::move_patrolling_objects(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = false;
    // cGame.method_304() scans bottom-to-top and left-to-right. Preserve that
    // order: an enemy transferred right or up can be visited again later in
    // the same frame, exactly as the handset dispatcher does.
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto tile = index(x, y);
            // Java dispatches base 32 through bX_void() before the generic
            // object pass. GameplaySession::step_hook() performs that same
            // dispatch earlier in step(), so consuming its q_void wake here
            // would subtract a second six-pixel activity step in one tick.
            if (level_.base_tiles[tile] == 32) {
                continue;
            }
            auto& activity_ticks = object_activity_ticks_[tile];
            if (activity_ticks == 0 || is_hook_target(tile)) {
                continue;
            }
            activity_ticks = activity_ticks > kObjectStep
                ? static_cast<std::uint8_t>(activity_ticks - kObjectStep)
                : 0;
            const auto base = level_.base_tiles[tile];
            if (base == 11) {
                changed = step_wall_crawler_at(x, y) || changed;
            } else if (base == 14) {
                changed = step_base14_at(x, y) || changed;
            } else if (is_patroller(base)) {
                changed = step_patroller_at(x, y, base) || changed;
            } else if (base == 45) {
                changed = step_monkey_at(x, y) || changed;
            }
        }
    }
    return changed;
}

bool GameplaySession::step_patroller_at(
    std::uint16_t x,
    std::uint16_t y,
    std::uint8_t base) {
    const auto source = index(x, y);
    if (level_.base_tiles[source] != base || !is_patroller(base)) {
        return false;
    }
    if (is_hook_target(source)) {
        return true;
    }
    const bool scripted_contact =
        (level_.trigger_tiles[source] & 0xff) == 35;
    if (!scripted_contact && enemy_hit_by_dynamic_hazard(x, y)) {
        remove_enemy_with_effect(source);
        pending_events_.push_back(GameplayEvent::EnemyHurt);
        return true;
    }

    auto& motion = object_motions_[source];
    auto state = level_.state_tiles[source];
    const bool base43_chase = base == 43 && (state & 0xf00) != 0;
    const auto report_contact = [this, base, base43_chase](
                                    int object_x,
                                    int object_y,
                                    std::int32_t object_state,
                                    std::uint8_t object_progress) {
        const auto contact_direction = static_cast<std::uint8_t>(object_state & 7);
        if (enemy_attack_locked_this_step_ ||
            !enemy_contact_damage_active(base, object_state) ||
            !patroller_overlaps_player(
                object_x, object_y, object_state, object_progress)) {
            return false;
        }
        // method_325 can clear var10 to zero when the patrol direction is
        // blocked, but method_350 still reports the overlap. That frame hurts
        // the hero without a directional knockback.
        static_cast<void>(apply_damage(
            1,
            contact_direction >= 1 && contact_direction <= 4
                ? contact_direction
                : 0));
        if (base43_chase && in_bounds(object_x, object_y)) {
            const auto contact_tile = index(
                static_cast<std::uint16_t>(object_x),
                static_cast<std::uint16_t>(object_y));
            level_.state_tiles[contact_tile] &= ~0xf00;
        }
        return true;
    };
    if (motion.progress > 0) {
        motion.progress = static_cast<std::uint8_t>(
            motion.progress > kPatrollerMotionStep
                ? motion.progress - kPatrollerMotionStep
                : 0);
        if (motion.progress == 0) {
            motion.phase = ObjectMotionPhase::Idle;
        }
        static_cast<void>(report_contact(x, y, state, motion.progress));
        return true;
    }

    const auto hurt_state = state & 0xf8;
    if (hurt_state != 0) {
        if ((world_ticks_ & 3u) == 0) {
            state = (state & ~0xf8) | std::max(0, hurt_state - 8);
            if (base == 43 && (state & 0xf8) == 0) {
                state = (state & ~0xf00) | 0xc00;
            }
            level_.state_tiles[source] = state;
        }
        // cGame.method_325() rewrites field_336=24 on every hurt frame.
        // Refresh the equivalent activity budget while the 0x78 hurt state
        // is counting down.
        object_activity_ticks_[source] = kObjectActivityTicks;
        // i.e(byte) performs its shared overlap test after decrementing the
        // 0xf8 countdown. The exact frame that reaches zero is already a
        // damaging frame for bases 19, 43 and 49.
        static_cast<void>(report_contact(x, y, state, motion.progress));
        return true;
    }

    if (scripted_contact && motion.progress <= 6) {
        static_cast<void>(report_contact(x, y, state, motion.progress));
        return true;
    }

    std::uint8_t direction = static_cast<std::uint8_t>(state & 7);
    std::uint8_t progress = kPatrollerMotionUnits;
    bool blocked_turn = false;
    if (base43_chase) {
        progress = 18;
        direction = enemy_direction_toward(
            x, y, player_x_, player_y_, true);
        state = (state & ~7) | direction;
        state -= 0x100;
    } else if ((state & kPatrollerTargetXMask) != 0) {
        const auto target_x = static_cast<std::uint16_t>(
            (state & kPatrollerTargetXMask) >> 17);
        const auto target_y = static_cast<std::uint16_t>(
            (state & kPatrollerTargetYMask) >> 24);
        if (x == target_x && y == target_y) {
            state &= ~kPatrollerTargetXMask;
            direction = (static_cast<std::uint32_t>(state) & 0x80000000u) == 0
                ? 2u
                : 1u;
            state = (state & ~7) | direction;
            progress = 0;
        } else {
            direction = enemy_direction_toward(
                x, y, target_x, target_y, true);
            state = (state & ~7) | direction;
            if (direction == 0) {
                progress = 0;
            }
        }
    } else if (direction == 0) {
        direction = static_cast<std::uint8_t>(
            (state & kPatrollerStoredDirectionMask) >> 12);
        state = (state & ~7) | direction;
        const auto [dx, dy] = ice_direction_delta(direction);
        if (direction == 0 || !can_patroller_enter(
                static_cast<int>(x) + dx,
                static_cast<int>(y) + dy) ||
            retractable_spike_occupies(
                static_cast<int>(x) + dx,
                static_cast<int>(y) + dy)) {
            progress = 0;
        }
    } else {
        const auto [dx, dy] = ice_direction_delta(direction);
        if (!can_patroller_enter(
                static_cast<int>(x) + dx,
                static_cast<int>(y) + dy) ||
            retractable_spike_occupies(
                static_cast<int>(x) + dx,
                static_cast<int>(y) + dy)) {
            const auto stored_direction = opposite_direction(direction);
            state = (state & ~kPatrollerStoredDirectionMask) |
                (static_cast<std::int32_t>(stored_direction) << 12);
            state &= ~7;
            direction = 0;
            blocked_turn = true;
        }
    }

    level_.state_tiles[source] = state;
    if (direction == 0 || progress == 0) {
        motion = blocked_turn
            ? ObjectMotionState{
                  ObjectMotionPhase::Idle,
                  kPatrollerMotionUnits,
                  0,
                  0}
            : ObjectMotionState{};
        object_activity_ticks_[source] = kObjectActivityWakeTicks;
        static_cast<void>(report_contact(x, y, state, motion.progress));
        wake_object_physics_near(x, y);
        return true;
    }

    const auto [dx, dy] = ice_direction_delta(direction);
    const auto target_x = static_cast<int>(x) + dx;
    const auto target_y = static_cast<int>(y) + dy;
    if (!can_patroller_enter(target_x, target_y) ||
        retractable_spike_occupies(target_x, target_y)) {
        return true;
    }

    // method_325() tests the patroller's original tile after choosing its
    // destination. The source still carries its old pixel progress at this
    // point, which is what detects a hero crossing into the enemy tile.
    static_cast<void>(report_contact(x, y, state, motion.progress));
    const auto destination = index(
        static_cast<std::uint16_t>(target_x),
        static_cast<std::uint16_t>(target_y));
    move_object(
        source,
        destination,
        ObjectMotionPhase::Idle,
        progress,
        0,
        true);
    if (level_.base_tiles[destination] == base) {
        object_activity_ticks_[destination] = kObjectActivityWakeTicks;
        static_cast<void>(report_contact(
            target_x,
            target_y,
            level_.state_tiles[destination],
            progress));
    }
    return true;
}

bool GameplaySession::step_wall_crawler_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto source = index(x, y);
    if (level_.base_tiles[source] != 11) {
        return false;
    }
    if (is_hook_target(source)) {
        return true;
    }
    auto state = level_.state_tiles[source];
    auto& motion = object_motions_[source];
    const auto finish_source_frame = [&]() {
        // cGame.method_331() checks the original dispatcher coordinates after
        // the wall-following branch. A crawler that moved into the player's
        // tile is therefore not hit until that destination is processed on a
        // later scan position; a player left on the source tile is checked
        // even when the source base was cleared by the move.
        if (player_x_ == x && player_y_ == y) {
            static_cast<void>(apply_burn_damage(1));
        }
        if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kWallCrawlerMotionStep
                    ? motion.progress - kWallCrawlerMotionStep
                    : 0);
        }
        return true;
    };
    const auto destruction_frame = (state & 0xf00) >> 8;
    if (destruction_frame != 0) {
        if (destruction_frame >= 4) {
            level_.base_tiles[source] = kEmpty;
            level_.state_tiles[source] = -1;
            motion = {};
        } else if ((((world_ticks_ - 1u) >> 1u) & 1u) == 0) {
            level_.state_tiles[source] = state + 0x100;
        }
        return finish_source_frame();
    }

    if (level_.environment_tiles[source] != 0) {
        // bV_void()/method_331() starts the four-stage dissolve sequence as
        // soon as any packed water segment occupies the crawler's cell.
        level_.state_tiles[source] = (state & ~0xf00) | 0x100;
        return finish_source_frame();
    }

    if (motion.progress > 4) {
        return finish_source_frame();
    }

    const bool reversed = (state & 16) != 0;
    const auto direction = static_cast<std::uint8_t>(state & 7);
    auto move_to = [&](int target_x, int target_y, std::int32_t target_state) {
        if (!can_patroller_enter(target_x, target_y)) {
            return false;
        }
        const auto destination = index(
            static_cast<std::uint16_t>(target_x),
            static_cast<std::uint16_t>(target_y));
        level_.state_tiles[source] = target_state;
        move_object(
            source,
            destination,
            ObjectMotionPhase::Idle,
            kWallCrawlerMotionUnits,
            0,
            true);
        return true;
    };

    bool moved = false;
    if (direction != 0) {
        int normal_x = 0;
        int normal_y = 0;
        int move_x = 0;
        int move_y = 0;
        std::uint8_t first_turn = 0;
        std::uint8_t second_turn = 0;
        switch (direction) {
        case 1:
            normal_x = reversed ? -1 : 1;
            move_y = -1;
            first_turn = reversed ? 4 : 2;
            second_turn = reversed ? 2 : 4;
            break;
        case 2:
            normal_y = reversed ? -1 : 1;
            move_x = 1;
            first_turn = reversed ? 1 : 3;
            second_turn = reversed ? 3 : 1;
            break;
        case 3:
            normal_x = reversed ? 1 : -1;
            move_y = 1;
            first_turn = reversed ? 2 : 4;
            second_turn = reversed ? 4 : 2;
            break;
        case 4:
            normal_y = reversed ? 1 : -1;
            move_x = -1;
            first_turn = reversed ? 3 : 1;
            second_turn = reversed ? 1 : 3;
            break;
        default:
            break;
        }

        const bool forward_open = can_patroller_enter(
            static_cast<int>(x) + move_x,
            static_cast<int>(y) + move_y);
        const bool normal_open = can_patroller_enter(
            static_cast<int>(x) + normal_x,
            static_cast<int>(y) + normal_y);
        const bool diagonal_open = can_patroller_enter(
            static_cast<int>(x) + normal_x - move_x,
            static_cast<int>(y) + normal_y - move_y);
        if (forward_open && normal_open && diagonal_open) {
            if (motion.progress == 0) {
                moved = move_to(
                    static_cast<int>(x) + move_x,
                    static_cast<int>(y) + move_y,
                    state);
            }
        } else if (normal_open) {
            moved = move_to(
                static_cast<int>(x) + normal_x,
                static_cast<int>(y) + normal_y,
                (state & ~7) | first_turn);
        } else if (forward_open) {
            if (motion.progress == 0) {
                moved = move_to(
                    static_cast<int>(x) + move_x,
                    static_cast<int>(y) + move_y,
                    state);
            }
        } else {
            level_.state_tiles[source] = (state & ~7) | second_turn;
        }
    } else {
        if (x > 0 && level_.base_tiles[index(x - 1, y)] != kEmpty) {
            state = (state & ~7) | (reversed ? 1 : 3);
        } else if (y + 1 < level_.height &&
                   level_.base_tiles[index(x, y + 1)] != kEmpty) {
            state = (state & ~7) | (reversed ? 2 : 4);
        }
        if (x + 1 < level_.width &&
            level_.base_tiles[index(x + 1, y)] != kEmpty) {
            state = (state & ~7) | (reversed ? 3 : 1);
        }
        if (y + 1 < level_.height &&
            level_.base_tiles[index(x, y + 1)] != kEmpty) {
            state = (state & ~7) | (reversed ? 4 : 2);
        }
        level_.state_tiles[source] = state;
    }

    if (!moved && level_.base_tiles[source] == 11) {
        // The target method_331() calls method_61(1,64,0) after its
        // wall-following update, then decrements field_335 by five.
        return finish_source_frame();
    }
    wake_object_physics_near(x, y);
    return finish_source_frame();
}

bool GameplaySession::step_monkey_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto source = index(x, y);
    if (level_.base_tiles[source] != 45) {
        return false;
    }
    auto state = level_.state_tiles[source];
    const auto hit_count = static_cast<std::uint8_t>((state & 0x1c00) >> 10);
    const auto animation = static_cast<std::uint8_t>(state & 0xf);
    const auto duration = monkey_animation_duration(animation);
    auto animation_tick = static_cast<std::uint16_t>(
        (state & kMonkeyAnimationTickMask) >> 13);
    ++animation_tick;
    state = (state & ~kMonkeyAnimationTickMask) |
        (static_cast<std::int32_t>(animation_tick) << 13);
    level_.state_tiles[source] = state;
    object_motions_[source].progress =
        animation >= 4 && animation <= 9 ? 12 : 0;
    object_activity_ticks_[source] = kObjectActivityTicks;

    if (animation_tick <= duration / 2) {
        return true;
    }

    if (enemy_hit_by_dynamic_hazard(x, y)) {
        remove_enemy_with_effect(source);
        pending_events_.push_back(GameplayEvent::EnemyHurt);
        return true;
    }

    if (static_cast<std::uint16_t>(x) == player_x_ &&
        static_cast<std::uint16_t>(y) == player_y_ && animation != 10) {
        auto contact_direction = direction_code(player_motion_direction_);
        switch (animation) {
        case 4:
        case 5: contact_direction = 1; break;
        case 6: contact_direction = 2; break;
        case 7:
        case 8: contact_direction = 3; break;
        case 9: contact_direction = 4; break;
        default: break;
        }
        static_cast<void>(apply_damage(1, contact_direction));
    }

    int attack_x = x;
    int attack_y = y;
    // The port stores the hero's current facing in the same direction field
    // used for the last cell motion; this is the C++ counterpart of
    // field_326[field_233 & 7] at the target call sites.
    auto attack_direction = direction_code(player_motion_direction_);
    switch (animation) {
    case 4:
    case 5: ++attack_y; attack_direction = 1; break;
    case 6: --attack_x; attack_direction = 2; break;
    case 7:
    case 8: --attack_y; attack_direction = 3; break;
    case 9: ++attack_x; attack_direction = 4; break;
    case 10: attack_x = -1; attack_y = -1; break;
    default: break;
    }
    if (attack_x >= 0 && attack_y >= 0 && in_bounds(attack_x, attack_y) &&
        static_cast<std::uint16_t>(attack_x) == player_x_ &&
        static_cast<std::uint16_t>(attack_y) == player_y_) {
        // cGame.method_206() maps animations 4/5/6/7/8/9 to directions
        // 1/2/3/4 before calling method_61(1,48,direction).
        static_cast<void>(apply_damage(1, attack_direction));
    }

    if (animation_tick < duration) {
        return true;
    }

    const auto target_direction = enemy_direction_toward(
        x, y, player_x_, player_y_, true);
    const bool faces_left = animation == 0 || animation == 3 ||
        animation == 4 || animation == 7 || animation == 9;
    const bool target_is_left = target_direction == 4;
    std::uint8_t next_animation = 0;
    int destination_x = x;
    int destination_y = y;
    if (faces_left != target_is_left) {
        next_animation = target_is_left ? 3 : 2;
    } else {
        const auto [dx, dy] = ice_direction_delta(target_direction);
        destination_x += dx;
        destination_y += dy;
        const bool player_at_destination =
            in_bounds(destination_x, destination_y) &&
            static_cast<std::uint16_t>(destination_x) == player_x_ &&
            static_cast<std::uint16_t>(destination_y) == player_y_;
        if (target_is_left) {
            if (player_at_destination && animation != 0) {
                next_animation = 0;
                destination_x = x;
                destination_y = y;
            } else {
                switch (target_direction) {
                case 1: next_animation = 4; break;
                case 3: next_animation = 7; break;
                case 4: next_animation = 9; break;
                default: next_animation = 0; break;
                }
            }
        } else {
            if (player_at_destination && animation != 1) {
                next_animation = 1;
                destination_x = x;
                destination_y = y;
            } else {
                switch (target_direction) {
                case 1: next_animation = 5; break;
                case 2: next_animation = 6; break;
                case 3: next_animation = 8; break;
                default: next_animation = 1; break;
                }
            }
        }
    }

    const bool scripted_contact =
        (level_.trigger_tiles[source] & 0xff) == 35;
    if (scripted_contact || !in_bounds(destination_x, destination_y) ||
        level_.base_tiles[index(
            static_cast<std::uint16_t>(destination_x),
            static_cast<std::uint16_t>(destination_y))] != kEmpty) {
        if (destination_x != x || destination_y != y) {
            next_animation = 0;
        }
        destination_x = x;
        destination_y = y;
    }

    const auto next_state =
        (static_cast<std::int32_t>(hit_count) << 10) | next_animation;
    if (destination_x == x && destination_y == y) {
        level_.state_tiles[source] = next_state;
        object_motions_[source] = {};
    } else {
        level_.state_tiles[source] = next_state;
        move_object(
            source,
            index(
                static_cast<std::uint16_t>(destination_x),
                static_cast<std::uint16_t>(destination_y)),
            ObjectMotionPhase::Idle,
            0,
            0,
            true);
    }
    wake_object_physics_near(x, y);
    return true;
}

std::uint8_t GameplaySession::enemy_direction_toward(
    std::uint16_t x,
    std::uint16_t y,
    std::uint16_t target_x,
    std::uint16_t target_y,
    bool reject_blocked_vertical) const noexcept {
    const auto delta_x = static_cast<int>(x) - static_cast<int>(target_x);
    const auto delta_y = static_cast<int>(y) - static_cast<int>(target_y);
    const auto abs_x = std::abs(delta_x);
    const auto abs_y = std::abs(delta_y);
    std::uint8_t direction = 0;
    if (abs_x > abs_y) {
        direction = delta_x > 0 ? 4u : delta_x < 0 ? 2u : 0u;
        if (direction != 0) {
            const auto [dx, dy] = ice_direction_delta(direction);
            const auto next_x = static_cast<int>(x) + dx;
            const auto next_y = static_cast<int>(y) + dy;
            if (!can_patroller_enter(next_x, next_y) ||
                retractable_spike_occupies(next_x, next_y)) {
                direction = 0;
            }
        }
    }
    if (direction == 0) {
        direction = delta_y > 0 ? 1u : delta_y < 0 ? 3u : 0u;
        if (direction != 0 && reject_blocked_vertical) {
            const auto [dx, dy] = ice_direction_delta(direction);
            const auto next_x = static_cast<int>(x) + dx;
            const auto next_y = static_cast<int>(y) + dy;
            const bool next_has_water =
                in_bounds(next_x, next_y) &&
                level_.environment_tiles.size() == level_.tile_count() &&
                level_.environment_tiles[index(
                    static_cast<std::uint16_t>(next_x),
                    static_cast<std::uint16_t>(next_y))] != 0;
            if (!can_patroller_enter(next_x, next_y) ||
                next_has_water ||
                retractable_spike_occupies(next_x, next_y)) {
                direction = delta_x > 0 ? 4u : delta_x < 0 ? 2u : 0u;
                if (direction != 0) {
                    const auto [fallback_x, fallback_y] =
                        ice_direction_delta(direction);
                    const auto fallback_target_x =
                        static_cast<int>(x) + fallback_x;
                    const auto fallback_target_y =
                        static_cast<int>(y) + fallback_y;
                    if (!in_bounds(fallback_target_x, fallback_target_y) ||
                        level_.base_tiles[index(
                            static_cast<std::uint16_t>(fallback_target_x),
                            static_cast<std::uint16_t>(fallback_target_y))] !=
                            kEmpty) {
                        direction = 0;
                    }
                }
            }
        }
    }
    return direction;
}

std::uint8_t GameplaySession::player_animation_for_enemy_logic() const noexcept {
    if (!action_active_) {
        return 0;
    }
    const auto facing = direction_code(action_direction_);
    if (player_x_ == 0 || player_y_ == 0 ||
        player_x_ + 1 >= level_.width || player_y_ + 1 >= level_.height) {
        return action_animation_;
    }
    const auto player_tile = index(player_x_, player_y_);
    const auto environment_cell = player_tile < level_.environment_tiles.size()
        ? level_.environment_tiles[player_tile]
        : 0;
    return map_player_animation_request(
        action_animation_,
        facing,
        true,
        environment_cell,
        level_.base_tiles[player_tile + level_.width]);
}

bool GameplaySession::retractable_spike_occupies(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return true;
    }
    for (std::uint16_t source_y = 0; source_y < level_.height; ++source_y) {
        for (std::uint16_t source_x = 0; source_x < level_.width; ++source_x) {
            const auto tile = index(source_x, source_y);
            if (level_.base_tiles[tile] != 28) {
                continue;
            }
            const auto spike = retractable_spike_state(
                world_ticks_, level_.state_tiles[tile]);
            for (int segment = 0; segment < spike.occupied_tiles; ++segment) {
                if (static_cast<int>(source_x) == x &&
                    static_cast<int>(source_y) +
                            segment * static_cast<int>(spike.direction_y) == y) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool GameplaySession::retractable_spike_blocks_player_entry(
    int x,
    int y) const noexcept {
    if (!in_bounds(x, y)) {
        return true;
    }

    // move() runs before step() advances the world tick, but Java computes
    // the spike timers for the current frame before its movement dispatch.
    const auto evaluation_tick = world_ticks_;
    const auto slow_extension =
        retractable_spike_state(evaluation_tick, 0).extension_pixels;
    const auto fast_extension =
        retractable_spike_state(evaluation_tick, 8).extension_pixels;
    if (slow_extension < 24 && fast_extension < 24) {
        return false;
    }

    for (const auto adjacent_y : {y - 1, y + 1}) {
        if (!in_bounds(x, adjacent_y)) {
            continue;
        }
        const auto tile = index(
            static_cast<std::uint16_t>(x),
            static_cast<std::uint16_t>(adjacent_y));
        if (level_.base_tiles[tile] != 28) {
            continue;
        }
        const auto state = level_.state_tiles[tile];
        if (fast_extension >= 24 ||
            (slow_extension >= 24 && (state & 8) == 0)) {
            return true;
        }
    }
    return false;
}

bool GameplaySession::can_patroller_enter(int x, int y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }
    const auto tile = index(static_cast<std::uint16_t>(x), static_cast<std::uint16_t>(y));
    if (level_.base_tiles[tile] != kEmpty) {
        return false;
    }
    const auto trigger_value = level_.trigger_tiles[tile];
    const auto trigger = trigger_value & 0xff;
    // Exact cGame.method_310() predicate used by methods 206, 324, 325 and
    // 331. Trigger 7 is passable only after its linked door state is open.
    return trigger != 14 && trigger != 33 && trigger != 4 && trigger != 32 &&
        (trigger != 7 || ((trigger_value >> 8) & 0xf0) != 0);
}

bool GameplaySession::apply_damage(
    std::uint8_t amount,
    std::uint8_t knockback_direction) {
    if (amount == 0 || dead_ || death_ticks_ > 0 || health_ == 0 ||
        invulnerability_ticks_ > 0 || burn_ticks_ > 0 ||
        chest_search_started_) {
        return dead_;
    }
    health_ = amount >= health_ ? 0 : static_cast<std::uint8_t>(health_ - amount);
    // i.method_61() may replace animation 19 with the hurt animation. Once
    // that happens, i.aB() can no longer finish case 19 and call i.aA().
    suicide_ticks_ = 0;
    pending_events_.push_back(GameplayEvent::HeroHurt);
    hurt_ticks_ = GameplaySession::kHurtAnimationSteps;
    invulnerability_ticks_ = kDamageInvulnerabilitySteps;
    if (knockback_direction >= 1 && knockback_direction <= 4) {
        const auto first_direction = knockback_direction;
        auto candidate = first_direction;
        do {
            const auto [dx, dy] = ice_direction_delta(candidate);
            const auto target_x = static_cast<int>(player_x_) + dx;
            const auto target_y = static_cast<int>(player_y_) + dy;
            if (in_bounds(target_x, target_y)) {
                const auto target = index(
                    static_cast<std::uint16_t>(target_x),
                    static_cast<std::uint16_t>(target_y));
                const auto foreground = static_cast<std::int8_t>(
                    level_.trigger_tiles[target] & 0xff);
                if (level_.base_tiles[target] == kEmpty && foreground < 0) {
                    player_x_ = static_cast<std::uint16_t>(target_x);
                    player_y_ = static_cast<std::uint16_t>(target_y);
                    player_motion_ticks_ = 18;
                    player_motion_started_tick_ = world_ticks_ + 1;
                    player_motion_direction_ = move_direction(candidate);
                    break;
                }
            }
            candidate = candidate >= 4
                ? 1
                : static_cast<std::uint8_t>(candidate + 1);
        } while (candidate != first_direction);
    }
    return false;
}

bool GameplaySession::apply_burn_damage(std::uint8_t amount) {
    // The selected JAR's method_61 case 64 calls method_211(1000) and
    // returns before the generic directional knockback branch. The direction
    // argument present at several call sites is therefore not applied here.
    if (amount == 0 || dead_ || death_ticks_ > 0 || health_ == 0 ||
        invulnerability_ticks_ > 0 || burn_ticks_ > 0 ||
        chest_search_started_) {
        return dead_;
    }
    health_ = amount >= health_ ? 0 : static_cast<std::uint8_t>(health_ - amount);
    suicide_ticks_ = 0;
    hurt_ticks_ = 0;
    burn_ticks_ = kBurnAnimationSteps;
    pending_events_.push_back(GameplayEvent::HeroHurt);
    return false;
}

MoveResult GameplaySession::finish_player_death() {
    if (lives_ > 0) {
        --lives_;
        restore_checkpoint_with_effect();
        return MoveResult::Restored;
    }
    dead_ = true;
    return MoveResult::Died;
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
                    static_cast<void>(apply_burn_damage(1));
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
    } else if (base == 40) {
        diving_gear_ = true;
    } else if (effective_base == 6) {
        ++lives_;
    } else if (effective_base == 7) {
        health_ = max_health_;
    }
    if (base >= 51 && base <= 53) {
        // cGame.method_321() resets frameCounter when a world treasure is
        // collected; method_236() returns to the level result after tick 140.
        treasure_completion_ticks_ = std::uint16_t{0};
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
            chest_reward_amount_ = *chest_reward_base_ == 41 &&
                    level_.state_tiles[tile] > 0
                ? static_cast<std::uint16_t>(level_.state_tiles[tile])
                : 0;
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
                chest_reward_amount_ = 0;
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
        chest_reward_amount_ = 0;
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
    chest_reward_amount_ = 0;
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
    const auto blocked_animation = action_animation_ >= 41 && action_animation_ <= 44;
    const auto vertical = action_direction_ == MoveDirection::Up ||
        action_direction_ == MoveDirection::Down;
    const auto duration = blocked_animation
        ? (vertical ? kVerticalBlockedStrikeAnimationSteps
                    : kHorizontalBlockedStrikeAnimationSteps)
        : (action_direction_ == MoveDirection::Up
               ? kUpStrikeAnimationSteps
               : kHorizontalStrikeAnimationSteps);
    if (action_ticks_ >= duration) {
        action_active_ = false;
        action_kind_ = ActionKind::None;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_animation_ = 0;
    }
    return hit;
}

bool GameplaySession::begin_tool_action(MoveDirection facing) {
    const auto direction_code = [](MoveDirection direction) noexcept {
        switch (direction) {
        case MoveDirection::Up: return 1;
        case MoveDirection::Right: return 2;
        case MoveDirection::Down: return 3;
        case MoveDirection::Left: return 4;
        }
        return 1;
    };
    const auto move_direction = [](int direction) noexcept {
        switch (direction) {
        case 1: return MoveDirection::Up;
        case 2: return MoveDirection::Right;
        case 3: return MoveDirection::Down;
        case 4: return MoveDirection::Left;
        default: return MoveDirection::Up;
        }
    };

    const int facing_code = direction_code(facing);
    int hook_direction = -1;
    int hook_preference = 0;
    bool hook_ambiguous = false;
    if (tool_state_ >= 2 && level_.width > 3) {
        for (const int candidate_direction : {2, 4}) {
            const int dx = candidate_direction == 2 ? 1 : -1;
            const bool has_full_reach = dx > 0
                ? player_x_ < static_cast<std::uint16_t>(level_.width - 3)
                : player_x_ > 3;
            if (!has_full_reach) {
                continue;
            }
            for (int distance = 1; distance <= 3; ++distance) {
                const auto x = static_cast<int>(player_x_) + dx * distance;
                const auto tile = index(static_cast<std::uint16_t>(x), player_y_);
                const auto base = level_.base_tiles[tile];
                const auto state = level_.state_tiles[tile];
                if (is_closed_door(x, player_y_)) {
                    break;
                }
                if (base == 48 && (state & 8) != 0) {
                    continue;
                }
                if (base == kEmpty) {
                    continue;
                }
                if (!can_select_hook_target(base, state) || distance == 1) {
                    break;
                }
                if (base == 11 || base == 19 || base == 43) {
                    hook_preference |= candidate_direction;
                }
                if (hook_direction >= 0) {
                    hook_ambiguous = true;
                    hook_direction = hook_preference == 2 ? 2 :
                        hook_preference == 4 ? 4 : -1;
                } else {
                    hook_direction = candidate_direction;
                }
                break;
            }
        }
    }

    int hammer_direction = -1;
    if (tool_state_ >= 1) {
        constexpr std::array<int, 12> kTargetDx{
            0, 1, 0, -1, 1, 1, -1, -1, 0, 2, 0, -2};
        constexpr std::array<int, 12> kTargetDy{
            -1, 0, 1, 0, -1, 1, 1, -1, -2, 0, 2, 0};
        constexpr std::array<int, 12> kMotionMasks{
            0, 0, 0, 0, 3, 6, 12, 9, 1, 2, 4, 8};
        int target_count = 0;
        for (std::size_t candidate_index = 0;
             candidate_index < kTargetDx.size();
             ++candidate_index) {
            const auto x = static_cast<int>(player_x_) + kTargetDx[candidate_index];
            const auto y = static_cast<int>(player_y_) + kTargetDy[candidate_index];
            if (!in_bounds(x, y)) {
                continue;
            }
            const auto tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(y));
            const auto base = level_.base_tiles[tile];
            const auto state = level_.state_tiles[tile];
            const auto movement_direction = state & 7;
            bool moving_enemy = false;
            int selected_direction = -1;
            bool candidate = false;
            switch (base) {
            case 9:
            case 18:
            case 30:
                candidate = kMotionMasks[candidate_index] == 0;
                break;
            case 19:
            case 43:
                moving_enemy = (state & 0xf8) == 0;
                break;
            case 45:
                moving_enemy = (state & 0xf) != 10;
                break;
            case 46:
            case 49:
            case 50:
                if (kMotionMasks[candidate_index] == 0) {
                    ++target_count;
                    candidate = true;
                }
                break;
            default:
                break;
            }

            if (moving_enemy) {
                if (kMotionMasks[candidate_index] == 0) {
                    selected_direction = static_cast<int>(candidate_index) + 1;
                } else if (object_motions_[tile].progress >= 12) {
                    if ((kMotionMasks[candidate_index] & 1) != 0 &&
                        movement_direction == 3) {
                        selected_direction = kTargetDx[candidate_index] == 0 ? 1 :
                            kTargetDx[candidate_index] < 0 ? 4 : 2;
                    } else if ((kMotionMasks[candidate_index] & 8) != 0 &&
                               movement_direction == 2) {
                        selected_direction = kTargetDy[candidate_index] == 0 ? 4 :
                            kTargetDy[candidate_index] < 0 ? 1 : 3;
                    }
                }
                if (selected_direction != -1) {
                    candidate = true;
                    ++target_count;
                }
            }

            if (!candidate) {
                continue;
            }
            if (target_count == 0) {
                if (facing_code == static_cast<int>(candidate_index) + 1) {
                    hammer_direction = facing_code;
                } else if (hammer_direction < 0) {
                    hammer_direction = static_cast<int>(candidate_index) + 1;
                }
            } else if (target_count != 1) {
                hammer_direction = facing_code;
                break;
            } else {
                hammer_direction = selected_direction;
            }
        }
    }

    int selected_direction = facing_code;
    bool use_hook = false;
    if (hammer_direction > 0 && hook_direction == facing_code) {
        use_hook = true;
    } else if (hammer_direction > 0 && hook_direction < 0 && !hook_ambiguous) {
        selected_direction = hammer_direction;
    } else if (hammer_direction >= 0 || hook_direction <= 0 || hook_ambiguous) {
        if (hook_ambiguous && (facing_code == 2 || facing_code == 4)) {
            use_hook = true;
        } else if (hook_ambiguous && hook_direction > 0) {
            use_hook = true;
            selected_direction = hook_direction;
        }
    } else {
        use_hook = true;
        selected_direction = hook_direction;
    }

    if (use_hook && begin_hook(move_direction(selected_direction))) {
        return true;
    }

    action_kind_ = ActionKind::Strike;
    action_active_ = true;
    action_hit_applied_ = false;
    action_ticks_ = 0;
    action_direction_ = move_direction(selected_direction);
    action_animation_ = action_direction_ == MoveDirection::Up ? 13u :
        action_direction_ == MoveDirection::Right ? 14u :
        action_direction_ == MoveDirection::Down ? 15u : 16u;
    return true;
}

bool GameplaySession::can_select_hook_target(
    std::uint8_t base,
    std::int32_t state) const noexcept {
    if (base == 48 && (state & 8) != 0) {
        return false;
    }
    switch (base) {
    case 0:
    case 1:
    case 8:
    case 9:
    case 11:
    case 14:
    case 19:
    case 43:
    case 47:
    case 48:
        return true;
    default:
        return false;
    }
}

bool GameplaySession::can_attach_hook_target(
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

bool GameplaySession::begin_hook(MoveDirection direction) {
    const int dx = direction == MoveDirection::Right ? 1 : -1;
    for (int distance = 1; distance <= 3; ++distance) {
        const auto x = static_cast<int>(player_x_) + dx * distance;
        if (!in_bounds(x, player_y_) || is_closed_door(x, player_y_)) {
            break;
        }
        const auto tile = index(static_cast<std::uint16_t>(x), player_y_);
        const auto base = level_.base_tiles[tile];
        const auto state = level_.state_tiles[tile];
        if (base == 48 && (state & 8) != 0) {
            continue;
        }
        if (base == kEmpty) {
            continue;
        }
        if (distance == 1 || !can_select_hook_target(base, state)) {
            break;
        }
        const auto tip_x = static_cast<std::uint16_t>(
            static_cast<int>(player_x_) + dx);
        const auto tip = index(tip_x, player_y_);
        if (level_.base_tiles[tip] != kEmpty) {
            return false;
        }
        action_kind_ = ActionKind::Hook;
        action_active_ = true;
        action_hit_applied_ = false;
        action_ticks_ = 0;
        action_direction_ = direction;
        action_animation_ = hook_action_animation(false);
        hook_phase_ = HookPhase::Extending;
        hook_tip_x_ = tip_x;
        hook_target_x_ = static_cast<std::uint16_t>(x);
        hook_target_y_ = player_y_;
        hook_progress_ = kHookMotionUnits;
        hook_distance_ = 0;
        hook_target_original_state_ = -1;
        level_.base_tiles[tip] = 32;
        level_.state_tiles[tip] = 4 | (dx > 0 ? 1 : 0);
        // Java case 6 seeds the first hook segment with cByte=30. It is not
        // dispatched until the following world pass.
        object_activity_ticks_[tip] = kHookSegmentStartActivityTicks;
        object_motions_[tip] = ObjectMotionState{
            dx > 0 ? ObjectMotionPhase::HookExtendRight
                   : ObjectMotionPhase::HookExtendLeft,
            kHookMotionUnits,
            0,
            0};
        return true;
    }
    return false;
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
    const auto wake_hook_dispatch_neighborhood = [this](std::uint16_t x) {
        // bX_void() writes cByte=24 for the current segment and then calls
        // q_void_int_int(), which leaves the complete 3x3 neighborhood at
        // the wake value 48. Keep both writes explicit: the former is the
        // source state, while the latter is what later map dispatch sees.
        object_activity_ticks_[index(x, player_y_)] = kObjectActivityTicks;
        wake_object_physics_near(x, player_y_);
    };
    if (hook_phase_ == HookPhase::Extending) {
        const auto tip = index(hook_tip_x_, player_y_);
        if (hook_progress_ > 0) {
            hook_progress_ = static_cast<std::uint8_t>(
                hook_progress_ > kHookStep ? hook_progress_ - kHookStep : 0);
            object_motions_[tip].progress = hook_progress_;
            wake_hook_dispatch_neighborhood(hook_tip_x_);
            return true;
        }
        const auto next_x = static_cast<int>(hook_tip_x_) + dx;
        if (!in_bounds(next_x, player_y_)) {
            wake_hook_dispatch_neighborhood(hook_tip_x_);
            cancel_hook();
            return false;
        }
        const auto next = index(static_cast<std::uint16_t>(next_x), player_y_);
        if (level_.base_tiles[next] != kEmpty &&
            can_attach_hook_target(level_.base_tiles[next], level_.state_tiles[next])) {
            wake_hook_dispatch_neighborhood(hook_tip_x_);
            hook_target_x_ = static_cast<std::uint16_t>(next_x);
            hook_target_y_ = player_y_;
            contact_hook_target(next);
            return true;
        }
        const auto trigger = level_.trigger_tiles[next] & 0xff;
        const auto tip_state = level_.state_tiles[tip];
        const auto remaining_segments = tip_state >> 1;
        if (level_.base_tiles[next] != kEmpty || trigger == 14 || trigger == 33 ||
            is_closed_door(next_x, player_y_) || remaining_segments <= 0) {
            wake_hook_dispatch_neighborhood(hook_tip_x_);
            cancel_hook();
            return false;
        }
        wake_hook_dispatch_neighborhood(hook_tip_x_);
        hook_tip_x_ = static_cast<std::uint16_t>(next_x);
        hook_progress_ = kHookMotionUnits;
        level_.base_tiles[next] = 32;
        level_.state_tiles[next] = ((remaining_segments - 1) << 1) |
            (tip_state & 1);
        // bX_void() creates the next segment with cByte=30, then calls
        // q_void_int_int(current), which wakes the surrounding 3x3 cells to
        // 48. The Java aO() pass scans x in ascending order: a rightward
        // segment is therefore dispatched again in this same pass, while a
        // leftward segment has already passed the scan cursor and waits for
        // the next pass.
        object_activity_ticks_[next] = kObjectActivityWakeTicks;
        object_motions_[next] = ObjectMotionState{
            dx > 0 ? ObjectMotionPhase::HookExtendRight
                   : ObjectMotionPhase::HookExtendLeft,
            kHookMotionUnits,
            0,
            0};
        if (dx > 0) {
            // bd() sees the newly-created right segment later in the same
            // aO() scan and applies one 6-unit progress step immediately.
            hook_progress_ = static_cast<std::uint8_t>(kHookMotionUnits - kHookStep);
            object_motions_[next].progress = hook_progress_;
        }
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
    // method_263() calls method_345(current - var1) after the final transfer,
    // where var1 is the last pull direction. This is the previous source
    // cell, not an unconditional target-centered wake.
    const int final_pull_dx = action_direction_ == MoveDirection::Right ? -1 : 1;
    const int final_source_x = static_cast<int>(hook_target_x_) - final_pull_dx;
    if (in_bounds(final_source_x, hook_target_y_)) {
        wake_object_physics_near(
            static_cast<std::uint16_t>(final_source_x), hook_target_y_);
    }
    if (hook_target_x_ == player_x_ && hook_target_y_ == player_y_) {
        static_cast<void>(collect_at_player());
    }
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
    if (base == 1 || base == 2 || base == 4 || base == 5 ||
        base == 6 || base == 7) {
        hook_distance_ = static_cast<std::int8_t>(hook_distance_ -
            (action_direction_ == MoveDirection::Right ? 1 : -1));
    }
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
    const auto moved_base = level_.base_tiles[source];
    const bool collectible_target = moved_base == 1 || moved_base == 2 ||
        moved_base == 4 || moved_base == 5 || moved_base == 6 || moved_base == 7;
    if (destination_x == player_x_ && hook_target_y_ == player_y_ &&
        !collectible_target) {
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
    // cGame.method_263() calls method_345() after every hook transfer. The
    // pulled object therefore re-enters the falling-object dispatcher as soon
    // as the hook animation has finished; without this wake the new cell can
    // remain permanently dormant when it has no support below it.
    object_activity_ticks_[destination] = kObjectActivityTicks;
    level_.base_tiles[source] = kEmpty;
    level_.state_tiles[source] = -1;
    object_motions_[source] = {};
    wake_object_physics_near(source_x, hook_target_y_);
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

bool GameplaySession::moving_object_overlaps_tile(
    int tile_x,
    int tile_y,
    int object_x,
    int object_y) const noexcept {
    if (std::abs(tile_x - object_x) > 1 || std::abs(tile_y - object_y) > 1 ||
        !in_bounds(object_x, object_y)) {
        return false;
    }
    const auto object = index(
        static_cast<std::uint16_t>(object_x),
        static_cast<std::uint16_t>(object_y));
    const auto direction = static_cast<std::uint8_t>(level_.state_tiles[object] & 7);
    const auto progress = direction == 0 ? 0 : object_motions_[object].progress;
    const auto [move_x, move_y] = ice_direction_delta(direction);
    const auto tile_pixel_x = tile_x * 24;
    const auto tile_pixel_y = tile_y * 24;
    const auto object_pixel_x = object_x * 24 - move_x * progress;
    const auto object_pixel_y = object_y * 24 - move_y * progress;
    return std::abs(tile_pixel_x - object_pixel_x) < 24 &&
        std::abs(tile_pixel_y - object_pixel_y) < 24;
}

bool GameplaySession::patroller_overlaps_player(
    int object_x,
    int object_y,
    std::int32_t object_state,
    std::uint8_t object_progress) const noexcept {
    if (!in_bounds(object_x, object_y) ||
        std::abs(object_x - static_cast<int>(player_x_)) > 1 ||
        std::abs(object_y - static_cast<int>(player_y_)) > 1) {
        return false;
    }

    constexpr std::array<int, 5> direction_x{0, 0, -1, 0, 1};
    constexpr std::array<int, 5> direction_y{0, 1, 0, -1, 0};
    const auto object_direction = static_cast<std::uint8_t>(object_state & 7);
    const auto player_direction = player_turning_
        ? 0u
        : direction_code(player_motion_direction_);
    const auto player_progress = player_turning_ ? 0 : player_motion_ticks_;
    const auto object_dx = object_direction < direction_x.size()
        ? direction_x[object_direction]
        : 0;
    const auto object_dy = object_direction < direction_y.size()
        ? direction_y[object_direction]
        : 0;
    const auto player_dx = player_direction < direction_x.size()
        ? direction_x[player_direction]
        : 0;
    const auto player_dy = player_direction < direction_y.size()
        ? direction_y[player_direction]
        : 0;
    const auto object_pixel_x = object_x * kTileSize +
        object_dx * static_cast<int>(object_progress);
    const auto object_pixel_y = object_y * kTileSize +
        object_dy * static_cast<int>(object_progress);
    const auto player_pixel_x = static_cast<int>(player_x_) * kTileSize +
        player_dx * static_cast<int>(player_progress);
    const auto player_pixel_y = static_cast<int>(player_y_) * kTileSize +
        player_dy * static_cast<int>(player_progress);
    return std::abs(object_pixel_x - player_pixel_x) < kTileSize &&
        std::abs(object_pixel_y - player_pixel_y) < kTileSize;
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
    if (!target_in_bounds) {
        return false;
    }
    const auto base = level_.base_tiles[tile];
    const bool ice_hammer = tool_state_ >= 8;
    bool changed = false;
    bool consumed = false;
    bool blocked = false;
    if (ice_hammer) {
        spawn_effect(
            GameplayEffectKind::ToolImpact,
            static_cast<std::uint16_t>(target_x),
            static_cast<std::uint16_t>(target_y),
            0,
            kToolImpactEffectSteps);
        changed = true;
    }

    switch (base) {
    case 0:
        blocked = true;
        break;
    case 9:
        consumed = true;
        changed = thaw_frozen_object(tile) || changed;
        break;
    case 10:
        // DiamondRushSource/i.java:aBoolean() only commits a player-layer 10
        // break when xByte == 3.  The structured water controller represents
        // that idle gate with dispatcher mode 3 and no pending pool/reflow
        // cursor; active water phases must leave the web untouched.
        if (water_action_gate_open() && level_.state_tiles[tile] <= 0) {
            level_.state_tiles[tile] = 1;
            object_activity_ticks_[tile] = kObjectActivityTicks;
            consumed = true;
            changed = true;
        }
        break;
    case 16:
        consumed = true;
        blocked = true;
        break;
    case 18: {
        const auto player_trigger = level_.trigger_tiles[index(player_x_, player_y_)] & 0xff;
        if (color_switch_direction_ == 0 && player_trigger != 15 && player_trigger != 16) {
            color_switch_direction_ = color_switch_progress_ == 0 ? 1 : -1;
            pending_events_.push_back(GameplayEvent::Switch);
        }
        consumed = true;
        changed = true;
        break;
    }
    case 30:
        if (level_.state_tiles[tile] == 0) {
            level_.state_tiles[tile] = 1;
            pending_events_.push_back(GameplayEvent::Break);
        }
        consumed = true;
        changed = true;
        break;
    default:
        if ((base != kEmpty && base >= 80) || is_closed_door(target_x, target_y)) {
            consumed = true;
            blocked = true;
        }
        break;
    }

    if (blocked) {
        pending_events_.push_back(GameplayEvent::HammerBlocked);
        action_animation_ = action_direction_ == MoveDirection::Up ? 41u :
            action_direction_ == MoveDirection::Right ? 42u :
            action_direction_ == MoveDirection::Down ? 43u : 44u;
        action_ticks_ = 0;
        changed = true;
    }
    if (consumed) {
        return changed;
    }

    constexpr std::array<std::pair<int, int>, 5> kHitOffsets{{
        {0, 0}, {1, 0}, {-1, 0}, {0, 1}, {0, -1}}};
    for (const auto [offset_x, offset_y] : kHitOffsets) {
        const auto candidate_x = target_x + offset_x;
        const auto candidate_y = target_y + offset_y;
        if (!in_bounds(candidate_x, candidate_y)) {
            continue;
        }
        const auto candidate = index(
            static_cast<std::uint16_t>(candidate_x),
            static_cast<std::uint16_t>(candidate_y));
        const auto candidate_base = level_.base_tiles[candidate];
        bool hit = candidate_base == 1 &&
            candidate_x == target_x && candidate_y == target_y;
        const bool enemy = candidate_base == 19 || candidate_base == 43 ||
            candidate_base == 45 || candidate_base == 46 || candidate_base == 49;
        if (enemy) {
            hit = moving_object_overlaps_tile(
                target_x, target_y, candidate_x, candidate_y);
        }
        if (!hit || (candidate_x == player_x_ && candidate_y == player_y_)) {
            continue;
        }
        if (ice_hammer) {
            if (enemy) {
                pending_events_.push_back(GameplayEvent::EnemyHurt);
            }
            changed = freeze_object(candidate) || changed;
        } else if (enemy && (candidate_base == 46 || candidate_base == 49)) {
            pending_events_.push_back(GameplayEvent::EnemyHurt);
            changed = true;
        } else if (enemy) {
            changed = strike_enemy(candidate) || changed;
        }
    }
    return changed;
}

bool GameplaySession::water_action_gate_open() const noexcept {
    return water_controller_.dispatcher_mode == 3 &&
        water_controller_.reflow_flow == 0 &&
        water_controller_.pool_tick < 0 &&
        water_controller_.fill_tick < 0;
}

bool GameplaySession::strike_enemy(std::size_t tile) {
    const auto base = level_.base_tiles[tile];
    if (base != 19 && base != 43 && base != 45 && base != 46 && base != 49) {
        return false;
    }
    if (base == 46 || base == 49) {
        // The original collision routine reports the hit but deliberately skips
        // the ordinary enemy hurt transition for these two objects.
    } else if (base == 43 && (level_.state_tiles[tile] & 0xf8) == 0) {
        auto state = level_.state_tiles[tile];
        if ((state & 0x18000) == 0) {
            remove_enemy_with_effect(tile);
        } else {
            state -= 0x8000;
            const auto x = static_cast<std::uint16_t>(tile % level_.width);
            const auto y = static_cast<std::uint16_t>(tile / level_.width);
            state = (state & ~kPatrollerTargetXMask) |
                (static_cast<std::int32_t>(x) << 17);
            state = (state & ~kPatrollerTargetYMask) |
                (static_cast<std::int32_t>(y) << 24);
            if ((state & 7) == 1 || (state & 7) == 3) {
                state = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(state) | 0x80000000u);
            } else {
                state = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(state) & 0x7fffffffu);
            }
            level_.state_tiles[tile] = (state & ~0xf8) | 0x78;
            object_motions_[tile] = {};
        }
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
    // cGame.method_335()/method_345() wake the struck enemy's field_336
    // neighborhood. Keep dispatching the hurt countdown until it reaches
    // zero; otherwise the discrete port leaves a patroller frozen forever
    // once its old activity window expires.
    if (level_.base_tiles[tile] == base) {
        object_activity_ticks_[tile] = kObjectActivityTicks;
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
                begin_water_reflow_at(x, y);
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
                        object_activity_ticks_[neighbor] = kObjectActivityTicks;
                    }
                }
            }
            const auto removal_frame = base == 37 ? 8 : 16;
            if (state >= removal_frame) {
                if (base == 37) {
                    // bU_void()/method_330() probes adjacent water on the
                    // exact frame this water-blocking obstacle disappears.
                    begin_water_reflow_at(x, y);
                }
                level_.base_tiles[tile] = kEmpty;
                level_.state_tiles[tile] = state + 1;
                object_motions_[tile] = {};
                // cGame.method_329()/method_330() call method_345() on the
                // exact frame the obstacle disappears. Without this wake,
                // a supported rock or diamond stays dormant until the hero
                // later enters its 3x3 neighborhood.
                wake_object_physics_near(x, y);
                object_activity_ticks_[tile] = kObjectActivityTicks;
            } else {
                ++level_.state_tiles[tile];
                object_activity_ticks_[tile] = kObjectActivityTicks;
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
                    // cGame's retractable-spike case only clears the target
                    // and starts its visual effect; it does not play snd[11].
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
    // DiamondRushSource advances the switch when ((aSInt >> 1) & 1) == 0.
    // Align the first C++ world tick with that starting phase residue without
    // treating world_ticks_ as a globally equivalent aSInt counter.
    const auto source_tick = world_ticks_ == 0 ? 0u : world_ticks_ - 1u;
    if (color_switch_direction_ == 0 || (source_tick & 2u) != 0 ||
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
                bool transformed = false;
                if (trigger == 15 || trigger == 16) {
                    clear_color_switch_target(tile);
                    level_.base_tiles[tile] = trigger == 15 ? 34 : 35;
                    level_.state_tiles[tile] = 0;
                    transformed = true;
                } else if (level_.base_tiles[tile] == 34 ||
                           level_.base_tiles[tile] == 35) {
                    level_.trigger_tiles[tile] =
                        level_.base_tiles[tile] == 34 ? 15 : 16;
                    level_.base_tiles[tile] = kEmpty;
                    level_.state_tiles[tile] = -1;
                    object_motions_[tile] = {};
                    // cGame.method_397() runs after the barrier base becomes
                    // empty, so neighboring settled water can enter this
                    // newly opened cell in the same dispatcher frame.
                    begin_water_reflow_at(x, y);
                    transformed = true;
                }
                if (transformed) {
                    // i.q_void_int_int()/cGame.method_345() wakes the full
                    // 3x3 neighborhood for every barrier cell converted at
                    // switch progress 5. This lets a supported sleeping rock
                    // begin falling in the same dispatcher frame.
                    wake_object_physics_near(x, y);
                }
            }
        }
    }

    if (color_switch_progress_ == 0 || color_switch_progress_ == 9) {
        color_switch_direction_ = 0;
    }
    return true;
}

bool GameplaySession::step_ice_combat_objects(
    std::uint16_t min_x,
    std::uint16_t max_x,
    std::uint16_t min_y,
    std::uint16_t max_y) {
    bool changed = false;
    // cGame.method_304() dispatches the live map in one pass. In particular,
    // a projectile created at a later x/y coordinate is eligible immediately,
    // while one created behind the current cursor waits for the next frame.
    for (std::uint16_t y = static_cast<std::uint16_t>(max_y + 1); y-- > min_y;) {
        for (std::uint16_t x = min_x; x <= max_x; ++x) {
            const auto tile = index(x, y);
            const auto base = level_.base_tiles[tile];
            if ((base != 46 && base != 21) ||
                object_activity_ticks_[tile] == 0) {
                continue;
            }
            auto& activity = object_activity_ticks_[tile];
            activity = activity > kObjectStep
                ? static_cast<std::uint8_t>(activity - kObjectStep)
                : 0;
            if (base == 46) {
                changed = step_ice_wasp_at(x, y) || changed;
            } else {
                changed = step_ice_projectile_at(x, y) || changed;
            }
        }
    }
    return changed;
}

bool GameplaySession::step_ice_wasp_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto tile = index(x, y);
    if (level_.base_tiles[tile] != 46) {
        return false;
    }

    auto state = level_.state_tiles[tile];
    auto animation = static_cast<std::uint8_t>(state & 31);
    auto animation_tick = static_cast<std::uint16_t>((state & 8160) >> 5);
    auto& motion = object_motions_[tile];

    if ((level_.trigger_tiles[tile] & 0xff) == 35) {
        animation_tick = static_cast<std::uint16_t>(
            (animation_tick + 1u) %
            (ice_wasp_animation_duration(animation) + 1u));
        level_.state_tiles[tile] = static_cast<std::int32_t>(animation_tick << 5);
        return true;
    }

    if (animation == 8 || animation == 9) {
        if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kObjectStep
                    ? motion.progress - kObjectStep
                    : 0);
            if ((player_x_ == x && player_y_ == y) ||
                (player_x_ == x && player_y_ == y + 1 &&
                 motion.progress <= kObjectStep)) {
                static_cast<void>(apply_damage(
                    1, static_cast<std::uint8_t>(animation & 7u)));
            }
            return true;
        }
        const auto below = index(x, static_cast<std::uint16_t>(y + 1));
        if (level_.base_tiles[below] == kEmpty) {
            level_.state_tiles[tile] = animation;
            move_object(tile, below, ObjectMotionPhase::Idle, 18, 0, true);
        } else {
            level_.state_tiles[tile] = animation == 8 ? 10 : 11;
            motion = {};
        }
        return true;
    }

    const auto below = index(x, static_cast<std::uint16_t>(y + 1));
    if (level_.base_tiles[below] == kEmpty) {
        level_.state_tiles[tile] = (animation & 1u) == 0 ? 8 : 9;
        move_object(tile, below, ObjectMotionPhase::Idle, 18, 0, true);
        return true;
    }

    if (enemy_hit_by_dynamic_hazard(x, y)) {
        remove_enemy_with_effect(tile);
        pending_events_.push_back(GameplayEvent::EnemyHurt);
        return true;
    }

    const auto player_direction = direction_code(player_motion_direction_);
    const auto player_above = player_x_ == x &&
        static_cast<int>(player_y_) + 1 == y;
    const auto player_left = player_y_ == y &&
        static_cast<int>(player_x_) + 1 == x;
    const auto player_right = player_y_ == y &&
        static_cast<int>(player_x_) == x + 1;
    const bool player_is_adjacent = player_above || player_left || player_right;

    // These are the two explicit jInt==6 shortcuts in method_312(). They
    // are what make a wasp react while the hero crosses its row, instead of
    // waiting for the normal 28-tick idle animation to wrap around.
    const bool vertical_fast_pass =
        player_motion_ticks_ == 6 && player_y_ == y &&
        (player_direction == 1 || player_direction == 3) &&
        animation <= 3 &&
        ((player_x_ < x && level_.base_tiles[index(
              static_cast<std::uint16_t>(x - 1), y)] == kEmpty) ||
         (player_x_ > x && level_.base_tiles[index(
              static_cast<std::uint16_t>(x + 1), y)] == kEmpty));
    const bool horizontal_fast_pass =
        player_motion_ticks_ == 6 && player_x_ == x &&
        (player_direction == 2 || player_direction == 4) &&
        player_y_ < y && y > 0 &&
        level_.base_tiles[index(x, static_cast<std::uint16_t>(y - 1))] ==
            kEmpty;

    if (player_is_adjacent) {
        if (player_above) {
            animation = 17;
        } else if (player_left) {
            animation = 16;
        } else if (player_right) {
            animation = 15;
        }
        animation_tick = 0;
    } else if (horizontal_fast_pass) {
        animation = (animation == 0 || animation == 2) ? 6 : 7;
        animation_tick = 0;
    } else if (vertical_fast_pass) {
        animation = player_x_ < x ? 4 : 5;
        animation_tick = 0;
    } else {
        ++animation_tick;
        if (animation_tick == ice_wasp_projectile_tick(animation)) {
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
            if (projectile_direction != 0 &&
                in_bounds(projectile_x, projectile_y)) {
                const auto projectile = index(
                    static_cast<std::uint16_t>(projectile_x),
                    static_cast<std::uint16_t>(projectile_y));
                if (level_.base_tiles[projectile] == kEmpty) {
                    level_.base_tiles[projectile] = 21;
                    level_.state_tiles[projectile] = projectile_direction;
                    object_motions_[projectile] = ObjectMotionState{
                        ObjectMotionPhase::Idle,
                        kIceProjectileSpawnOffset,
                        0,
                        0};
                    object_activity_ticks_[projectile] =
                        kObjectActivityTicks;
                }
            }
        }

        if (animation_tick > ice_wasp_animation_duration(animation)) {
            animation_tick = 0;
            const auto target_direction = enemy_direction_toward(
                x, y, player_x_, player_y_, false);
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
    object_activity_ticks_[tile] = kObjectActivityTicks;
    return true;
}

bool GameplaySession::step_base14_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto source = index(x, y);
    if (level_.base_tiles[source] != 14 || is_hook_target(source)) {
        return false;
    }

    auto state = level_.state_tiles[source];
    const auto timer = static_cast<std::uint8_t>(
        (static_cast<std::uint32_t>(state) >> 8u) & 0xffu);
    auto direction = (state & 8) != 0 ? 4u : 2u;
    if (timer >= 20) {
        const auto side_x = direction == 4
            ? static_cast<int>(x) - 1
            : static_cast<int>(x) + 1;
        const auto side_base = in_bounds(side_x, y)
            ? level_.base_tiles[index(
                  static_cast<std::uint16_t>(side_x), y)]
            : 0xff;
        const auto side_open = side_base == kEmpty || side_base == 16 ||
            side_base == 19 || side_base == 43;
        if (can_accept_object(x, static_cast<int>(y) + 1) || side_open) {
            level_.state_tiles[source] =
                (state & ~0xff00) | (19 << 8);
        }
    } else {
        auto& motion = object_motions_[source];
        if (timer > 0) {
            level_.state_tiles[source] =
                (state & ~0xff00) |
                (static_cast<std::int32_t>(timer - 1) << 8);
            object_activity_ticks_[source] = kObjectActivityTicks;
        } else if (motion.progress > 0) {
            motion.progress = static_cast<std::uint8_t>(
                motion.progress > kObjectStep
                    ? motion.progress - kObjectStep
                    : 0);
        } else {
            auto destination_x = x;
            auto destination_y = y;
            if (can_accept_object(x, static_cast<int>(y) + 1)) {
                destination_y = static_cast<std::uint16_t>(y + 1);
                direction = 3;
            } else {
                const auto side_x = direction == 4
                    ? static_cast<int>(x) - 1
                    : static_cast<int>(x) + 1;
                if (can_accept_object(side_x, y)) {
                    destination_x = static_cast<std::uint16_t>(side_x);
                } else {
                    direction = 0;
                    const auto side_base = in_bounds(side_x, y)
                        ? level_.base_tiles[index(
                              static_cast<std::uint16_t>(side_x), y)]
                        : 0xff;
                    if (side_base != 16 && side_base != 19 &&
                        side_base != 43) {
                        // method_336() parks a blocked base-14 mover at
                        // timer 20 unless the side cell is one of the
                        // explicit enemy blockers.
                        state = (state & ~0xff00) | (20 << 8);
                    }
                }
            }

            if (destination_x != x || destination_y != y) {
                move_object(
                    source,
                    index(destination_x, destination_y),
                    ObjectMotionPhase::Idle,
                    kRockFallMotionUnits,
                    0,
                    true);
                const auto destination = index(destination_x, destination_y);
                level_.state_tiles[destination] =
                    (level_.state_tiles[destination] & ~7) | direction;
            } else {
                level_.state_tiles[source] =
                    (state & ~7) | direction;
            }
        }
    }

    // method_336() tests the object's current tile after advancing its
    // motion. It does not use the generic player-contact direction.
    if (player_x_ == x && player_y_ == y) {
        static_cast<void>(apply_damage(
            1, static_cast<std::uint8_t>(direction)));
    }
    return true;
}

void GameplaySession::begin_ice_projectile_impact(std::size_t tile) {
    level_.state_tiles[tile] |= 8;
    object_motions_[tile] = {};
}

bool GameplaySession::step_ice_projectile_at(
    std::uint16_t x,
    std::uint16_t y) {
    const auto tile = index(x, y);
    if (level_.base_tiles[tile] != 21) {
        return false;
    }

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
            object_activity_ticks_[tile] = 0;
        } else {
            object_activity_ticks_[tile] = kObjectActivityTicks;
        }
        return true;
    }

    const auto [dx, dy] = ice_direction_delta(direction);
    if (dx == 0 && dy == 0) {
        begin_ice_projectile_impact(tile);
        object_activity_ticks_[tile] = kObjectActivityTicks;
        return true;
    }
    const auto target_x = static_cast<int>(x) + dx;
    const auto target_y = static_cast<int>(y) + dy;
    if (!in_bounds(target_x, target_y)) {
        begin_ice_projectile_impact(tile);
        object_activity_ticks_[tile] = kObjectActivityTicks;
        return true;
    }
    if ((player_x_ == x && player_y_ == y) ||
        (player_x_ == target_x && player_y_ == target_y &&
         motion.progress <= kIceProjectileStep)) {
        // cGame.method_306(48) uses method_61(2,48,0).
        static_cast<void>(apply_damage(2));
    }

    if (motion.progress > 0) {
        motion.progress = static_cast<std::uint8_t>(
            motion.progress > kIceProjectileStep
                ? motion.progress - kIceProjectileStep
                : 0);
        object_activity_ticks_[tile] = kObjectActivityTicks;
        return true;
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
            direction == 4 ? 12 : 24,
            0,
            true);
        object_activity_ticks_[target] = kObjectActivityWakeTicks;
        return true;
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
        object_activity_ticks_[tile] = 0;
        // Java method_334() calls kVoid(source) before rebuilding the
        // crossed spear. That wake is what keeps the spear recreated at the
        // source tile eligible for the next world scan.
        wake_object_physics_near(x, y);
        if (in_bounds(ahead_x, ahead_y)) {
            const auto ahead = index(
                static_cast<std::uint16_t>(ahead_x),
                static_cast<std::uint16_t>(ahead_y));
            if (level_.base_tiles[ahead] == kEmpty) {
                level_.base_tiles[ahead] = 21;
                level_.state_tiles[ahead] = level_.state_tiles[target];
                object_motions_[ahead] = ObjectMotionState{
                    ObjectMotionPhase::Idle,
                    kIceProjectileSpawnOffset,
                    0,
                    0};
            }
        }
        level_.state_tiles[target] = moved_state;
        object_motions_[target] = ObjectMotionState{
            ObjectMotionPhase::Idle,
            kIceProjectileSpawnOffset,
            0,
            0};
        object_activity_ticks_[target] = kObjectActivityWakeTicks;
        return true;
    }

    switch (level_.base_tiles[target]) {
    case 10:
    case 30:
        if (level_.state_tiles[target] < 1) {
            level_.state_tiles[target] = 1;
            // cGame.method_334() advances the terrain destruction state here
            // without emitting the ordinary terrain-break sound.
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
    object_activity_ticks_[target] = kObjectActivityWakeTicks;
    object_activity_ticks_[tile] = kObjectActivityTicks;
    return true;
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
    // aiVoid()/aP() selects x-1 for low-nibble state 2; the shared source
    // branch applies the decrement after loading the current x.
    case 2: --beam_x; break;
    case 4: ++beam_x; break;
    default: beam_x += (lower_state & 16) == 0 ? 1 : -1; break;
    }
    if (!in_bounds(beam_x, y)) {
        ice_beams_[emitter] = {};
        return;
    }
    const auto target = index(static_cast<std::uint16_t>(beam_x), y);
    if (level_.base_tiles[target] != kEmpty) {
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
    const auto x = static_cast<std::uint16_t>(tile % level_.width);
    const auto y = static_cast<std::uint16_t>(tile / level_.width);
    wake_object_physics_near(x, y);
    level_.base_tiles[tile] = 9;
    level_.state_tiles[tile] = static_cast<std::int32_t>(
        (original_state & ~kFrozenAppearanceMask) |
        (static_cast<std::uint32_t>(appearance) << 22u) |
        preserve_base43);
    object_motions_[tile] = {};
    spawn_effect(GameplayEffectKind::Common, x, y, 1, kCommonEffectSteps);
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

void GameplaySession::begin_water_reflow_at(
    std::uint16_t x,
    std::uint16_t y) {
    if (level_.environment_tiles.size() != level_.tile_count() ||
        x == 0 || y == 0 || x + 1 >= level_.width) {
        return;
    }

    // i.t_void_int_int()/cGame.method_397() has a strict priority: water on
    // the left, then the right, then directly above the newly emptied cell.
    std::int8_t direction = 0;
    if (level_.environment_tiles[index(
            static_cast<std::uint16_t>(x - 1), y)] != 0) {
        direction = -1;
    } else if (level_.environment_tiles[index(
                   static_cast<std::uint16_t>(x + 1), y)] != 0) {
        direction = 1;
    } else if (level_.environment_tiles[index(
                   x, static_cast<std::uint16_t>(y - 1))] != 0) {
        direction = 2;
    }
    if (direction == 0) {
        return;
    }

    // i.lVoid()/cGame.method_433(SOUND_SFX_WATER) emits the water SFX at the
    // moment a settled pool is reflowed into the newly opened cell.
    pending_events_.push_back(GameplayEvent::Water);
    const auto current_touch_matches =
        water_controller_.touch_x == static_cast<std::int16_t>(x) &&
        water_controller_.touch_y == static_cast<std::int16_t>(y) &&
        water_controller_.dispatcher_mode == 5;
    const auto active_reflow_head_matches = std::any_of(
        water_flows_.begin(),
        water_flows_.end(),
        [x, y](const WaterFlowState& flow) {
            return flow.active && flow.mode == 6 && flow.x == x && flow.y == y;
        });
    if (current_touch_matches || active_reflow_head_matches) {
        return;
    }
    const auto reflow_busy = water_controller_.dispatcher_mode == 5 ||
        water_controller_.dispatcher_mode == 4 ||
        water_controller_.dispatcher_mode == 1 ||
        water_controller_.reflow_flow != 0 ||
        water_controller_.pool_tick >= 0 ||
        water_controller_.activate_sources ||
        std::any_of(
            water_flows_.begin(),
            water_flows_.end(),
            [](const WaterFlowState& flow) {
                return flow.active &&
                    (flow.mode == 1 || flow.mode == 2 || flow.mode == 3 ||
                     flow.mode == 6 || flow.mode == 7);
            });
    if (reflow_busy || !water_reflow_queue_.empty()) {
        const auto duplicate = std::find_if(
            water_reflow_queue_.begin(),
            water_reflow_queue_.end(),
            [x, y](const WaterReflowRequest& request) {
                return request.x == x && request.y == y;
            });
        if (duplicate == water_reflow_queue_.end()) {
            water_reflow_queue_.push_back(
                WaterReflowRequest{x, y, direction});
        }
        return;
    }
    water_controller_.touch_x = static_cast<std::int16_t>(x);
    water_controller_.touch_y = static_cast<std::int16_t>(y);
    water_controller_.touch_direction = direction;
    water_controller_.dispatcher_mode = 5;
}

bool GameplaySession::step_water() {
    if (level_.environment_tiles.size() != level_.tile_count()) {
        return false;
    }

    const auto can_flow_into = [this](std::size_t tile) noexcept {
        // method_390()/h_void_byte() use (byte)(base - 80), not a signed cast
        // of base itself. This preserves the Java wraparound at 128..207.
        return water_base_is_flowable(level_.base_tiles[tile]);
    };
    const auto set_segment = [&](std::size_t tile,
                                 std::uint8_t segment,
                                 WaterSegmentState state) {
        level_.environment_tiles[tile] = water_pack_segment(
            level_.environment_tiles[tile], segment, state);
        // method_374() marks both the written cell and the cell below active.
        // Objects are dispatched before water, so they observe this wake on
        // the following gameplay tick just as in the Java main loop.
        object_activity_ticks_[tile] = kObjectActivityTicks;
        if (tile / level_.width + 1u < level_.height) {
            object_activity_ticks_[tile + level_.width] = kObjectActivityTicks;
        }
    };
    const auto clear_segment = [&](std::size_t tile,
                                   std::uint8_t segment) {
        level_.environment_tiles[tile] = water_clear_segment(
            level_.environment_tiles[tile], segment);
        // method_394() only wakes the cell whose complete 9-bit segment was
        // cleared; unlike method_374(), it does not wake the row below.
        object_activity_ticks_[tile] = kObjectActivityTicks;
    };
    const auto clear_visual6_for_flow = [&](std::uint8_t id) {
        // cGame.method_396() clears every visual-6 segment whose flow slot is
        // no longer the current mode-7 head. A slot that method_382() releases
        // has no drawable coordinates, so perform that renderer-side cleanup
        // while the packed segment still carries the old flow id.
        for (std::uint16_t y = 0; y < level_.height; ++y) {
            for (std::uint16_t x = 0; x < level_.width; ++x) {
                const auto tile = index(x, y);
                for (std::uint8_t segment = 0; segment < 3; ++segment) {
                    const auto state = water_segment_state(
                        level_.environment_tiles[tile], segment);
                    if (state.flow_id == id && state.visual_state == 6) {
                        clear_segment(tile, segment);
                    }
                }
            }
        }
    };
    const auto allocate_flow = [&]() -> std::uint8_t {
        for (std::uint8_t id = 1; id < water_flows_.size() && id < 8; ++id) {
            if (!water_flows_[id].active) {
                water_flows_[id] = WaterFlowState{};
                water_flows_[id].active = true;
                water_flows_[id].mode = 1;
                water_flow_directions_[id] = 0;
                return id;
            }
        }
        return 0;
    };
    const auto allocate_source = [&]() -> std::uint8_t {
        for (std::uint8_t slot = 0; slot < water_sources_.size(); ++slot) {
            if (water_sources_[slot].mode == 0) {
                return slot;
            }
        }
        return static_cast<std::uint8_t>(water_sources_.size());
    };

    const auto flow_source = [this](const WaterFlowState& flow) -> WaterSourceState* {
        if (flow.source_slot >= water_sources_.size()) {
            return nullptr;
        }
        return &water_sources_[flow.source_slot];
    };

    const auto begin_pool_fill = [&](std::uint8_t flow_id,
                                     WaterFlowState& flow,
                                     std::uint8_t capacity) {
        auto* source = flow_source(flow);
        flow.mode = 2;
        flow.volume_capacity = capacity;
        flow.volume_filled = 0;
        flow.pool_y = static_cast<std::uint16_t>(flow.y + 1);
        flow.pool_right_x = flow.x;
        flow.fill_segment = 2;
        flow.fill_phase = 0;
        flow.run_width = 0;
        flow.partial_segment = 0;
        flow.overflow = false;
        if (source != nullptr) {
            source->mode = 2;
        }
        water_controller_.filled_rows = 0;
        water_controller_.partial_segment = 0;
        water_controller_.fill_tick = 0;
        water_controller_.active_pool_flow = flow_id;
    };

    const auto basin_is_sealed = [&](const WaterFlowState& flow) {
        if (flow.y + 1 >= level_.height) {
            return false;
        }
        const auto blocked = [&](int x, int y) {
            return !in_bounds(x, y) || !can_flow_into(index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(y)));
        };
        if (flow.direction == 0) {
            return water_direction_zero_basin_sealed_reference(
                blocked(static_cast<int>(flow.x) - 1, flow.y),
                blocked(static_cast<int>(flow.x) + 1, flow.y));
        }
        auto scan_x = static_cast<int>(flow.x);
        while (true) {
            scan_x -= flow.direction;
            if (!in_bounds(scan_x, flow.y)) {
                return false;
            }
            const auto scan_result = water_basin_scan_step(
                !blocked(scan_x, static_cast<int>(flow.y) + 1),
                !blocked(scan_x, flow.y));
            if (scan_result == WaterBasinScanResult::Open) {
                return false;
            }
            if (scan_result == WaterBasinScanResult::Sealed) {
                return true;
            }
        }
    };

    const auto step_pool_fill = [&](std::uint8_t id,
                                    WaterFlowState& flow) -> bool {
        auto* source = flow_source(flow);
        if (source == nullptr) {
            flow.active = false;
            flow.mode = 3;
            return false;
        }
        if (flow.fill_phase == 0) {
            if (flow.pool_y == 0) {
                source->mode = 3;
                flow.mode = 3;
                return true;
            }
            --flow.pool_y;
            auto right = static_cast<int>(flow.pool_right_x);
            if (!in_bounds(right, flow.pool_y)) {
                flow.mode = 3;
                return true;
            }
            if (can_flow_into(index(
                    static_cast<std::uint16_t>(right), flow.pool_y))) {
                while (right + 1 < static_cast<int>(level_.width) &&
                       can_flow_into(index(
                           static_cast<std::uint16_t>(right + 1),
                           flow.pool_y))) {
                    ++right;
                }
            } else {
                while (right >= 0 && !can_flow_into(index(
                           static_cast<std::uint16_t>(right), flow.pool_y))) {
                    --right;
                }
            }
            if (right < 0) {
                flow.mode = 3;
                return true;
            }
            auto width = 1;
            while (right - width >= 0 && can_flow_into(index(
                       static_cast<std::uint16_t>(right - width),
                       flow.pool_y))) {
                ++width;
            }
            flow.pool_right_x = static_cast<std::uint16_t>(right);
            flow.run_width = static_cast<std::uint8_t>(
                std::min(width, 31));

            auto remaining = static_cast<int>(source->remaining) - width;
            auto missing = 0;
            flow.partial_segment = 0;
            flow.overflow = false;
            if (remaining < 0) {
                const auto deficit = -remaining;
                auto rounding_test = (width + remaining) * 3 - width;
                auto rounding = 0;
                if (rounding_test != 0 &&
                    rounding_test * 3 <= width * 3 / 2) {
                    rounding = 1;
                }
                flow.partial_segment = static_cast<std::uint8_t>(
                    deficit * 3 / width + rounding);
                flow.overflow = flow.partial_segment > 2;
                missing = deficit;
                remaining = 0;
            }

            auto filled = static_cast<int>(flow.volume_filled) + width - missing;
            if (filled > flow.volume_capacity) {
                const auto correction = static_cast<int>(flow.volume_capacity) - filled;
                filled += correction;
                remaining -= correction;
            }
            flow.volume_filled = static_cast<std::uint8_t>(
                std::clamp(filled, 0, 127));
            source->remaining = static_cast<std::uint8_t>(
                std::clamp(remaining, 0, 127));
            water_controller_.partial_segment = flow.partial_segment;
            flow.fill_phase = 1;
            return true;
        }

        const auto width = static_cast<int>(flow.run_width);
        if (width == 0 || water_controller_.fill_tick == 0 ||
            water_controller_.fill_tick % width != 0) {
            return false;
        }
        water_controller_.fill_tick = 0;
        const auto segment = flow.fill_segment;
        // cGame.method_385() writes field_43 for every completed fill tick;
        // keep the public flow snapshot on the segment being materialized.
        flow.segment = segment;
        if (!flow.overflow) {
            for (auto offset = 0; offset < width; ++offset) {
                const auto x = static_cast<int>(flow.pool_right_x) - offset;
                if (!in_bounds(x, flow.pool_y)) {
                    continue;
                }
                if (water_controller_.filled_rows > 0) {
                    auto next_segment = static_cast<std::uint8_t>(segment + 1);
                    auto next_y = static_cast<int>(flow.pool_y);
                    if (next_segment > 2) {
                        next_segment = 0;
                        ++next_y;
                    }
                    if (in_bounds(x, next_y)) {
                        const auto next_tile = index(
                            static_cast<std::uint16_t>(x),
                            static_cast<std::uint16_t>(next_y));
                        if (can_flow_into(next_tile)) {
                            auto next_state = water_segment_state(
                                level_.environment_tiles[next_tile],
                                next_segment);
                            next_state.visual_state = 8;
                            set_segment(next_tile, next_segment, next_state);
                        }
                    }
                }
                const auto tile = index(
                    static_cast<std::uint16_t>(x), flow.pool_y);
                auto current = water_segment_state(
                    level_.environment_tiles[tile], segment);
                current.flow_id = id;
                current.visual_state = 7;
                set_segment(tile, segment, current);
            }
            ++water_controller_.filled_rows;
        }

        if (flow.overflow ||
            ((flow.volume_filled >= flow.volume_capacity ||
              source->remaining == 0) &&
             segment == flow.partial_segment)) {
            flow.overflow = false;
            flow.mode = source->remaining == 0 ? 5 : 3;
            if (source->remaining == 0) {
                source->mode = 3;
                if (water_controller_.pool_tick < 0) {
                    water_controller_.fill_tick = -1;
                    // method_385() only enters dispatcher mode 4 when no
                    // method_384() reflow is coupled to this fill. Otherwise
                    // the old pool must finish descending first and performs
                    // this transition itself at pool_target_y.
                    water_controller_.dispatcher_mode = 4;
                }
            }
            return true;
        }

        if (segment == 0) {
            flow.fill_phase = 0;
            flow.fill_segment = 2;
        } else {
            --flow.fill_segment;
        }
        return true;
    };

    // i.f_int_int_int()/cGame.method_398() detaches water already below a
    // side opening into a stable pool before the remaining volume becomes a
    // temporary source. This prevents the same water from being counted
    // twice while the upper pool drains through the removed obstacle.
    const auto transfer_lower_reflow_water = [&](int start_x,
                                                  int start_y,
                                                  int direction) -> int {
        if (direction == 0) {
            return 0;
        }
        int x = start_x;
        int y = start_y;
        int total = 0;
        std::uint8_t pool_id = 0;

        const auto finish = [&](int volume) {
            if (pool_id != 0 && pool_id < water_flows_.size()) {
                // i.java:16591-16592 writes the accumulated lower-run width
                // into the newly allocated pool's field 7..13. In the
                // structured state this is the filled-volume field; the old
                // pool remains the source used for the subtraction below.
                water_flows_[pool_id].volume_filled = static_cast<std::uint8_t>(
                    std::clamp(volume, 0, 127));
            }
            return volume;
        };

        for (std::size_t guard = 0; guard < level_.tile_count(); ++guard) {
            int crossed = 0;
            const auto crosses_supported_barrier = [&]() {
                if (!in_bounds(x + direction, y - 1) || !in_bounds(x, y)) {
                    return false;
                }
                const auto tile = index(
                    static_cast<std::uint16_t>(x),
                    static_cast<std::uint16_t>(y));
                const auto base = level_.base_tiles[tile];
                const auto special_barrier =
                    base == 10 || base == 37 || base == 34 || base == 35;
                const auto water_above_next =
                    level_.environment_tiles[index(
                        static_cast<std::uint16_t>(x + direction),
                        static_cast<std::uint16_t>(y - 1))] != 0;
                return special_barrier ||
                    (water_above_next && !water_base_precedes_barrier(base));
            };
            while (crosses_supported_barrier()) {
                x += direction;
            }
            if (!in_bounds(x, y)) {
                return finish(total);
            }

            int offset = 0;
            while (in_bounds(x + offset, y) &&
                   can_flow_into(index(
                       static_cast<std::uint16_t>(x + offset),
                       static_cast<std::uint16_t>(y)))) {
                if (pool_id == 0) {
                    pool_id = allocate_flow();
                    if (pool_id == 0) {
                        return total;
                    }
                    auto& pool = water_flows_[pool_id];
                    pool.mode = 5;
                    pool.x = static_cast<std::uint16_t>(x);
                    pool.y = static_cast<std::uint16_t>(y);
                    pool.segment = 2;
                    pool.direction = -1;
                    pool.pool_right_x = static_cast<std::uint16_t>(x);
                    pool.pool_y = static_cast<std::uint16_t>(y);
                    pool.fill_segment = 2;
                    // method_398() calls method_395(..., sourceSlot=0), then
                    // changes the new pool to mode 5. Its accumulated width
                    // is written to field 7..13 when the scan completes.
                    pool.source_slot = 0;
                    water_flow_directions_[pool_id] = -1;
                    auto initial = water_segment_state(
                        level_.environment_tiles[index(pool.x, pool.y)], 2);
                    initial.flow_id = pool_id;
                    initial.visual_state = 8;
                    // i.java:16719-16743 writes flow-id then visual=8;
                    // neither writer touches the phase bits.
                    set_segment(index(pool.x, pool.y), 2, initial);
                }
                const auto tile = index(
                    static_cast<std::uint16_t>(x + offset),
                    static_cast<std::uint16_t>(y));
                auto state = water_segment_state(
                    level_.environment_tiles[tile], 2);
                state.flow_id = pool_id;
                // Main source i.java:16577 calls the six-argument writer,
                // whose i.java:15890-15897 bit update replaces only the
                // segment-2 flow-id field. Preserve visual and phase bits.
                set_segment(tile, 2, state);
                offset += direction;
            }

            const auto width = std::abs(offset);
            if (width == 0) {
                return finish(total);
            }
            total += width;
            ++y;
            while (in_bounds(x, y) &&
                   level_.environment_tiles[index(
                       static_cast<std::uint16_t>(x),
                       static_cast<std::uint16_t>(y))] == 0) {
                x += direction;
                if (crossed >= width || !in_bounds(x, y)) {
                    return finish(total);
                }
                ++crossed;
            }
            if (!in_bounds(x, y)) {
                return finish(total);
            }
        }
        return finish(total);
    };

    // Dispatcher mode 5 is i.u_void_int_int()/cGame.method_399(). It turns
    // the settled pool volume next to a newly empty tile into a temporary
    // source and emits the mode-6 head that enters that opening.
    const auto start_water_reflow = [&]() -> bool {
        const auto touch_x = static_cast<int>(water_controller_.touch_x);
        const auto touch_y = static_cast<int>(water_controller_.touch_y);
        const auto detected_direction = water_controller_.touch_direction;
        const auto neighbor_x = detected_direction == 2
            ? touch_x
            : touch_x + detected_direction;
        const auto neighbor_y = detected_direction == 2
            ? touch_y - 1
            : touch_y;
        if (!in_bounds(neighbor_x, neighbor_y)) {
            water_controller_.dispatcher_mode = 3;
            water_controller_.touch_direction = 0;
            return false;
        }

        const auto neighbor = index(
            static_cast<std::uint16_t>(neighbor_x),
            static_cast<std::uint16_t>(neighbor_y));
        const auto settled = water_segment_state(
            level_.environment_tiles[neighbor], 2);
        const auto old_flow_id = settled.flow_id;
        if (old_flow_id == 0 || old_flow_id >= water_flows_.size()) {
            water_controller_.dispatcher_mode = 3;
            water_controller_.touch_direction = 0;
            return false;
        }

        auto& old_flow = water_flows_[old_flow_id];
        old_flow.active = true;
        old_flow.fill_phase = 0;
        const auto existing_volume = static_cast<int>(old_flow.volume_filled);

        int source_x = touch_x;
        int source_y = touch_y - 1;
        int target_y = touch_y;
        int moved_volume = 0;
        std::uint8_t source_direction = 0;
        std::int8_t old_direction = 0;
        if (detected_direction != 2) {
            // method-399 encodes field_483 (-1/+1) as packed field45 (1/2),
            // and method-390 decodes that value to the signed runtime
            // direction. The old pool therefore drains toward the opening.
            old_direction = static_cast<std::int8_t>(-detected_direction);
            source_x = touch_x + detected_direction;
            source_y = touch_y;
            target_y = touch_y + 1;
            moved_volume = transfer_lower_reflow_water(
                source_x, target_y, detected_direction);
            source_direction = detected_direction < 0 ? 1u : 2u;
        }
        old_flow.direction = old_direction;
        water_flow_directions_[old_flow_id] = old_direction;

        const auto source_slot = allocate_source();
        if (source_slot >= water_sources_.size()) {
            water_controller_.dispatcher_mode = 3;
            water_controller_.touch_direction = 0;
            return false;
        }
        const auto amount = static_cast<std::uint8_t>(std::clamp(
            existing_volume - moved_volume, 0, 127));
        water_sources_[source_slot] = WaterSourceState{
            2,
            source_direction,
            amount,
            amount,
            static_cast<std::uint16_t>(source_x),
            static_cast<std::uint16_t>(source_y)};

        const auto flow_id = allocate_flow();
        if (flow_id == 0 || !in_bounds(touch_x, touch_y)) {
            water_sources_[source_slot] = WaterSourceState{};
            water_controller_.dispatcher_mode = 3;
            water_controller_.touch_direction = 0;
            return false;
        }

        std::uint8_t segment = 0;
        std::uint8_t visual_state = 3;
        std::int8_t flow_direction = 0;
        if (detected_direction < 0) {
            segment = 2;
            visual_state = 11;
            flow_direction = 1;
        } else if (detected_direction == 1) {
            segment = 2;
            visual_state = 14;
            flow_direction = -1;
        }
        auto& flow = water_flows_[flow_id];
        flow.active = true;
        flow.mode = 6;
        flow.x = static_cast<std::uint16_t>(touch_x);
        flow.y = static_cast<std::uint16_t>(touch_y);
        flow.segment = segment;
        flow.direction = flow_direction;
        flow.source_slot = source_slot;
        flow.volume_capacity = amount;
        water_flow_directions_[flow_id] = flow_direction;
        set_segment(
            index(flow.x, flow.y),
            segment,
            WaterSegmentState{flow_id, visual_state, 0});

        water_controller_.pool_tick = 0;
        water_controller_.reflow_flow = old_flow_id;
        water_controller_.pool_target_y = static_cast<std::int16_t>(target_y);
        water_controller_.fill_tick = -1;
        water_controller_.dispatcher_mode = 1;
        water_controller_.touch_direction = 0;
        if (detected_direction == 2) {
            // method_399() clears field_481/field_482 for a vertical opening;
            // method_384() must not reuse that cell as a lateral span bound.
            water_controller_.touch_x = -1;
            water_controller_.touch_y = -1;
        }
        return true;
    };

    // Once the mode-6 stream begins filling below, method_384() drains the
    // old pool at the same width cadence. Every cleared surface segment is
    // moved one segment downward until the vacated obstacle row is reached.
    const auto step_water_reflow = [&]() -> bool {
        const auto flow_id = water_controller_.reflow_flow;
        if (flow_id == 0 || flow_id >= water_flows_.size()) {
            water_controller_.pool_tick = -1;
            return false;
        }
        auto& flow = water_flows_[flow_id];
        if (!flow.active || flow.pool_y >= level_.height) {
            water_controller_.pool_tick = -1;
            return false;
        }

        if (flow.fill_phase == 0) {
            flow.fill_phase = 1;
            auto right = static_cast<int>(flow.pool_right_x);
            const auto row = static_cast<int>(flow.pool_y);
            const auto old_width = static_cast<int>(flow.run_width);
            const auto flowable_at = [&](int x) {
                return in_bounds(x, row) && can_flow_into(index(
                    static_cast<std::uint16_t>(x),
                    static_cast<std::uint16_t>(row)));
            };

            if (flow.direction != 0) {
                if (flow.direction < 0) {
                    // raw field45=2 is decoded to runtime direction -1;
                    // method-384 uses the >= touch bound for that encoding.
                    while (right >= water_controller_.touch_x &&
                           flowable_at(right + 1)) {
                        ++right;
                    }
                } else {
                    while (right <= water_controller_.touch_x &&
                           flowable_at(right + 1)) {
                        ++right;
                    }
                }
            } else if (flowable_at(right + 1)) {
                while (flowable_at(right + 1)) {
                    ++right;
                }
            } else {
                auto scanned = 0;
                while (scanned < old_width) {
                    ++scanned;
                    if (flowable_at(right)) {
                        scanned = old_width;
                    } else {
                        --right;
                    }
                }
            }

            if (water_controller_.touch_direction != 2 &&
                right <= water_controller_.touch_x) {
                while (flowable_at(right + 1)) {
                    ++right;
                }
            }
            flow.pool_right_x = static_cast<std::uint16_t>(
                std::clamp(right, 0, static_cast<int>(level_.width) - 1));
            std::uint8_t width = 1;
            while (width < 31 && flowable_at(right - width)) {
                ++width;
            }
            flow.run_width = width;
            // method_384() case 0 only records the recomputed right edge and
            // width. Segment draining starts when case 1 runs on the next tick.
            return true;
        }

        if (flow.pool_y == water_controller_.pool_target_y) {
            water_controller_.pool_tick = -1;
            water_controller_.fill_tick = -1;
            flow = WaterFlowState{};
            water_flow_directions_[flow_id] = 0;
            water_controller_.reflow_flow = 0;
            water_controller_.dispatcher_mode = 4;
            return true;
        }

        const auto width = static_cast<int>(flow.run_width);
        if (width <= 0 || water_controller_.pool_tick == 0 ||
            water_controller_.pool_tick % width != 0) {
            return false;
        }
        water_controller_.pool_tick = 0;
        const auto segment = flow.fill_segment;
        for (auto offset = 0; offset < width; ++offset) {
            const auto x = static_cast<int>(flow.pool_right_x) - offset;
            if (!in_bounds(x, flow.pool_y)) {
                continue;
            }
            const auto tile = index(
                static_cast<std::uint16_t>(x), flow.pool_y);
            clear_segment(tile, segment);

            auto next_segment = static_cast<std::uint8_t>(segment + 1u);
            auto next_y = static_cast<int>(flow.pool_y);
            if (next_segment > 2) {
                next_segment = 0;
                ++next_y;
            }
            if (!in_bounds(x, next_y)) {
                continue;
            }
            const auto next_tile = index(
                static_cast<std::uint16_t>(x),
                static_cast<std::uint16_t>(next_y));
            auto next = water_segment_state(
                level_.environment_tiles[next_tile], next_segment);
            const auto keep_existing =
                (next_y == water_controller_.pool_target_y && segment == 2)
                    ? next.visual_state == 0 || next.visual_state == 3
                    : next.visual_state == 9 || next.visual_state == 12;
            if (!keep_existing) {
                next.visual_state = 7;
                set_segment(next_tile, next_segment, next);
            }
        }

        if (segment == 2) {
            flow.fill_phase = 0;
            flow.fill_segment = 0;
            ++flow.pool_y;
        } else {
            ++flow.fill_segment;
        }
        return true;
    };

    bool changed = false;
    bool queued_reflow_loaded = false;
    auto queued_reflow_it = water_reflow_queue_.end();
    bool retired_mode3_this_frame = false;

    // A failed mode-5 start can return the dispatcher to idle while leaving
    // a mode-3 record for the normal retirement scan. Retire that record here
    // before the idle early return; defer queue ownership for one frame so a
    // newly freed slot cannot be reused in the same dispatch.
    if (water_controller_.dispatcher_mode == 3) {
        for (std::uint8_t id = 1; id < water_flows_.size(); ++id) {
            auto& flow = water_flows_[id];
            if (!flow.active || flow.mode != 3) {
                continue;
            }
            clear_visual6_for_flow(id);
            flow = WaterFlowState{};
            water_flow_directions_[id] = 0;
            retired_mode3_this_frame = true;
            changed = true;
        }
    }

    // Java keeps one lVoid() touch coordinate, but the C++ object scan can
    // open several water blockers in one pass. Retain later openings until
    // the mode-1/2/4/5 controller lifecycle and mode-1/2/3/6/7 flow
    // ownership have released the shared controller. Mode 3 is retired by
    // the dispatcher scan below, so it must not be reused in this frame.
    const auto has_cleanup_or_pool_flow = std::any_of(
        water_flows_.begin(),
        water_flows_.end(),
        [](const WaterFlowState& flow) {
            return flow.active &&
                (flow.mode == 1 || flow.mode == 2 || flow.mode == 3 ||
                 flow.mode == 6 || flow.mode == 7);
        });
    const auto reflow_busy = water_controller_.dispatcher_mode == 5 ||
        water_controller_.dispatcher_mode == 4 ||
        water_controller_.dispatcher_mode == 1 ||
        water_controller_.reflow_flow != 0 ||
        water_controller_.pool_tick >= 0 ||
        has_cleanup_or_pool_flow;
    if (!water_reflow_queue_.empty() && !reflow_busy &&
        !retired_mode3_this_frame &&
        !water_controller_.activate_sources) {
        // The preceding reflow can move the neighbor that was selected when
        // the request was queued. Re-read the current water surface before
        // claiming the shared touch controller; requests with no source stay
        // pending instead of being consumed as an invalid mode-5 start.
        const auto detect_direction = [this](
            std::uint16_t x,
            std::uint16_t y) -> std::int8_t {
            if (x == 0 || y == 0 || x + 1 >= level_.width) {
                return 0;
            }
            const auto has_active_source = [this](
                std::uint16_t neighbor_x,
                std::uint16_t neighbor_y) {
                const auto neighbor = index(neighbor_x, neighbor_y);
                const auto source = water_segment_state(
                    level_.environment_tiles[neighbor], 2);
                return source.flow_id != 0 &&
                    source.flow_id < water_flows_.size() &&
                    water_flows_[source.flow_id].active;
            };
            if (level_.environment_tiles[index(
                    static_cast<std::uint16_t>(x - 1), y)] != 0 &&
                has_active_source(
                    static_cast<std::uint16_t>(x - 1), y)) {
                return -1;
            }
            if (level_.environment_tiles[index(
                    static_cast<std::uint16_t>(x + 1), y)] != 0 &&
                has_active_source(
                    static_cast<std::uint16_t>(x + 1), y)) {
                return 1;
            }
            if (level_.environment_tiles[index(
                    x, static_cast<std::uint16_t>(y - 1))] != 0 &&
                has_active_source(
                    x, static_cast<std::uint16_t>(y - 1))) {
                return 2;
            }
            return 0;
        };
        for (auto it = water_reflow_queue_.begin();
             it != water_reflow_queue_.end();
             ++it) {
            const auto direction = detect_direction(it->x, it->y);
            if (direction == 0) {
                continue;
            }
            it->direction = direction;
            queued_reflow_it = it;
            water_controller_.touch_x = static_cast<std::int16_t>(it->x);
            water_controller_.touch_y = static_cast<std::int16_t>(it->y);
            water_controller_.touch_direction = direction;
            water_controller_.dispatcher_mode = 5;
            queued_reflow_loaded = true;
            changed = true;
            break;
        }
    }

    // cGame.method_236() consumes field_474 before method_381() scans flow
    // slots. Only one registered source is converted from base 38 to a live
    // flow per activation pulse; method_393() then arms the dispatcher gate.
    const auto activate_next_source = [&]() {
        if (!water_controller_.activate_sources) {
            return;
        }
        water_controller_.activate_sources = false;
        if (water_controller_.source_cursor >= water_controller_.source_count) {
            water_controller_.source_cursor = 0;
            water_controller_.source_count = 0;
            return;
        }

        const auto source_slot = water_controller_.source_cursor++;
        if (source_slot >= water_sources_.size()) {
            return;
        }
        auto& source = water_sources_[source_slot];
        if (source.mode != 1 || source.x >= level_.width ||
            source.y >= level_.height) {
            return;
        }
        source.mode = 2;
        const auto source_tile = index(source.x, source.y);
        level_.base_tiles[source_tile] = kEmpty;
        if (source.y + 1 >= level_.height) {
            source.mode = 3;
            return;
        }
        const auto flow_id = allocate_flow();
        if (flow_id == 0) {
            source.mode = 3;
            return;
        }
        const auto below = index(
            source.x,
            static_cast<std::uint16_t>(source.y + 1));
        set_segment(below, 0, WaterSegmentState{flow_id, 0, 0});
        auto& flow = water_flows_[flow_id];
        flow.x = source.x;
        flow.y = static_cast<std::uint16_t>(source.y + 1);
        flow.segment = 0;
        flow.direction = 0;
        flow.source_slot = source_slot;
        flow.volume_capacity = source.remaining;
        water_flow_directions_[flow_id] = 0;
        water_controller_.dispatcher_mode = 1;
        changed = true;
    };

    // method_383() is entered through dispatcher mode 4 after a source is
    // exhausted. It clears the source record and emits a mode-7 flow that
    // walks the old trail back toward the last water surface. The next source
    // is not released until that cleanup flow reaches visual state 7.
    const auto start_source_cleanup = [&]() {
        for (std::uint8_t source_slot = 0;
             source_slot < water_sources_.size();
             ++source_slot) {
            auto& source = water_sources_[source_slot];
            if (source.mode != 3) {
                continue;
            }
            const auto source_x = source.x;
            const auto source_y = source.y;
            const auto source_direction = source.direction;
            source = WaterSourceState{};

            int start_x = static_cast<int>(source_x);
            int start_y = static_cast<int>(source_y);
            std::uint8_t start_segment = 0;
            std::int8_t direction = 0;
            if (source_direction == 0) {
                ++start_y;
            } else if (source_direction == 1) {
                ++start_x;
                start_segment = 2;
                direction = 1;
            } else if (source_direction == 2) {
                --start_x;
                start_segment = 2;
                direction = -1;
            }
            if (!in_bounds(start_x, start_y)) {
                continue;
            }
            const auto flow_id = allocate_flow();
            if (flow_id == 0) {
                continue;
            }
            // i.a(IIBBBB)B with visual=7 calls c(x,y,segment) before the
            // allocator writes the new mode-7 flow record. Keep that order
            // explicit even though the structured slot is not packed yet.
            const auto cleanup_tile = index(
                static_cast<std::uint16_t>(start_x),
                static_cast<std::uint16_t>(start_y));
            clear_segment(cleanup_tile, start_segment);
            auto& cleanup = water_flows_[flow_id];
            cleanup.active = true;
            cleanup.mode = 7;
            cleanup.x = static_cast<std::uint16_t>(start_x);
            cleanup.y = static_cast<std::uint16_t>(start_y);
            cleanup.segment = start_segment;
            cleanup.direction = direction;
            cleanup.source_slot = 0xff;
            water_flow_directions_[flow_id] = direction;
        }
        water_controller_.dispatcher_mode = 2;
    };

    activate_next_source();
    if (water_controller_.pool_tick >= 0 &&
        water_controller_.fill_tick >= 0) {
        ++water_controller_.pool_tick;
        changed = step_water_reflow() || changed;
    }
    if (water_controller_.dispatcher_mode == 5) {
        const auto started = start_water_reflow();
        if (started && queued_reflow_loaded) {
            water_reflow_queue_.erase(queued_reflow_it);
        }
        changed = started || changed;
        return changed;
    }
    if (water_controller_.dispatcher_mode == 1) {
        // method_381() case 1 is an intentional one-frame gate. The source
        // head written above remains segment 0 until the next tick.
        water_controller_.dispatcher_mode = 2;
        return changed;
    }
    if (water_controller_.dispatcher_mode == 4) {
        start_source_cleanup();
        return true;
    }
    // cGame.method_381() case 3/default is an idle dispatcher gate. The
    // preceding method_384() reflow block has already run when applicable,
    // but an idle mode must not advance any active flow slots.
    if (water_controller_.dispatcher_mode != 2) {
        return changed;
    }

    // DiamondRushSource/i.java:16067-16078 scans dispatcher slots 1..15.
    // High slots may not fit the packed 3-bit cell id, but their mode-3
    // records still have to be retired by the structured dispatcher.
    for (std::uint8_t id = 1; id < water_flows_.size(); ++id) {
        auto& flow = water_flows_[id];
        if (flow.active && flow.mode == 3) {
            clear_visual6_for_flow(id);
            flow = WaterFlowState{};
            water_flow_directions_[id] = 0;
            changed = true;
            continue;
        }
        if (!flow.active || flow.x >= level_.width || flow.y >= level_.height) {
            continue;
        }
        if (flow.mode == 2) {
            if (water_controller_.fill_tick >= 0) {
                ++water_controller_.fill_tick;
            }
            changed = step_pool_fill(id, flow) || changed;
            continue;
        }
        if (flow.mode != 1 && flow.mode != 6 && flow.mode != 7) {
            continue;
        }
        const auto tile = index(flow.x, flow.y);
        auto state = water_segment_state(level_.environment_tiles[tile], flow.segment);
        if (flow.mode == 7 && state.visual_state == 6) {
            // method_396() clears the previous mode-7 visual-6 head when the
            // cleanup flow has advanced past it. Rendering is side-effect
            // free here, so perform that deferred clear at the next update,
            // after the segment has remained drawable for one frame.
            clear_segment(tile, flow.segment);
            state = WaterSegmentState{};
            changed = true;
        }
        if (state.flow_id == 0 && flow.mode != 7) {
            state = WaterSegmentState{id, 0, 0};
            set_segment(tile, flow.segment, state);
            changed = true;
        }

        auto next_segment = static_cast<std::uint8_t>(flow.segment + 1u);
        auto next_y = flow.y;
        if (next_segment > 2) {
            next_segment = 0;
            ++next_y;
        }
        if (state.phase == 0 && next_y < level_.height) {
            const auto next_tile = index(flow.x, next_y);
            const auto next_state = water_segment_state(
                level_.environment_tiles[next_tile], next_segment);
            if (next_state.visual_state == 7 &&
                next_state.flow_id > 0 &&
                next_state.flow_id < water_flows_.size() &&
                next_state.flow_id != id) {
                if (flow.mode == 7) {
                    // method_390() sees the next water surface while walking
                    // a mode-7 cleanup trail: remove this cleanup slot and
                    // arm the source dispatcher for the following frame.
                    flow = WaterFlowState{};
                    water_flow_directions_[id] = 0;
                    water_controller_.dispatcher_mode = 3;
                    water_controller_.activate_sources = true;
                    changed = true;
                    continue;
                }
                auto& pool = water_flows_[next_state.flow_id];
                const auto source_slot = flow.source_slot;
                pool.active = true;
                pool.mode = 2;
                pool.pool_right_x = flow.x;
                pool.pool_y = next_y;
                pool.fill_segment = next_segment == 0
                    ? std::uint8_t{2}
                    : static_cast<std::uint8_t>(next_segment - 1u);
                pool.fill_phase = 0;
                pool.run_width = 0;
                pool.partial_segment = 0;
                pool.source_slot = source_slot;
                pool.overflow = false;
                if (source_slot < water_sources_.size()) {
                    water_sources_[source_slot].mode = 2;
                }
                water_controller_.filled_rows = 1;
                water_controller_.partial_segment = 0;
                water_controller_.fill_tick = 0;
                water_controller_.active_pool_flow = next_state.flow_id;
                flow = WaterFlowState{};
                water_flow_directions_[id] = 0;
                changed = true;
                continue;
            }
        }

        const auto advance_head = [&](std::size_t target,
                                      std::uint8_t target_segment,
                                      std::int8_t direction) {
            if (flow.mode == 7) {
                // method_392(..., var5=true) retains the old flow id/phase and
                // writes visual 6 into the next segment. Java's renderer
                // clears that transient head after drawing it; the next
                // update handles that deferred clear above.
                auto cleanup_head = water_segment_state(
                    level_.environment_tiles[target], target_segment);
                cleanup_head.visual_state = 6;
                set_segment(target, target_segment, cleanup_head);
            } else {
                auto trail = state;
                // method_392() writes visual 3 only for a plain state-0
                // falling head. A lateral state 4/5 that turns downward is
                // retained so it becomes the 8/10 transition composition
                // once this flow is no longer current at the old segment.
                if (trail.visual_state == 0) {
                    trail.visual_state = 3;
                }
                set_segment(tile, flow.segment, trail);
                auto next_head = water_segment_state(
                    level_.environment_tiles[target], target_segment);
                next_head.flow_id = id;
                next_head.visual_state = 0;
                set_segment(
                    target,
                    target_segment,
                    next_head);
            }
            flow.x = static_cast<std::uint16_t>(target % level_.width);
            flow.y = static_cast<std::uint16_t>(target / level_.width);
            flow.segment = target_segment;
            flow.direction = direction;
            water_flow_directions_[id] = direction;
            changed = true;
        };

        const auto advance_horizontal_phase = [&](std::size_t target,
                                                   std::uint8_t segment,
                                                   std::uint8_t old_phase) {
            auto target_state = water_segment_state(
                level_.environment_tiles[target], segment);
            target_state.phase = static_cast<std::uint8_t>(old_phase + 1u);
            if (target_state.phase > 2) {
                target_state.phase = 0;
            }
            set_segment(target, segment, target_state);
            changed = true;
        };

        if (flow.direction != 0 &&
            (flow.segment != 2 || state.phase != 0)) {
            advance_horizontal_phase(tile, flow.segment, state.phase);
            continue;
        }

        bool moved = false;
        if (flow.segment < 2) {
            advance_head(tile, static_cast<std::uint8_t>(flow.segment + 1), 0);
            moved = true;
        } else if (flow.segment == 2 && flow.y + 1 < level_.height) {
            const auto below = index(flow.x, static_cast<std::uint16_t>(flow.y + 1));
            if (can_flow_into(below)) {
                advance_head(below, 0, 0);
                moved = true;
            }
        }
        if (moved) {
            continue;
        }

        const auto origin_x = flow.x;
        const auto origin_y = flow.y;
        const auto source_slot = flow.source_slot;
        const auto horizontal_state = [&](int target_x, int dx) {
            const auto below_y = static_cast<int>(origin_y) + 1;
            const auto below_open = in_bounds(target_x, below_y) &&
                water_base_precedes_barrier(level_.base_tiles[index(
                    static_cast<std::uint16_t>(target_x),
                    static_cast<std::uint16_t>(below_y))]);
            // method_386() advances x before its second visual-state test:
            // both i.java and cGame.java then inspect x + direction. Keep
            // that ahead-tile gate separate from try_lateral()'s opening
            // predicate, which only validates the new head itself.
            auto ahead_open = true;
            const auto ahead_x = target_x + dx;
            if (in_bounds(ahead_x, origin_y)) {
                const auto ahead_base = level_.base_tiles[index(
                    static_cast<std::uint16_t>(ahead_x),
                    static_cast<std::uint16_t>(origin_y))];
                // method_386() only excludes the four special barriers here;
                // it does not repeat the target-cell flowability predicate.
                ahead_open = ahead_base != 10 && ahead_base != 37 &&
                    ahead_base != 34 && ahead_base != 35;
            }
            if (below_open && ahead_open) {
                return static_cast<std::uint8_t>(dx > 0 ? 9 : 12);
            }
            if (flow.mode == 6 &&
                water_controller_.touch_x == target_x &&
                water_controller_.touch_y == origin_y) {
                return static_cast<std::uint8_t>(dx > 0 ? 11 : 14);
            }
            return static_cast<std::uint8_t>(dx > 0 ? 4 : 5);
        };
        const auto try_lateral = [&](int dx) {
            const auto target_x = static_cast<int>(origin_x) + dx;
            if (!in_bounds(target_x, origin_y)) {
                return false;
            }
            const auto target = index(
                static_cast<std::uint16_t>(target_x), origin_y);
            if (water_lateral_result(
                    level_.base_tiles[target],
                    static_cast<std::int8_t>(dx)) == -2) {
                return false;
            }
            flow.x = static_cast<std::uint16_t>(target_x);
            flow.direction = static_cast<std::int8_t>(dx);
            water_flow_directions_[id] = flow.direction;
            if (flow.mode == 7) {
                set_segment(target, flow.segment, WaterSegmentState{});
            } else {
                auto target_state = water_segment_state(
                    level_.environment_tiles[target], flow.segment);
                target_state.flow_id = id;
                target_state.visual_state = horizontal_state(target_x, dx);
                set_segment(target, flow.segment, target_state);
            }
            advance_horizontal_phase(target, flow.segment, state.phase);
            return true;
        };

        bool branched = false;
        if (flow.direction == 0) {
            if (flow.mode == 7) {
                clear_segment(tile, flow.segment);
            } else {
                auto trail = state;
                trail.visual_state = 15;
                set_segment(tile, flow.segment, trail);
            }
            if (try_lateral(1)) {
                const auto left_x = static_cast<int>(origin_x) - 1;
                if (in_bounds(left_x, origin_y)) {
                    const auto left = index(
                        static_cast<std::uint16_t>(left_x), origin_y);
                    if (can_flow_into(left)) {
                        const auto branch_id = allocate_flow();
                        if (branch_id != 0) {
                            auto& branch = water_flows_[branch_id];
                            branch.x = static_cast<std::uint16_t>(left_x);
                            branch.y = origin_y;
                            branch.segment = 2;
                            branch.direction = -1;
                            branch.source_slot = source_slot;
                            if (flow.mode == 7) {
                                branch.mode = 7;
                                clear_segment(left, 2);
                            } else {
                                set_segment(left, 2, WaterSegmentState{
                                    branch_id,
                                    5,
                                    0});
                            }
                            water_flow_directions_[branch_id] = -1;
                            changed = true;
                        }
                    }
                }
                branched = true;
            } else {
                branched = try_lateral(-1);
            }
        } else {
            branched = try_lateral(flow.direction);
        }
        if (!branched) {
            flow.x = origin_x;
            flow.y = origin_y;
            const auto support = origin_y + 1 < level_.height
                ? index(origin_x, static_cast<std::uint16_t>(origin_y + 1))
                : level_.tile_count();
            const auto capacity = support < level_.state_tiles.size()
                ? water_pool_capacity(level_.state_tiles[support])
                : std::uint8_t{0};
            if (support < level_.state_tiles.size() &&
                water_state_supports_pool(level_.state_tiles[support]) &&
                basin_is_sealed(flow)) {
                begin_pool_fill(id, flow, capacity);
            } else {
                flow.mode = 3;
            }
            changed = true;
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
                // cGame.method_318() uses the state64 damage path.
                static_cast<void>(apply_burn_damage(1));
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
                    // method_314 treats packed water as a collision even
                    // when the base layer is empty. The icicle shatters at
                    // the surface instead of transferring into the water.
                    if (target != kEmpty ||
                        level_.environment_tiles[below] != 0) {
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
                // i.aV() calls kVoid(x,y) on the end frame before returning;
                // wake the complete 3x3 neighborhood even though the source
                // mine layer has already been cleared.
                wake_object_physics_near(x, y);
                changed = true;
                continue;
            }

            if (elapsed == 1) {
                pending_events_.push_back(GameplayEvent::Mine);
                // The source plays the mine sound and immediately calls
                // kVoid(x,y), which refreshes activity for all nine cells.
                wake_object_physics_near(x, y);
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
                            wake_object_physics_near(
                                static_cast<std::uint16_t>(target_x),
                                static_cast<std::uint16_t>(target_y));
                            break;
                        case 10:
                            // DiamondRushSource/i.java:13271 only falls
                            // through from player-layer 10 when xByte == 3.
                            // The source water dispatcher maps that idle value
                            // to structured dispatcher mode 3; active flow,
                            // pool, cleanup, and reflow modes leave the cell
                            // state untouched.
                            if (water_controller_.dispatcher_mode != 3) {
                                break;
                            }
                            [[fallthrough]];
                        case 30:
                        case 37:
                            level_.state_tiles[target] = 1;
                            wake_object_physics_near(
                                static_cast<std::uint16_t>(target_x),
                                static_cast<std::uint16_t>(target_y));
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
                            // cGame.method_317() calls method_61(1,64,0)
                            // for every cell in the mine blast.
                            static_cast<void>(apply_burn_damage(1));
                        }
                    }
                }
            }

            state = elapsed;
            object_motions_[tile].progress = 24;
            // aV() writes cByteArrArr[source] = 24 after every non-end
            // branch, overriding the source cell's 48 written by kVoid.
            object_activity_ticks_[tile] = kObjectActivityTicks;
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

            auto state = level_.state_tiles[bottom];
            const auto direction = (state & 7) == 4 ? 4u : 2u;
            // method_337 uses x - field_325[direction]: state 4 attacks the
            // tile to the left, state 2 attacks the tile to the right.
            const auto attack_dx = direction == 4 ? -1 : 1;
            const auto attack_x = static_cast<int>(x) + attack_dx;
            const bool player_in_attack_line =
                in_bounds(attack_x, y) &&
                player_x_ == static_cast<std::uint16_t>(attack_x) &&
                (player_y_ == y || player_y_ == y + 1);
            auto progress = object_motions_[bottom].progress;
            if (progress == 0 && player_in_attack_line &&
                player_motion_ticks_ <= 12) {
                progress = 36;
            } else if (progress > 0) {
                --progress;
                if (player_in_attack_line && progress <= 11) {
                    static_cast<void>(apply_damage(1));
                }
            }

            level_.state_tiles[top] = state;
            level_.state_tiles[bottom] = state;
            object_motions_[top] = ObjectMotionState{
                ObjectMotionPhase::Idle, progress, 0, 0};
            object_motions_[bottom] = ObjectMotionState{
                ObjectMotionPhase::Idle, progress, 0, 0};
            if (progress > 0) {
                object_activity_ticks_[top] = kObjectActivityTicks;
                object_activity_ticks_[bottom] = kObjectActivityTicks;
                changed = true;
            }
            if (enemy_hit_by_dynamic_hazard(x, y) ||
                enemy_hit_by_dynamic_hazard(x, static_cast<std::uint16_t>(y + 1))) {
                remove_enemy_with_effect(bottom);
                pending_events_.push_back(GameplayEvent::EnemyHurt);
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

bool GameplaySession::enemy_hit_by_dynamic_hazard(
    std::uint16_t x,
    std::uint16_t y) const noexcept {
    if (!in_bounds(x, y)) {
        return false;
    }

    const auto side_is_active_blade = [this, y](int side_x, bool right_side) {
        if (!in_bounds(side_x, y)) {
            return false;
        }
        const auto side = index(
            static_cast<std::uint16_t>(side_x), y);
        if (level_.base_tiles[side] != 14 ||
            object_motions_[side].progress > 0) {
            return false;
        }
        const auto state = level_.state_tiles[side];
        // cGame.method_343() only kills on the side toward which the blade
        // currently sweeps. Direction 3 is the vertical/downward pose.
        return (state & 7) != 3 && ((state & 8) != 0) == right_side;
    };
    return side_is_active_blade(static_cast<int>(x) + 1, true) ||
        side_is_active_blade(static_cast<int>(x) - 1, false);
}

bool GameplaySession::crush_falling_target(std::size_t tile) {
    switch (level_.base_tiles[tile]) {
    case 16: {
        const auto x = static_cast<std::uint16_t>(tile % level_.width);
        const auto y = static_cast<std::uint16_t>(tile / level_.width);
        std::array<std::size_t, 2> parts{tile, tile};
        if (y + 1 < level_.height &&
            level_.base_tiles[index(x, static_cast<std::uint16_t>(y + 1))] == 16) {
            parts[1] = index(x, static_cast<std::uint16_t>(y + 1));
        } else if (y > 0 &&
                   level_.base_tiles[index(x, static_cast<std::uint16_t>(y - 1))] == 16) {
            parts[1] = index(x, static_cast<std::uint16_t>(y - 1));
        }
        for (const auto part : parts) {
            level_.base_tiles[part] = kEmpty;
            level_.state_tiles[part] = -1;
            object_motions_[part] = {};
            object_activity_ticks_[part] = 0;
        }
        spawn_effect(
            GameplayEffectKind::EnemyDeath,
            x,
            y,
            0,
            kEnemyDeathEffectSteps);
        pending_events_.push_back(GameplayEvent::EnemyHurt);
        return true;
    }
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
    if (level_.base_tiles[tile] == 16) {
        const auto top = y > 0 && level_.base_tiles[index(x, y - 1)] == 16
            ? index(x, y - 1)
            : tile;
        const auto bottom = y + 1 < level_.height &&
                level_.base_tiles[index(x, y + 1)] == 16
            ? index(x, y + 1)
            : tile;
        for (const auto part : std::array<std::size_t, 2>{top, bottom}) {
            level_.base_tiles[part] = kEmpty;
            level_.state_tiles[part] = -1;
            object_motions_[part] = {};
            object_activity_ticks_[part] = 0;
        }
        spawn_effect(
            GameplayEffectKind::EnemyDeath,
            static_cast<std::uint16_t>(top % level_.width),
            static_cast<std::uint16_t>(top / level_.width),
            0,
            kEnemyDeathEffectSteps);
        advance_combat_gate();
        return;
    }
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
    std::uint8_t fall_chain,
    bool allow_player_occupied,
    bool allow_projectile_occupied) {
    if (source >= level_.tile_count() || destination >= level_.tile_count() ||
        source == destination || level_.base_tiles[source] == kEmpty) {
        return;
    }
    const auto destination_x = static_cast<std::uint16_t>(destination % level_.width);
    const auto destination_y = static_cast<std::uint16_t>(destination / level_.width);
    const auto source_x = static_cast<std::uint16_t>(source % level_.width);
    const auto source_y = static_cast<std::uint16_t>(source / level_.width);
    const auto replaces_projectile = allow_projectile_occupied &&
        level_.base_tiles[destination] == 21;
    if ((!allow_player_occupied &&
         destination_x == player_x_ && destination_y == player_y_) ||
        (level_.base_tiles[destination] != kEmpty &&
         !replaces_projectile)) {
        // cGame only commits a move after method_310/method_309 has observed
        // an empty destination. The one source exception is method_351's
        // explicit field_334 == 21 transfer branch above.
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
        phase == ObjectMotionPhase::PushedRight ||
        phase == ObjectMotionPhase::WindUp;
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
        case ObjectMotionPhase::WindUp:
            // method_351's water/target transfer adds one completed fall to
            // the packed state before writing direction 1 at the destination.
            moved_state = static_cast<std::int32_t>(
                static_cast<std::uint32_t>(moved_state) + 131072u);
            moved_state = (moved_state & ~7) | 1;
            break;
        case ObjectMotionPhase::PushedLeft:
            // cGame.method_286(): a horizontal push clears the old roll
            // marker and preparation bit, then records the direction used
            // by method_351 to advance the 0x38 angle at progress 12 and 0.
            moved_state = ((moved_state & ~0xe07) | 4 | 0x800);
            break;
        case ObjectMotionPhase::PushedRight:
            moved_state = ((moved_state & ~0xe07) | 2 | 0x400);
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
        if (phase == ObjectMotionPhase::FallDown) {
            // method_351 stores the completed-fall count in bits 17..21;
            // base-8 shattering and later support decisions read that raw
            // field rather than a separate C++ counter.
            const auto encoded_fall_chain = std::min(
                31, static_cast<int>(fall_chain));
            moved_state = (moved_state & ~0x3e0000) |
                (encoded_fall_chain << 17);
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
         phase == ObjectMotionPhase::RollDownRight ||
         phase == ObjectMotionPhase::WindUp)) {
        const auto vertical_delta = phase == ObjectMotionPhase::WindUp
            ? -1
            : destination_y < source_y ? -1 : 1;
        const auto extra_y =
            static_cast<int>(source_y) + 2 * vertical_delta;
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
    combat_gate_message_text_by_group_.fill(57);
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
                auto& message = combat_gate_message_text_by_group_[group];
                if (base != 36) {
                    message = combat_gate_enemy_message(level_);
                } else if (message == 57) {
                    message = 58;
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

    // field_233 stores the remaining interpolation vector from the committed
    // destination back toward the source tile. Therefore a rightward move
    // closes x - 1 and a leftward move closes x + 1 in method_319().
    // Vertical entry still attempts the current tile because only directionX
    // participates in the source call.
    int entrance_dx = 0;
    if (player_motion_direction_ == MoveDirection::Left) {
        entrance_dx = 1;
    } else if (player_motion_direction_ == MoveDirection::Right) {
        entrance_dx = -1;
    }
    const auto entrance_x = static_cast<int>(player_x_) + entrance_dx;
    if (in_bounds(entrance_x, player_y_)) {
        close_door(
            static_cast<std::uint16_t>(entrance_x),
            player_y_);
    }

    if (group_state < 0 || group_state > 255) {
        trigger = -1;
        return;
    }

    const auto group = static_cast<std::uint8_t>(group_state);
    active_combat_gate_ = group;
    combat_gate_message_text_ = combat_gate_message_text_by_group_[group];
    combat_gate_message_ticks_ = 0;
    // i.aO() calls t(1), then i.n(group) calls t(1) again.
    pending_events_.push_back(GameplayEvent::Riddle);
    pending_events_.push_back(GameplayEvent::Riddle);

    combat_gate_cutscene_target_x_ = -1;
    combat_gate_cutscene_target_y_ = -1;
    for (std::uint16_t y = 1; y + 1 < level_.height; ++y) {
        for (std::uint16_t x = 1; x + 1 < level_.width; ++x) {
            const auto marker = index(x, y);
            const auto marker_trigger = level_.trigger_tiles[marker];
            if ((marker_trigger & 0xff) != 17 ||
                (marker_trigger >> 8) != group) {
                continue;
            }

            int target_y = -1;
            if (level_.base_tiles[marker] == 18) {
                target_y = y;
            } else {
                const auto above_y = static_cast<std::uint16_t>(y - 1);
                const auto target_trigger = level_.trigger_tiles[index(x, above_y)];
                const auto code = static_cast<std::uint8_t>(target_trigger & 0xff);
                const auto phase = (target_trigger >> 8) & 0xf0;
                if ((code == kDoorTrigger && phase != 0) ||
                    code == 14 || code == 33) {
                    target_y = above_y;
                }
            }
            if (target_y >= 0) {
                // i.n(int) keeps the last matching marker in scan order.
                combat_gate_cutscene_target_x_ = static_cast<std::int16_t>(x);
                combat_gate_cutscene_target_y_ = static_cast<std::int16_t>(target_y);
            }
        }
    }

    combat_camera_focus_x_ = static_cast<std::int32_t>(player_x_) * kTileSize;
    combat_camera_focus_y_ = static_cast<std::int32_t>(player_y_) * kTileSize;
    combat_camera_target_x_ = combat_camera_focus_x_;
    combat_camera_target_y_ = combat_camera_focus_y_;
    combat_gate_cutscene_phase_ = 1;
    combat_gate_cutscene_delay_ = 0;
    if (combat_gate_cutscene_target_x_ >= 0 && combat_gate_cutscene_target_y_ >= 0) {
        combat_camera_target_x_ =
            static_cast<std::int32_t>(combat_gate_cutscene_target_x_) * kTileSize;
        combat_camera_target_y_ =
            static_cast<std::int32_t>(combat_gate_cutscene_target_y_) * kTileSize;
    }

    trigger = -1;
}

MoveResult GameplaySession::step_combat_gate_cutscene() {
    const auto move_toward = [](std::int32_t& value,
                                std::int32_t target,
                                std::int32_t speed) {
        if (value < target) {
            value = std::min(value + speed, target);
        } else if (value > target) {
            value = std::max(value - speed, target);
        }
    };

    switch (combat_gate_cutscene_phase_) {
    case 1:
        move_toward(combat_camera_focus_x_, combat_camera_target_x_, 8);
        move_toward(combat_camera_focus_y_, combat_camera_target_y_, 8);
        if (combat_camera_focus_x_ == combat_camera_target_x_ &&
            combat_camera_focus_y_ == combat_camera_target_y_) {
            combat_gate_cutscene_phase_ = 2;
            combat_gate_cutscene_delay_ = 40;
        }
        break;
    case 2:
        if (combat_gate_cutscene_delay_ > 0) {
            --combat_gate_cutscene_delay_;
        }
        if (combat_gate_cutscene_delay_ == 30 &&
            combat_gate_cutscene_target_x_ >= 0 &&
            combat_gate_cutscene_target_y_ >= 0) {
            close_door(
                static_cast<std::uint16_t>(combat_gate_cutscene_target_x_),
                static_cast<std::uint16_t>(combat_gate_cutscene_target_y_));
        }
        if (combat_gate_cutscene_delay_ == 0) {
            combat_gate_cutscene_phase_ = 3;
            combat_camera_target_x_ = static_cast<std::int32_t>(player_x_) * kTileSize;
            combat_camera_target_y_ = static_cast<std::int32_t>(player_y_) * kTileSize;
            combat_gate_message_ticks_ = 80;
        }
        break;
    case 3:
        move_toward(combat_camera_focus_x_, combat_camera_target_x_, 5);
        move_toward(combat_camera_focus_y_, combat_camera_target_y_, 5);
        if (combat_camera_focus_x_ == combat_camera_target_x_ &&
            combat_camera_focus_y_ == combat_camera_target_y_) {
            combat_gate_cutscene_phase_ = 4;
            combat_gate_cutscene_delay_ = 20;
        }
        break;
    case 4:
        if (combat_gate_cutscene_delay_ > 0) {
            --combat_gate_cutscene_delay_;
        }
        if (combat_gate_cutscene_delay_ == 0) {
            combat_gate_cutscene_phase_ = 0;
            combat_gate_cutscene_target_x_ = -1;
            combat_gate_cutscene_target_y_ = -1;
        }
        break;
    default:
        combat_gate_cutscene_phase_ = 0;
        break;
    }
    return MoveResult::Moved;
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

void GameplaySession::initialize_water() {
    if (level_.environment_tiles.size() != level_.tile_count()) {
        level_.environment_tiles.assign(level_.tile_count(), 0);
    }
    water_flows_.fill(WaterFlowState{});
    water_sources_.fill(WaterSourceState{});
    water_controller_ = WaterControllerState{};
    water_flow_directions_.fill(0);

    const auto allocate_source = [&]() -> std::uint8_t {
        for (std::uint8_t slot = 0; slot < water_sources_.size(); ++slot) {
            if (water_sources_[slot].mode == 0) {
                return slot;
            }
        }
        return static_cast<std::uint8_t>(water_sources_.size());
    };
    const auto allocate_flow = [&]() -> std::uint8_t {
        for (std::uint8_t id = 1; id < water_flows_.size() && id < 8; ++id) {
            if (!water_flows_[id].active) {
                water_flows_[id] = WaterFlowState{};
                water_flows_[id].active = true;
                water_flows_[id].mode = 1;
                return id;
            }
        }
        return 0;
    };

    // Java's method_370()/bC_void() only registers sources. It scans x first
    // and y second, preserving the source cursor order used by method_236().
    // method_400()/method_393() are deliberately deferred until the first
    // gameplay dispatcher tick; a base-38 cell remains visible in the loaded
    // level until that source is actually activated.
    for (std::uint16_t x = 0; x < level_.width; ++x) {
        for (std::uint16_t y = 0; y < level_.height; ++y) {
            const auto tile = index(x, y);
            if (level_.base_tiles[tile] != 38) {
                continue;
            }
            level_.trigger_tiles[tile] = 27;
            level_.environment_tiles[tile] = 0;
            const auto source_slot = allocate_source();
            if (source_slot >= water_sources_.size()) {
                continue;
            }
            const auto raw_amount = level_.state_tiles[tile];
            const auto amount = static_cast<std::uint8_t>(std::clamp(
                raw_amount, 0, 127));
            water_sources_[source_slot] = WaterSourceState{
                1, 0, amount, amount, x, y};
            ++water_controller_.source_count;
        }
    }
    // method_371() initializes field_474=true while the dispatcher itself is
    // idle (mode 3). The first call to step_water() consumes that flag, starts
    // only source_cursor, and then performs the mode-1 -> mode-2 gate.
    water_controller_.dispatcher_mode = 3;
    water_controller_.activate_sources = water_controller_.source_count > 0;

    // Preserve synthetic/progressed water supplied by a save or a probe. The
    // old port encoded it as kind 7/8 in bits 3..6; normalize that one-cell
    // form into a real segment so renderer and physics use the same storage.
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            const auto legacy = static_cast<std::uint8_t>(
                (static_cast<std::uint32_t>(level_.environment_tiles[tile]) >> 3u) & 0x0fu);
            if (legacy != 7 && legacy != 8 ||
                water_segment_state(level_.environment_tiles[tile], 0).flow_id != 0) {
                continue;
            }
            const auto id = allocate_flow();
            if (id == 0) {
                break;
            }
            level_.environment_tiles[tile] = water_pack_segment(
                0,
                0,
                WaterSegmentState{id, legacy, 0});
            water_flows_[id].x = x;
            water_flows_[id].y = y;
            water_flows_[id].segment = 0;
            water_flows_[id].direction = 0;
            water_flows_[id].source_slot = 0xff;
            water_flows_[id].volume_capacity = 0;
            water_flow_directions_[id] = 0;
            if (legacy == 7) {
                water_flows_[id].active = false;
                water_flows_[id].mode = 7;
            }
        }
    }

    // Rebuild slot coordinates when a checkpoint/save already contains
    // field_500 segments. Source-created slots above already have a live
    // coordinate and are left untouched.
    for (std::uint16_t y = 0; y < level_.height; ++y) {
        for (std::uint16_t x = 0; x < level_.width; ++x) {
            const auto tile = index(x, y);
            for (std::uint8_t segment = 0; segment < 3; ++segment) {
                const auto state = water_segment_state(
                    level_.environment_tiles[tile], segment);
                if (state.flow_id == 0 || state.flow_id >= water_flows_.size() ||
                    water_flows_[state.flow_id].x != 0 ||
                    water_flows_[state.flow_id].y != 0 ||
                    water_flows_[state.flow_id].segment != 0 ||
                    water_flows_[state.flow_id].active) {
                    continue;
                }
                auto& flow = water_flows_[state.flow_id];
                flow.active = state.visual_state != 7;
                flow.mode = state.visual_state == 7 ? 7 : 1;
                flow.x = x;
                flow.y = y;
                flow.segment = segment;
                flow.direction = 0;
                flow.source_slot = 0xff;
                water_flow_directions_[state.flow_id] = 0;
            }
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
    checkpoint_diving_gear_ = diving_gear_;
    checkpoint_special_collectible_markers_ = special_collectible_markers_;
    checkpoint_processed_markers_ = processed_markers_;
    checkpoint_object_motions_ = object_motions_;
    checkpoint_object_activity_ticks_ = object_activity_ticks_;
    checkpoint_ice_beams_ = ice_beams_;
    checkpoint_water_flows_ = water_flows_;
    checkpoint_water_sources_ = water_sources_;
    checkpoint_water_controller_ = water_controller_;
    checkpoint_water_flow_directions_ = water_flow_directions_;
    checkpoint_water_reflow_queue_ = water_reflow_queue_;
    checkpoint_diamond_gate_tile_ = diamond_gate_tile_;
    checkpoint_diamond_gate_remaining_ = diamond_gate_remaining_;
    checkpoint_color_switch_progress_ = color_switch_progress_;
    checkpoint_color_switch_direction_ = color_switch_direction_;
    checkpoint_combat_gate_remaining_ = combat_gate_remaining_;
    checkpoint_active_combat_gate_ = active_combat_gate_;
    checkpoint_angkor_level5_stage_ = angkor_level5_stage_;
    checkpoint_angkor_level5_fire_line_ = angkor_level5_fire_line_;
    checkpoint_angkor_boss_ = angkor_boss_;
    if (emit_event) {
        pending_events_.push_back(GameplayEvent::Checkpoint);
    }
}

}  // namespace dr
