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
    if (const auto status_result = step_status_phase()) {
        return *status_result;
    }
    return step_player_phase();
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

std::size_t GameplaySession::index(std::uint16_t x, std::uint16_t y) const noexcept {
    return static_cast<std::size_t>(x) + static_cast<std::size_t>(y) * level_.width;
}

bool GameplaySession::in_bounds(int x, int y) const noexcept {
    return x >= 0 && y >= 0 &&
        x < static_cast<int>(level_.width) &&
        y < static_cast<int>(level_.height);
}

}  // namespace dr
