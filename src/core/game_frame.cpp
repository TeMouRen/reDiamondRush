#include "core/runtime.hpp"

#include <algorithm>

#include "world/level_detail.hpp"

namespace dr {

void Runtime::publish_gameplay_frame() {
    if (!gameplay_) {
        return;
    }
    frame_.active_level = gameplay_->level();
    frame_.menu.player_x = gameplay_->player_x();
    frame_.menu.player_y = gameplay_->player_y();
    frame_.menu.next_checkpoint_order = gameplay_->next_checkpoint_order();
    frame_.menu.checkpoint_notice_active = gameplay_->checkpoint_notice_active();
    frame_.menu.collected = gameplay_->diamonds_collected();
    frame_.menu.level_collectibles = gameplay_->diamond_total();
    frame_.menu.special_collected = gameplay_->special_collectibles_collected();
    frame_.menu.special_total = gameplay_->special_collectible_total();
    frame_.menu.level_hits = gameplay_->level_hits();
    frame_.menu.level_retries = gameplay_->level_retries();
    frame_.menu.gameplay_tick = gameplay_->world_ticks();
    frame_.menu.color_switch_progress = gameplay_->color_switch_progress();
    frame_.menu.color_switch_direction = gameplay_->color_switch_direction();
    const auto angkor_level5 = gameplay_->angkor_level5_state();
    frame_.menu.angkor_level5_active = angkor_level5.active;
    frame_.menu.angkor_level5_stage = angkor_level5.trigger_stage;
    frame_.menu.angkor_level5_fire_line = angkor_level5.fire_line;
    frame_.menu.angkor_level5_pillar_animation = angkor_level5.pillar_animation;
    frame_.menu.angkor_level5_pillar_animation_tick =
        angkor_level5.pillar_animation_tick;
    frame_.menu.angkor_level5_fire_animation = angkor_level5.fire_animation;
    frame_.menu.angkor_level5_flash_ticks = angkor_level5.flash_ticks;
    frame_.menu.angkor_boss = gameplay_->angkor_boss_state();
    frame_.menu.bavaria_boss = gameplay_->bavaria_boss_state();
    frame_.menu.tibet_boss = gameplay_->tibet_boss_state();
    frame_.menu.player_health = gameplay_->health();
    frame_.menu.player_max_health = gameplay_->max_health();
    frame_.menu.player_lives = gameplay_->lives();
    frame_.menu.player_tool_state = gameplay_->tool_state();
    frame_.menu.gold_keys = gameplay_->gold_keys();
    frame_.menu.silver_keys = gameplay_->silver_keys();
    frame_.menu.player_invulnerability_ticks = gameplay_->invulnerability_ticks();
    frame_.menu.player_hurt_ticks = gameplay_->hurt_ticks();
    frame_.menu.player_burn_ticks = gameplay_->burn_ticks();
    frame_.menu.player_death_ticks = gameplay_->death_ticks();
    frame_.menu.player_suicide_ticks = gameplay_->suicide_ticks();
    frame_.menu.player_crush_ticks = gameplay_->crush_ticks();
    const auto player_turning = gameplay_->player_turning();
    frame_.menu.player_motion_ticks = player_turning
        ? 0
        : gameplay_->player_motion_ticks();
    frame_.menu.player_turn_ticks = player_turning
        ? gameplay_->player_motion_ticks()
        : 0;
    frame_.menu.player_motion_direction = gameplay_->player_motion_direction();
    frame_.menu.player_frozen = gameplay_->player_frozen();
    frame_.menu.freeze_inputs_remaining = gameplay_->freeze_inputs_remaining();
    frame_.menu.freeze_offset_x = gameplay_->freeze_offset_x();
    frame_.menu.freeze_offset_y = gameplay_->freeze_offset_y();
    frame_.menu.player_entering = gameplay_->entering();
    frame_.menu.player_exiting = gameplay_->exiting();
    frame_.menu.player_opening_chest = gameplay_->chest_opening();
    frame_.menu.player_searching_chest = gameplay_->chest_searching();
    frame_.menu.player_displaying_chest_reward = gameplay_->chest_displaying_reward();
    frame_.menu.chest_action_ticks = gameplay_->chest_action_ticks();
    frame_.menu.chest_search_animation = gameplay_->chest_search_animation();
    frame_.menu.chest_reward_base = gameplay_->chest_reward_base();
    frame_.menu.chest_reward_amount = gameplay_->chest_reward_amount();
    frame_.menu.player_actioning = gameplay_->actioning();
    frame_.menu.player_action_ticks = gameplay_->action_ticks();
    frame_.menu.player_action_direction = gameplay_->action_direction();
    frame_.menu.held_unlock_key = gameplay_->held_unlock_key();
    frame_.menu.combat_gate_cutscene_active =
        gameplay_->combat_gate_cutscene_active();
    frame_.menu.prologue_crossing_active = gameplay_->prologue_crossing_active() &&
        !gameplay_->has_story_request() && !story_.active();
    frame_.menu.prologue_player_hidden = gameplay_->prologue_player_hidden();
    frame_.menu.combat_camera_focus_x = gameplay_->combat_camera_focus_x();
    frame_.menu.combat_camera_focus_y = gameplay_->combat_camera_focus_y();
    frame_.menu.combat_gate_message_text = gameplay_->combat_gate_message_text();
    frame_.menu.combat_gate_message_ticks = gameplay_->combat_gate_message_ticks();
    frame_.object_motions = gameplay_->object_motions();
    frame_.gameplay_effects = gameplay_->effects();
    frame_.ice_beams = gameplay_->ice_beams();
    frame_.water_flows = gameplay_->water_flows();
    frame_.water_flow_directions = gameplay_->water_flow_directions();
    update_compass_target();
}

void Runtime::update_compass_target() {
    frame_.menu.has_compass = gameplay_->has_compass();
    frame_.menu.compass_dx = 0;
    frame_.menu.compass_dy = 0;
    if (!frame_.menu.has_compass) {
        return;
    }
    const auto& level = gameplay_->level();
    const auto point_at = [&](std::size_t tile) {
        const auto dx = static_cast<int>(tile % level.width) - frame_.menu.player_x;
        const auto dy = static_cast<int>(tile / level.width) - frame_.menu.player_y;
        frame_.menu.compass_dx = static_cast<std::int8_t>(
            std::clamp(dx, -127, 127));
        frame_.menu.compass_dy = static_cast<std::int8_t>(
            std::clamp(dy, -127, 127));
    };

    const auto& triggers = level.trigger_tiles;
    const auto next_checkpoint = (static_cast<int>(frame_.menu.next_checkpoint_order) << 8) | 4;
    const auto checkpoint = std::find(triggers.begin(), triggers.end(), next_checkpoint);
    if (checkpoint != triggers.end()) {
        point_at(static_cast<std::size_t>(checkpoint - triggers.begin()));
        return;
    }
    if (frame_.menu.story_prologue && frame_.menu.next_checkpoint_order >= 2) {
        // The tutorial has a scripted ending instead of a regular exit marker.
        frame_.menu.compass_dx = 2;
        frame_.menu.compass_dy = -1;
        return;
    }
    for (const auto exit_code : {detail::kExitTrigger, detail::kAutoWalkExitTrigger}) {
        const auto exit = std::find_if(triggers.begin(), triggers.end(), [exit_code](int trigger) {
            return (trigger & 0xff) == exit_code;
        });
        if (exit != triggers.end()) {
            point_at(static_cast<std::size_t>(exit - triggers.begin()));
            return;
        }
    }
}

} // namespace dr
