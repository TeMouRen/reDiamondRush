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

void GameplaySession::restore_checkpoint() {
    tool_hint_ = ToolHint::None;
    restore_checkpoint_state();
    health_ = max_health_;
}

void GameplaySession::restore_checkpoint_state() {
    checkpoint_notice_until_ = 0;
    level_ = checkpoint_level_;
    story_active_ = false;
    pending_story_request_.reset();
    prologue_crossing_active_ = false;
    prologue_player_hidden_ = false;
    if (level_.world_index == 0 && level_.archive_level_index == 13) {
        const auto remove_story_marker = [this](int x, int y) {
            if (!in_bounds(x, y)) {
                return;
            }
            const auto tile = index(static_cast<std::uint16_t>(x),
                                    static_cast<std::uint16_t>(y));
            level_.trigger_tiles[tile] = -1;
            checkpoint_level_.trigger_tiles[tile] = -1;
        };
        if (prologue_first_death_story_) {
            pending_story_request_ = 15;
            prologue_first_death_story_ = false;
            remove_story_marker(37, 7);
            remove_story_marker(39, 5);
        } else if (prologue_second_death_story_) {
            pending_story_request_ = 17;
            prologue_second_death_story_ = false;
            remove_story_marker(46, 7);
            remove_story_marker(50, 7);
        }
    }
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
    if (is_bavaria_boss()) {
        // i.restoreCheckpoint() case 5 calls yVoid(), not a boss snapshot.
        reset_bavaria_boss();
        bavaria_boss_.shake_ticks = 0;
    } else if (is_tibet_boss()) {
        // Checkpoint restore for this encounter only restores the boss's HP.
        tibet_boss_.health = 5;
    }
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
    treasure_completion_kind_ = TreasureCompletionKind::None;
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
    used_secret_exit_ = false;
    entrance_steps_remaining_ = 0;
    transition_ticks_ = 0;
    completed_ = false;
    dead_ = false;
}

void GameplaySession::restore_checkpoint_with_effect() {
    restore_checkpoint_state();
    spawn_effect(
        GameplayEffectKind::Common,
        player_x_,
        player_y_,
        5,
        kPlayerVanishEffectSteps);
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
