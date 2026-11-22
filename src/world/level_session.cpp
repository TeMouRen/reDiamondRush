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

GameplaySession::GameplaySession(
    WorldLevel level,
    bool play_door_transitions,
    std::uint8_t max_health,
    std::uint8_t tool_state,
    std::uint8_t player_lives,
    bool diving_gear,
    bool has_compass,
    std::vector<std::vector<std::uint8_t>> bavaria_animation_durations,
    std::vector<std::vector<std::int16_t>> bavaria_animation_y_offsets,
    std::vector<std::vector<std::uint8_t>> tibet_animation_durations,
    std::vector<std::vector<std::int16_t>> tibet_animation_y_offsets,
    std::vector<SpriteAnimation> angkor_animations)
    : level_(std::move(level)),
      max_health_(std::max<std::uint8_t>(1, max_health)),
      tool_state_(tool_state),
      diving_gear_(diving_gear),
      has_compass_(has_compass),
      lives_(player_lives),
      play_door_transitions_(play_door_transitions) {
    bavaria_animation_durations_ = std::move(bavaria_animation_durations);
    bavaria_animation_y_offsets_ = std::move(bavaria_animation_y_offsets);
    tibet_animation_durations_ = std::move(tibet_animation_durations);
    tibet_animation_y_offsets_ = std::move(tibet_animation_y_offsets);
    angkor_animations_ = std::move(angkor_animations);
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
    if (is_bavaria_boss()) {
        // The b1.f loading branch selects animation 10 before yVoid()'s
        // phase 13 is first processed. Checkpoint restore does not reload it.
        bavaria_boss_.animation = 10;
        reset_bavaria_boss();
    }
    if (is_tibet_boss()) {
        tibet_boss_.active = true;
        tibet_boss_.phase = -1;
        tibet_boss_.health = 5;
        tibet_boss_.anchor_x = 360;
        tibet_boss_.icicle_regen_deadline = 80;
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
    static_cast<void>(collect_reward(index(player_x_, player_y_), false));
    capture_checkpoint(false);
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
    begin_tick(now_ms);
    // i.UVoid()/cGame.method_266() precedes the hero update, including the
    // automatic entrance walk and hurt-status handling.
    if (is_bavaria_boss()) {
        static_cast<void>(step_bavaria_boss());
    }
    if (const auto status_result = step_status_phase()) {
        return *status_result;
    }
    return step_player_phase();
}

const WorldLevel& GameplaySession::level() const noexcept {
    return level_;
}

#ifdef _DEBUG
bool GameplaySession::debug_teleport_player(int x, int y) {
    if (!in_bounds(x, y) || dead_ || completed_ || health_ == 0 ||
        death_ticks_ > 0 || suicide_ticks_ > 0) {
        return false;
    }
    // Finish the hook at its current logical cell before changing the hero's
    // row: its chain cleanup is relative to the old hero position.
    if (action_kind_ == ActionKind::Hook) {
        if (hook_phase_ == HookPhase::Pulling &&
            in_bounds(hook_target_x_, hook_target_y_)) {
            const auto target = index(hook_target_x_, hook_target_y_);
            level_.state_tiles[target] = hook_target_original_state_;
            object_motions_[target] = {};
            if (level_.base_tiles[target] == 48) {
                const int companion_y = static_cast<int>(hook_target_y_) +
                    ((hook_target_original_state_ & 8) == 0 ? -1 : 1);
                if (in_bounds(hook_target_x_, companion_y)) {
                    object_motions_[index(hook_target_x_,
                        static_cast<std::uint16_t>(companion_y))] = {};
                }
            }
            wake_object_physics_near(hook_target_x_, hook_target_y_);
        }
        cancel_hook();
    }
    action_active_ = false;
    action_kind_ = ActionKind::None;
    action_hit_applied_ = false;
    action_ticks_ = 0;
    action_animation_ = 0;
    unlock_tile_.reset();
    if (chest_tile_ && !chest_reward_collected_ &&
        *chest_tile_ < level_.trigger_tiles.size()) {
        auto& trigger = level_.trigger_tiles[*chest_tile_];
        const auto code = trigger & 0xff;
        const auto animation_frame = trigger >> 8;
        if ((code == 14 || code == 33) &&
            animation_frame >= 1 && animation_frame <= 3) {
            // An interrupted search must remain available when revisited.
            trigger = code;
        }
    }
    chest_tile_.reset();
    chest_ticks_ = 0;
    chest_search_animation_ = 40;
    chest_search_started_ = false;
    chest_open_sound_played_ = false;
    chest_reward_collected_ = false;
    chest_displaying_reward_ = false;
    chest_reward_base_.reset();
    chest_reward_amount_ = 0;
    if (player_frozen_) {
        const auto old_tile = index(player_x_, player_y_);
        const auto appearance = static_cast<std::uint32_t>(level_.state_tiles[old_tile]) &
            kFrozenAppearanceMask;
        if (level_.base_tiles[old_tile] == 9 &&
            appearance == (static_cast<std::uint32_t>(kFrozenPlayerAppearance) << 22u)) {
            level_.base_tiles[old_tile] = kEmpty;
            level_.state_tiles[old_tile] = -1;
            object_motions_[old_tile] = {};
        }
    }
    player_x_ = static_cast<std::uint16_t>(x);
    player_y_ = static_cast<std::uint16_t>(y);
    tool_hint_ = ToolHint::None;
    prologue_player_hidden_ = false;
    player_motion_ticks_ = 0;
    player_motion_started_tick_.reset();
    player_turning_ = false;
    player_frozen_ = false;
    freeze_inputs_remaining_ = 0;
    freeze_offset_x_ = 0;
    freeze_offset_y_ = 0;
    crush_ticks_ = 0;
    crush_timeout_ticks_ = kCrushTimeoutSteps;
    crush_pressure_active_ = false;
    player_animation_gated_this_step_ = false;
    enemy_attack_locked_this_step_ = false;
    push_attempted_ = false;
    reset_push_hold_counter();
    entering_ = false;
    exiting_ = false;
    entrance_steps_remaining_ = 0;
    transition_ticks_ = 0;
    // Keep tiles, rewards, checkpoints, world ticks and boss scripts intact.
    // Normal simulation handles the destination on its next tick.
    return true;
}
#endif

std::uint16_t GameplaySession::player_x() const noexcept {
    return player_x_;
}

std::uint16_t GameplaySession::player_y() const noexcept {
    return player_y_;
}

std::uint16_t GameplaySession::next_checkpoint_order() const noexcept {
    return next_checkpoint_order_;
}

bool GameplaySession::checkpoint_notice_active() const noexcept {
    return world_ticks_ < checkpoint_notice_until_;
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

bool GameplaySession::has_compass() const noexcept {
    return has_compass_;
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

int GameplaySession::player_collision_pixel_y() const noexcept {
    const int y = static_cast<int>(player_y_) * kTileSize;
    if (player_turning_) return y;
    if (player_motion_direction_ == MoveDirection::Up) return y + player_motion_ticks_;
    if (player_motion_direction_ == MoveDirection::Down) return y - player_motion_ticks_;
    return y;
}

bool GameplaySession::player_turning() const noexcept {
    return player_turning_;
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
    return pending_events_.take();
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
        angkor_level5_fire_line_,
        angkor_level5_pillar_animation_,
        angkor_level5_pillar_animation_tick_,
        angkor_level5_fire_animation_,
        angkor_level5_fire_animation_tick_,
        angkor_level5_flash_ticks_};
}

AngkorBossState GameplaySession::angkor_boss_state() const noexcept {
    return angkor_boss_;
}

BavariaBossState GameplaySession::bavaria_boss_state() const noexcept {
    return bavaria_boss_;
}

TibetBossState GameplaySession::tibet_boss_state() const noexcept {
    return tibet_boss_;
}

std::size_t GameplaySession::index(std::uint16_t x, std::uint16_t y) const noexcept {
    return static_cast<std::size_t>(x) + static_cast<std::size_t>(y) * level_.width;
}

bool GameplaySession::in_bounds(int x, int y) const noexcept {
    return x >= 0 && y >= 0 &&
        x < static_cast<int>(level_.width) &&
        y < static_cast<int>(level_.height);
}

}  // namespace dr
