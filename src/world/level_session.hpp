#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "world/level_events.hpp"
#include "world/chest_rules.hpp"
#include "core/sprite_decoder.hpp"
#include "world/world_archive.hpp"
#include "world/water_state.hpp"

namespace dr {

enum class MoveDirection : std::uint8_t {
    Left,
    Right,
    Up,
    Down,
};

enum class MoveResult : std::uint8_t {
    Blocked,
    Moved,
    Pushed,
    Collected,
    Damaged,
    Restored,
    Completed,
    Died,
};

enum class ToolHint : std::uint8_t {
    None,
    Question,
    Hammer,
    Hook,
};

enum class ObjectMotionPhase : std::uint8_t {
    Idle,
    RollPrepLeft,
    RollPrepRight,
    FallDown,
    RollDownLeft,
    RollDownRight,
    PushedLeft,
    PushedRight,
    HookExtendLeft,
    HookExtendRight,
    PulledLeft,
    PulledRight,
    IceFall,
    WindUp,
};

struct ObjectMotionState final {
    ObjectMotionPhase phase = ObjectMotionPhase::Idle;
    std::uint8_t progress = 0;
    std::uint8_t fall_chain = 0;
    std::int8_t rotation_steps = 0;
};

enum class GameplayEffectKind : std::uint8_t {
    Common,
    TerrainBreak,
    EnemyDeath,
    ToolImpact,
};

struct GameplayEffectState final {
    GameplayEffectKind kind = GameplayEffectKind::Common;
    std::uint16_t x = 0;
    std::uint16_t y = 0;
    std::uint8_t animation = 0;
    std::uint8_t age = 0;
    std::uint8_t duration = 0;
};

struct IceBeamState final {
    std::int16_t left_x = -1;
    std::int16_t right_x = -1;
    std::int16_t row_y = -1;

    [[nodiscard]] constexpr bool active() const noexcept {
        return row_y >= 0 && left_x >= 0 && right_x >= left_x;
    }
};

struct WaterFlowState final {
    bool active = false;
    std::uint8_t mode = 0;
    std::uint8_t volume_capacity = 0;
    std::uint8_t volume_filled = 0;
    std::uint16_t pool_right_x = 0;
    std::uint16_t pool_y = 0;
    std::uint8_t fill_segment = 0;
    std::uint16_t x = 0;
    std::uint16_t y = 0;
    std::uint8_t segment = 0;
    std::int8_t direction = 0;
    std::uint8_t fill_phase = 0;
    std::uint8_t run_width = 0;
    std::uint8_t partial_segment = 0;
    std::uint8_t source_slot = 0;
    bool overflow = false;
};

struct WaterSourceState final {
    std::uint8_t mode = 0;
    std::uint8_t direction = 0;
    std::uint8_t remaining = 0;
    std::uint8_t initial = 0;
    std::uint16_t x = 0;
    std::uint16_t y = 0;
};

struct WaterControllerState final {
    std::uint8_t dispatcher_mode = 3;
    bool activate_sources = true;
    std::int32_t pool_tick = -1;
    std::uint16_t filled_rows = 0;
    std::uint8_t partial_segment = 0;
    std::int16_t touch_x = 0;
    std::int16_t touch_y = 0;
    std::int8_t touch_direction = 0;
    std::uint8_t active_pool_flow = 0;
    std::uint8_t reflow_flow = 0;
    std::uint8_t retained_pool_flow = 0;
    std::int16_t pool_target_y = 0;
    std::int32_t fill_tick = -1;
    std::uint8_t source_cursor = 0;
    std::uint8_t source_count = 0;
};

struct WaterReflowRequest final {
    std::uint16_t x = 0;
    std::uint16_t y = 0;
    std::int8_t direction = 0;
};

struct AngkorFlameState final {
    std::uint8_t animation_frame = 0;
    std::uint8_t reach = 0;
};

struct AngkorLevel5State final {
    static constexpr int fire_start_column = 7;
    static constexpr int fire_end_column = 17;
    static constexpr std::uint16_t initial_fire_rise = 816;

    bool active = false;
    std::uint16_t fire_line = initial_fire_rise;
    std::uint8_t pillar_animation = 0;
    std::uint16_t pillar_animation_tick = 0;
    std::uint8_t fire_animation = 2;
    std::uint16_t fire_animation_tick = 0;
    std::uint16_t flash_ticks = 0;
};

// cGame.field_180..183 and the b0.f sprite instance used by world 0 level 8.
// Keep this separate from ordinary map enemies: the original JAR dispatches
// this encounter through method_278() instead of the regular object scan.
struct AngkorBossState final {
    bool active = false;
    bool defeated = false;
    std::uint8_t phase = 0;
    // cGame.field_181 is signed: method_278() subtracts two in phase 9.
    std::int16_t phase_ticks = 0;
    std::uint8_t health = 3;
    std::uint8_t lane = 0;
    std::uint8_t animation = 0;
    std::uint16_t animation_tick = 0;
    std::uint16_t animation_frame = 0;
    std::uint8_t animation_time = 0;
    std::int16_t marker_y = -1;
    // cGame.field_132 drives the phase-10/11 attack animation separately
    // from field_181.
    std::uint8_t attack_ticks = 0;
    std::uint8_t damage_phase = 0;
    bool auxiliary_active = false;
    std::uint8_t auxiliary_animation = 0;
    std::uint16_t auxiliary_animation_tick = 0;
    std::int32_t anchor_x = 240;
    std::int32_t anchor_y = 1256;
    bool attack_locked = false;
    bool attack_active = false;
};

// i.java UVoid() case 5 / cGame.method_269(), backed by the b1.f animator.
struct BavariaBossState final {
    bool active = false;
    std::int8_t phase = 13;
    std::int16_t health = 4;
    std::int32_t phase_ticks = 0;
    std::int32_t anchor_x = 408;
    std::uint8_t animation = 0;
    std::uint16_t animation_frame = 0;
    std::uint16_t animation_time = 0;
    bool attack_pending = false;
    bool waking = false;
    std::int32_t attack_offset = 0;
    std::uint8_t shake_ticks = 0;
};

struct TibetBossState final {
    bool active = false;
    std::int16_t phase = -1;
    std::uint8_t health = 5;
    std::int32_t anchor_x = 360;
    std::uint8_t animation = 0;
    std::uint16_t animation_frame = 0;
    std::uint16_t animation_time = 0;
    std::int16_t phase_ticks = 0;
    std::uint8_t shake_ticks = 0;
    std::uint64_t attack_deadline = 0;
    std::uint64_t icicle_impact_tick = 0;
    std::uint64_t icicle_regen_deadline = 0;
};

[[nodiscard]] constexpr AngkorFlameState angkor_flame_state(
    std::uint64_t gameplay_tick) noexcept {
    constexpr std::uint64_t kIdleTicks = 20;
    constexpr std::uint64_t kActiveFrameTicks = 2;
    constexpr std::uint64_t kAnimationFrames = 36;
    constexpr std::uint64_t kCycleTicks =
        kIdleTicks + (kAnimationFrames - 1) * kActiveFrameTicks;

    const auto cycle_tick = gameplay_tick % kCycleTicks;
    const auto frame = cycle_tick < kIdleTicks
        ? 0u
        : static_cast<unsigned>(
              1u + (cycle_tick - kIdleTicks) / kActiveFrameTicks);
    const auto reach = frame == 0u ? 0u :
        frame <= 10u ? 1u : frame <= 20u ? 2u : 3u;
    return AngkorFlameState{
        static_cast<std::uint8_t>(frame),
        static_cast<std::uint8_t>(reach)};
}

struct RetractableSpikeState final {
    std::uint8_t extension_pixels = 0;
    std::uint8_t occupied_tiles = 1;
    std::int8_t direction_y = -1;
};

[[nodiscard]] constexpr RetractableSpikeState retractable_spike_state(
    std::uint64_t gameplay_tick,
    std::int32_t encoded_state) noexcept {
    const bool fast_cycle = (encoded_state & 8) != 0;
    const auto cycle_tick = static_cast<unsigned>(
        gameplay_tick % (fast_cycle ? 44u : 89u));
    unsigned extension = 0;
    if (fast_cycle) {
        if (cycle_tick < 7u) {
            extension = 0;
        } else if (cycle_tick < 22u) {
            extension = 48u * (cycle_tick - 7u) / 15u;
        } else if (cycle_tick < 30u) {
            extension = 48u;
        } else {
            extension = 48u - 48u * (cycle_tick - 30u) / 15u;
        }
    } else if (cycle_tick < 15u) {
        extension = 0;
    } else if (cycle_tick < 45u) {
        extension = 48u * (cycle_tick - 15u) / 30u;
    } else if (cycle_tick < 60u) {
        extension = 48u;
    } else {
        extension = 48u - 48u * (cycle_tick - 60u) / 30u;
    }
    const auto occupied_tiles = extension > 0
        ? (extension - 1u) / 24u + 2u
        : 1u;
    return RetractableSpikeState{
        static_cast<std::uint8_t>(extension),
        static_cast<std::uint8_t>(occupied_tiles),
        static_cast<std::int8_t>((encoded_state & 7) == 3 ? 1 : -1)};
}

[[nodiscard]] constexpr bool enemy_contact_damage_active(
    std::uint8_t base,
    std::int32_t state) noexcept {
    if (base == 19 || base == 43 || base == 49) {
        return (state & 0xf8) == 0;
    }
    if (base == 45) {
        return (state & 0xf) != 10;
    }
    return base == 46;
}

class GameplaySession final {
public:
    static constexpr std::uint8_t kMaxHealth = 4;
    // o.f animation 11 lasts 9+3+7+4+4+2+2 fixed frames. Target i.aB()
    // applies max-health damage when that animation reaches its end.
    static constexpr std::uint8_t kCrushGraceSteps = 31;
    static constexpr std::uint8_t kCrushTimeoutSteps = 40;
    static constexpr std::uint8_t kDamageInvulnerabilitySteps = 40;
    static constexpr std::uint8_t kHurtAnimationSteps = 8;
    static constexpr std::uint8_t kBurnAnimationSteps = 16;
    static constexpr std::uint8_t kDeathTransitionSteps = 80;
    static constexpr std::uint8_t kSuicideAnimationSteps = 42;
    static constexpr std::uint8_t kFreezeEscapeInputs = 5;

    explicit GameplaySession(
        WorldLevel level,
        bool play_door_transitions = false,
        std::uint8_t max_health = kMaxHealth,
        std::uint8_t tool_state = 0,
        std::uint8_t player_lives = 5,
        bool diving_gear = false,
        bool has_compass = false,
        std::vector<std::vector<std::uint8_t>> bavaria_animation_durations = {},
        std::vector<std::vector<std::int16_t>> bavaria_animation_y_offsets = {},
        std::vector<std::vector<std::uint8_t>> tibet_animation_durations = {},
        std::vector<std::vector<std::int16_t>> tibet_animation_y_offsets = {},
        std::vector<SpriteAnimation> angkor_animations = {});

    [[nodiscard]] MoveResult move(MoveDirection direction);
    [[nodiscard]] bool activate(MoveDirection direction = MoveDirection::Right);
    [[nodiscard]] MoveResult step();
    [[nodiscard]] MoveResult step(std::uint64_t now_ms);
    [[nodiscard]] bool suicide();
    void set_story_active(bool active) noexcept;
    [[nodiscard]] bool story_active() const noexcept;
    [[nodiscard]] bool has_story_request() const noexcept;
    [[nodiscard]] bool prologue_crossing_active() const noexcept;
    [[nodiscard]] bool prologue_player_hidden() const noexcept;
    [[nodiscard]] bool queue_story_request(int script_id) noexcept;
    [[nodiscard]] std::optional<int> take_story_request() noexcept;
    [[nodiscard]] bool scripted_set_base(int x, int y, int base);
    [[nodiscard]] bool scripted_set_state(int x, int y, std::int32_t state);
    [[nodiscard]] bool scripted_set_trigger(int x, int y, std::int32_t trigger);
    [[nodiscard]] MoveResult scripted_move(MoveDirection direction);
    void restore_checkpoint();
    void suicide_at_checkpoint();
#ifdef _DEBUG
    [[nodiscard]] bool debug_teleport_player(int x, int y);
#endif
    [[nodiscard]] const WorldLevel& level() const noexcept;
    [[nodiscard]] std::uint16_t player_x() const noexcept;
    [[nodiscard]] std::uint16_t player_y() const noexcept;
    [[nodiscard]] std::uint16_t next_checkpoint_order() const noexcept;
    [[nodiscard]] bool checkpoint_notice_active() const noexcept;
    [[nodiscard]] std::size_t diamonds_collected() const noexcept;
    [[nodiscard]] std::size_t diamond_total() const noexcept;
    [[nodiscard]] std::size_t special_collectibles_collected() const noexcept;
    [[nodiscard]] std::size_t special_collectible_total() const noexcept;
    [[nodiscard]] std::uint8_t lives() const noexcept;
    [[nodiscard]] unsigned level_hits() const noexcept { return level_hits_; }
    [[nodiscard]] unsigned level_retries() const noexcept { return level_retries_; }
    [[nodiscard]] std::uint8_t gold_keys() const noexcept;
    [[nodiscard]] std::uint8_t silver_keys() const noexcept;
    [[nodiscard]] const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
        special_collectible_markers() const noexcept;
    [[nodiscard]] const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
        processed_markers() const noexcept;
    [[nodiscard]] const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
        immediate_processed_markers() const noexcept;
    [[nodiscard]] const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
        immediate_saved_markers() const noexcept;
    [[nodiscard]] bool completed() const noexcept;
    [[nodiscard]] bool used_secret_exit() const noexcept { return used_secret_exit_; }
    [[nodiscard]] bool dead() const noexcept;
    [[nodiscard]] std::uint8_t health() const noexcept;
    [[nodiscard]] std::uint8_t max_health() const noexcept;
    [[nodiscard]] std::uint8_t tool_state() const noexcept;
    [[nodiscard]] ToolHint tool_hint() const noexcept { return tool_hint_; }
    [[nodiscard]] bool diving_gear() const noexcept;
    [[nodiscard]] bool has_compass() const noexcept;
    [[nodiscard]] std::uint8_t invulnerability_ticks() const noexcept;
    [[nodiscard]] std::uint8_t hurt_ticks() const noexcept;
    [[nodiscard]] std::uint8_t burn_ticks() const noexcept;
    [[nodiscard]] std::uint8_t death_ticks() const noexcept;
    [[nodiscard]] std::uint8_t suicide_ticks() const noexcept;
    [[nodiscard]] std::uint8_t crush_ticks() const noexcept;
    [[nodiscard]] std::uint8_t player_motion_ticks() const noexcept;
    [[nodiscard]] bool player_turning() const noexcept;
    [[nodiscard]] MoveDirection player_motion_direction() const noexcept;
    void begin_player_turn(MoveDirection direction);
    // Runtime submits input after this tick's world update, so the new
    // motion must be eligible to advance on the next logical step. Direct
    // GameplaySession callers retain the standalone move-then-step cadence.
    void mark_player_input_committed_after_world_step() noexcept;
    void reset_push_hold_counter() noexcept;
    [[nodiscard]] bool push_attempted() const noexcept;
    [[nodiscard]] const std::vector<ObjectMotionState>& object_motions() const noexcept;
    [[nodiscard]] std::uint8_t object_activity_ticks(
        std::uint16_t x,
        std::uint16_t y) const noexcept;
    [[nodiscard]] const std::vector<GameplayEffectState>& effects() const noexcept;
    [[nodiscard]] bool player_vanish_effect_active() const noexcept;
    [[nodiscard]] const std::vector<IceBeamState>& ice_beams() const noexcept;
    [[nodiscard]] const std::array<WaterFlowState, 16>& water_flows() const noexcept;
    [[nodiscard]] const std::array<std::int8_t, 16>&
        water_flow_directions() const noexcept;
    [[nodiscard]] bool player_frozen() const noexcept;
    [[nodiscard]] std::uint8_t freeze_inputs_remaining() const noexcept;
    [[nodiscard]] std::int8_t freeze_offset_x() const noexcept;
    [[nodiscard]] std::int8_t freeze_offset_y() const noexcept;
    [[nodiscard]] std::vector<GameplayEvent> take_events();
    [[nodiscard]] bool chest_opening() const noexcept;
    [[nodiscard]] bool chest_searching() const noexcept;
    [[nodiscard]] bool chest_displaying_reward() const noexcept;
    [[nodiscard]] bool celebrating_world_treasure() const noexcept {
        return treasure_completion_kind_ == TreasureCompletionKind::WorldTreasure;
    }
    [[nodiscard]] bool completing_boss_treasure_replay() const noexcept {
        return treasure_completion_kind_ == TreasureCompletionKind::BossChestReplay;
    }
    [[nodiscard]] bool has_treasure_completion() const noexcept {
        return treasure_completion_ticks_.has_value();
    }
    [[nodiscard]] std::uint8_t chest_action_ticks() const noexcept;
    [[nodiscard]] std::uint8_t chest_search_animation() const noexcept;
    [[nodiscard]] std::optional<std::uint8_t> chest_reward_base() const noexcept;
    [[nodiscard]] std::uint16_t chest_reward_amount() const noexcept;
    [[nodiscard]] bool entering() const noexcept;
    [[nodiscard]] bool exiting() const noexcept;
    [[nodiscard]] MoveDirection transition_direction() const noexcept;
    [[nodiscard]] bool actioning() const noexcept;
    [[nodiscard]] bool hooking() const noexcept;
    [[nodiscard]] std::uint8_t action_ticks() const noexcept;
    [[nodiscard]] std::uint8_t action_animation() const noexcept;
    [[nodiscard]] MoveDirection action_direction() const noexcept;
    [[nodiscard]] std::optional<std::uint8_t> held_unlock_key() const noexcept;
    [[nodiscard]] std::uint64_t world_ticks() const noexcept;
    [[nodiscard]] std::uint8_t color_switch_progress() const noexcept;
    [[nodiscard]] std::int8_t color_switch_direction() const noexcept;
    [[nodiscard]] bool combat_gate_cutscene_active() const noexcept;
    [[nodiscard]] std::int32_t combat_camera_focus_x() const noexcept;
    [[nodiscard]] std::int32_t combat_camera_focus_y() const noexcept;
    [[nodiscard]] std::uint8_t combat_gate_message_text() const noexcept;
    [[nodiscard]] std::uint8_t combat_gate_message_ticks() const noexcept;
    [[nodiscard]] AngkorLevel5State angkor_level5_state() const noexcept;
    [[nodiscard]] AngkorBossState angkor_boss_state() const noexcept;
    [[nodiscard]] BavariaBossState bavaria_boss_state() const noexcept;
    [[nodiscard]] TibetBossState tibet_boss_state() const noexcept;
    // Runtime calls once after this tick's input, before publishing the frame.
    void finish_boss_death_effect_frame();
private:
    // Tick orchestration is kept separate from the state and rules sections so
    // later J2ME parity work can replace one phase without changing callers.
    void begin_tick(std::uint64_t now_ms);
    [[nodiscard]] std::optional<MoveResult> step_status_phase();
    [[nodiscard]] MoveResult step_player_phase();
    void advance_player_motion_after_world_step();

    [[nodiscard]] std::size_t index(std::uint16_t x, std::uint16_t y) const noexcept;
    [[nodiscard]] bool in_bounds(int x, int y) const noexcept;
    [[nodiscard]] bool can_enter(int x, int y) const noexcept;
    [[nodiscard]] bool can_occupy_empty_tile(int x, int y) const noexcept;
    [[nodiscard]] bool can_rock_enter(int x, int y) const noexcept;
    [[nodiscard]] bool can_special_object_enter(int x, int y) const noexcept;
    [[nodiscard]] bool moving_object_overlaps_tile(
        int tile_x,
        int tile_y,
        int object_x,
        int object_y) const noexcept;
    [[nodiscard]] bool patroller_overlaps_player(
        int object_x,
        int object_y,
        std::int32_t object_state,
        std::uint8_t object_progress) const noexcept;

    [[nodiscard]] bool step_base47_followup_at(
        std::uint16_t x,
        std::uint16_t y);
    [[nodiscard]] bool step_wind_foregrounds(
        std::uint16_t min_x,
        std::uint16_t max_x,
        std::uint16_t min_y,
        std::uint16_t max_y);
    [[nodiscard]] bool is_closed_door(int x, int y) const noexcept;
    [[nodiscard]] bool try_unlock_adjacent_lock();
    [[nodiscard]] bool commit_unlock_action();
    void refresh_linked_doors(std::uint8_t lock_id);
    [[nodiscard]] bool step_linked_doors();
    void set_linked_lock_animation(std::uint8_t lock_id, bool active);
    void initialize_combat_gates();
    void activate_combat_gate(std::size_t tile);
    void set_combat_gate_targets(std::uint8_t group, bool open);
    void advance_combat_gate();
    [[nodiscard]] MoveResult step_combat_gate_cutscene();
    [[nodiscard]] bool try_push(int x, int y, int dx, int dy);
    [[nodiscard]] bool try_push_two_cell_ice_object(
        int x,
        int y,
        int dx,
        int dy);
    [[nodiscard]] MoveResult step_transition();
    [[nodiscard]] bool settle_world();
    [[nodiscard]] bool queue_story_trigger_at_player();
    [[nodiscard]] bool step_actor_phase(
        std::uint16_t min_x,
        std::uint16_t max_x,
        std::uint16_t min_y,
        std::uint16_t max_y);
    [[nodiscard]] bool is_angkor_level5() const noexcept;
    [[nodiscard]] bool step_angkor_level5();
    [[nodiscard]] bool is_angkor_boss() const noexcept;
    [[nodiscard]] bool is_angkor_rock_chute(int x, int y) const noexcept;
    [[nodiscard]] bool angkor_boss_hits_player() const noexcept;
    [[nodiscard]] bool step_angkor_boss();
    [[nodiscard]] bool is_bavaria_boss() const noexcept;
    void reset_bavaria_boss();
    [[nodiscard]] bool step_bavaria_boss();
    [[nodiscard]] bool is_tibet_boss() const noexcept;
    [[nodiscard]] bool step_tibet_boss();
    [[nodiscard]] bool has_living_boss() const noexcept;
    [[nodiscard]] int player_collision_pixel_y() const noexcept;
    [[nodiscard]] int angkor_head_top() const noexcept;
    void trigger_angkor_level5_line(std::size_t tile);
    void clear_connected_trigger_group(
        std::size_t tile,
        std::uint8_t trigger_code);
    [[nodiscard]] bool step_breakable_objects(
        std::uint16_t min_x,
        std::uint16_t max_x,
        std::uint16_t min_y,
        std::uint16_t max_y);
    [[nodiscard]] bool step_tibet_ice_traps();
    [[nodiscard]] bool step_falling_icicles();
    [[nodiscard]] bool step_mines();
    [[nodiscard]] bool step_sword_knights();
    [[nodiscard]] bool step_retractable_spikes();
    [[nodiscard]] bool step_pressure_switches();
    [[nodiscard]] bool step_color_switch();
    [[nodiscard]] bool step_ice_combat_objects(
        std::uint16_t min_x,
        std::uint16_t max_x,
        std::uint16_t min_y,
        std::uint16_t max_y);
    [[nodiscard]] bool step_ice_wasp_at(
        std::uint16_t x,
        std::uint16_t y);
    [[nodiscard]] bool step_ice_projectile_at(
        std::uint16_t x,
        std::uint16_t y);
    [[nodiscard]] bool step_base14_at(
        std::uint16_t x,
        std::uint16_t y);
    [[nodiscard]] bool step_ice_lasers();
    [[nodiscard]] bool step_ice_beams();
    [[nodiscard]] bool step_water();
    void begin_water_reflow_at(std::uint16_t x, std::uint16_t y);
    void begin_ice_projectile_impact(std::size_t tile);
    void initialize_ice_lasers();
    void reset_ice_beam_from_emitter(std::uint16_t x, std::uint16_t y);
    [[nodiscard]] static int frozen_appearance(std::uint8_t base) noexcept;
    [[nodiscard]] bool ice_beam_can_cross(std::size_t tile) const noexcept;
    [[nodiscard]] bool freeze_object(std::size_t tile);
    [[nodiscard]] bool freeze_player();
    void consume_freeze_input(std::optional<MoveDirection> direction);
    [[nodiscard]] bool frozen_object_touches_beam(std::uint16_t x, std::uint16_t y) const noexcept;
    [[nodiscard]] bool thaw_frozen_object(std::size_t tile);
    void remove_ice_laser_pair(std::size_t tile);
    void clear_color_switch_target(std::size_t tile);
    [[nodiscard]] bool move_patrolling_objects(
        std::uint16_t min_x,
        std::uint16_t max_x,
        std::uint16_t min_y,
        std::uint16_t max_y);
    [[nodiscard]] bool step_wall_crawler_at(
        std::uint16_t x,
        std::uint16_t y);
    [[nodiscard]] bool step_patroller_at(
        std::uint16_t x,
        std::uint16_t y,
        std::uint8_t base);
    [[nodiscard]] bool step_monkey_at(
        std::uint16_t x,
        std::uint16_t y);
    [[nodiscard]] std::uint8_t enemy_direction_toward(
        std::uint16_t x,
        std::uint16_t y,
        std::uint16_t target_x,
        std::uint16_t target_y,
        bool reject_blocked_vertical) const noexcept;
    [[nodiscard]] std::uint8_t player_animation_for_enemy_logic() const noexcept;
    [[nodiscard]] bool retractable_spike_occupies(
        int x,
        int y) const noexcept;
    [[nodiscard]] bool retractable_spike_blocks_player_entry(
        int x,
        int y) const noexcept;
    [[nodiscard]] bool dig_at_player();
    [[nodiscard]] bool collect_at_player();
    [[nodiscard]] bool collect_reward(std::size_t tile, bool from_chest);
    [[nodiscard]] bool queue_closed_chest_at_player();
    [[nodiscard]] bool step_chest();
    [[nodiscard]] bool step_action();
    [[nodiscard]] bool step_hook();
    [[nodiscard]] bool water_action_gate_open() const noexcept;
    [[nodiscard]] bool strike_tool_target();
    [[nodiscard]] bool begin_tool_action(MoveDirection facing);
    [[nodiscard]] bool can_select_hook_target(
        std::uint8_t base,
        std::int32_t state) const noexcept;
    [[nodiscard]] bool can_attach_hook_target(
        std::uint8_t base,
        std::int32_t state) const noexcept;
    [[nodiscard]] bool begin_hook(MoveDirection direction);
    [[nodiscard]] std::uint8_t hook_action_animation(bool pulling) const noexcept;
    void contact_hook_target(std::size_t target);
    void move_hook_target(int dx);
    void cancel_hook();
    void clear_hook_chain();
    [[nodiscard]] bool is_hook_target(std::size_t tile) const noexcept;
    [[nodiscard]] bool apply_damage(
        std::uint8_t amount,
        std::uint8_t knockback_direction = 0);
    [[nodiscard]] bool apply_burn_damage(std::uint8_t amount);
    [[nodiscard]] bool apply_flame_damage();
    [[nodiscard]] bool enemy_hit_by_dynamic_hazard(
        std::uint16_t x,
        std::uint16_t y) const noexcept;
    [[nodiscard]] MoveResult finish_player_death();
    void advance_effects();
    void spawn_effect(
        GameplayEffectKind kind,
        std::uint16_t x,
        std::uint16_t y,
        std::uint8_t animation,
        std::uint8_t duration);
    void collect_falling_diamond(std::size_t source);
    void reduce_diamond_gate(std::size_t amount);
    [[nodiscard]] bool is_pushable(std::uint8_t base) const noexcept;
    [[nodiscard]] bool is_falling(std::uint8_t base) const noexcept;
    [[nodiscard]] bool crush_falling_target(std::size_t tile);
    void remove_enemy_with_effect(std::size_t tile);
    [[nodiscard]] bool is_patroller(std::uint8_t base) const noexcept;
    void wake_object_physics_near(
        std::uint16_t center_x,
        std::uint16_t center_y);
    [[nodiscard]] bool strike_enemy(std::size_t tile);
    void move_object(
        std::size_t source,
        std::size_t destination,
        ObjectMotionPhase phase,
        std::uint8_t progress,
        std::uint8_t fall_chain = 0,
        bool allow_player_occupied = false,
        bool allow_projectile_occupied = false);
    void normalize_loaded_level();
    void initialize_water();
    void rebuild_linked_door_states();
    void begin_entrance(std::uint16_t target_x, std::uint16_t target_y);
    void begin_exit(std::size_t tile);
    void close_door(std::uint16_t x, std::uint16_t y);
    void capture_checkpoint(bool emit_event = true);
    void restore_checkpoint_state();
    void restore_checkpoint_with_effect();

    WorldLevel level_;
    std::uint16_t player_x_ = 0;
    std::uint16_t player_y_ = 0;
    bool push_attempted_ = false;
    // Direct session callers keep the atomic move API. Runtime explicitly
    // resets this to the Java input-loop value before accepting player input.
    std::int32_t push_hold_counter_ = -1;
    std::size_t diamonds_collected_ = 0;
    std::size_t diamond_total_ = 0;
    std::size_t special_collectibles_collected_ = 0;
    std::size_t special_collectible_total_ = 0;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> special_collectible_markers_;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> processed_markers_;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> immediate_processed_markers_;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> immediate_saved_markers_;
    std::vector<ObjectMotionState> object_motions_;
    // Source cGame.field_336: only objects with a live activity timer are
    // visited by the map scan. This prevents dormant rocks from moving as
    // soon as a level entrance finishes.
    std::vector<std::uint8_t> object_activity_ticks_;
    std::vector<GameplayEffectState> effects_;
    std::vector<IceBeamState> ice_beams_;
    std::array<WaterFlowState, 16> water_flows_{};
    std::array<WaterSourceState, 15> water_sources_{};
    WaterControllerState water_controller_{};
    std::array<std::int8_t, 16> water_flow_directions_{};
    std::vector<WaterReflowRequest> water_reflow_queue_;
    GameplayEventQueue pending_events_;
    bool story_active_ = false;
    std::optional<int> pending_story_request_;
    bool prologue_first_death_story_ = false;
    bool prologue_second_death_story_ = false;
    bool prologue_crossing_seen_ = false;
    bool prologue_crossing_active_ = false;
    bool prologue_player_hidden_ = false;
    std::optional<std::size_t> diamond_gate_tile_;
    std::size_t diamond_gate_remaining_ = 0;
    WorldLevel checkpoint_level_;
    std::uint16_t checkpoint_player_x_ = 0;
    std::uint16_t checkpoint_player_y_ = 0;
    std::uint16_t next_checkpoint_order_ = 0;
    std::uint64_t checkpoint_notice_until_ = 0;
    std::uint16_t checkpoint_next_checkpoint_order_ = 0;
    std::size_t checkpoint_diamonds_collected_ = 0;
    std::size_t checkpoint_special_collectibles_collected_ = 0;
    std::uint8_t checkpoint_gold_keys_ = 0;
    std::uint8_t checkpoint_silver_keys_ = 0;
    bool checkpoint_diving_gear_ = false;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> checkpoint_special_collectible_markers_;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> checkpoint_processed_markers_;
    std::vector<ObjectMotionState> checkpoint_object_motions_;
    std::vector<std::uint8_t> checkpoint_object_activity_ticks_;
    std::vector<IceBeamState> checkpoint_ice_beams_;
    std::array<WaterFlowState, 16> checkpoint_water_flows_{};
    std::array<WaterSourceState, 15> checkpoint_water_sources_{};
    WaterControllerState checkpoint_water_controller_{};
    std::array<std::int8_t, 16> checkpoint_water_flow_directions_{};
    std::vector<WaterReflowRequest> checkpoint_water_reflow_queue_;
    std::optional<std::size_t> checkpoint_diamond_gate_tile_;
    std::size_t checkpoint_diamond_gate_remaining_ = 0;
    std::uint8_t checkpoint_color_switch_progress_ = 0;
    std::int8_t checkpoint_color_switch_direction_ = 0;
    std::array<std::uint8_t, 256> combat_gate_remaining_{};
    std::array<std::uint8_t, 256> checkpoint_combat_gate_remaining_{};
    std::array<std::vector<std::size_t>, 256> combat_gate_door_targets_{};
    std::array<std::uint8_t, 256> combat_gate_message_text_by_group_{};
    std::int16_t active_combat_gate_ = -1;
    std::int16_t checkpoint_active_combat_gate_ = -1;
    std::int16_t combat_gate_cutscene_target_x_ = -1;
    std::int16_t combat_gate_cutscene_target_y_ = -1;
    std::uint8_t combat_gate_cutscene_phase_ = 0;
    std::uint8_t combat_gate_cutscene_delay_ = 0;
    std::uint8_t combat_gate_message_text_ = 57;
    std::uint8_t combat_gate_message_ticks_ = 0;
    std::int32_t combat_camera_focus_x_ = 0;
    std::int32_t combat_camera_focus_y_ = 0;
    std::int32_t combat_camera_target_x_ = 0;
    std::int32_t combat_camera_target_y_ = 0;
    std::uint8_t health_ = kMaxHealth;
    std::uint8_t max_health_ = kMaxHealth;
    std::uint8_t tool_state_ = 0;
    ToolHint tool_hint_ = ToolHint::None;
    bool diving_gear_ = false;
    bool has_compass_ = false;
    std::uint8_t lives_ = 5;
    unsigned level_hits_ = 0;
    unsigned level_retries_ = 0;
    std::uint8_t gold_keys_ = 0;
    std::uint8_t silver_keys_ = 0;
    std::uint8_t invulnerability_ticks_ = 0;
    std::uint8_t hurt_ticks_ = 0;
    std::uint8_t burn_ticks_ = 0;
    std::uint8_t death_ticks_ = 0;
    std::uint8_t suicide_ticks_ = 0;
    std::uint8_t crush_ticks_ = 0;
    std::uint8_t crush_timeout_ticks_ = kCrushTimeoutSteps;
    bool crush_pressure_active_ = false;
    bool player_animation_gated_this_step_ = false;
    bool enemy_attack_locked_this_step_ = false;
    bool crush_timeout_returned_this_step_ = false;
    std::uint8_t player_motion_ticks_ = 0;
    std::optional<std::uint64_t> player_motion_started_tick_;
    MoveDirection player_motion_direction_ = MoveDirection::Right;
    bool player_turning_ = false;
    bool player_frozen_ = false;
    std::uint8_t freeze_inputs_remaining_ = 0;
    std::int8_t freeze_offset_x_ = 0;
    std::int8_t freeze_offset_y_ = 0;
    std::optional<std::size_t> chest_tile_;
    std::uint8_t chest_ticks_ = 0;
    std::uint8_t chest_search_animation_ = 40;
    bool chest_search_started_ = false;
    bool chest_open_sound_played_ = false;
    bool chest_reward_collected_ = false;
    bool chest_displaying_reward_ = false;
    std::optional<std::uint8_t> chest_reward_base_;
    std::uint16_t chest_reward_amount_ = 0;
    std::optional<std::uint16_t> treasure_completion_ticks_;
    TreasureCompletionKind treasure_completion_kind_ = TreasureCompletionKind::None;
    std::optional<std::uint64_t> last_chest_search_end_ms_;
    std::uint64_t current_time_ms_ = 0;
    std::uint64_t world_ticks_ = 0;
    std::uint8_t angkor_level5_stage_ = 0;
    std::uint16_t angkor_level5_fire_line_ = AngkorLevel5State::initial_fire_rise;
    std::uint16_t angkor_level5_flash_ticks_ = 0;
    std::uint8_t angkor_level5_pillar_animation_ = 0;
    std::uint16_t angkor_level5_pillar_animation_tick_ = 0;
    std::uint8_t angkor_level5_fire_animation_ = 2;
    std::uint16_t angkor_level5_fire_animation_tick_ = 0;
    std::uint8_t checkpoint_angkor_level5_stage_ = 0;
    std::uint16_t checkpoint_angkor_level5_fire_line_ = AngkorLevel5State::initial_fire_rise;
    AngkorBossState angkor_boss_;
    std::vector<SpriteAnimation> angkor_animations_;
    AngkorBossState checkpoint_angkor_boss_;
    BavariaBossState bavaria_boss_;
    TibetBossState tibet_boss_;
    std::vector<std::vector<std::uint8_t>> bavaria_animation_durations_;
    std::vector<std::vector<std::int16_t>> bavaria_animation_y_offsets_;
    std::vector<std::vector<std::uint8_t>> tibet_animation_durations_;
    std::vector<std::vector<std::int16_t>> tibet_animation_y_offsets_;
    std::optional<std::uint64_t> world_settle_tick_;
    std::optional<std::uint64_t> rock_physics_tick_;
    std::uint8_t color_switch_progress_ = 0;
    std::int8_t color_switch_direction_ = 0;
    std::uint64_t color_switch_advanced_tick_ = ~std::uint64_t{0};
    enum class ActionKind : std::uint8_t {
        None,
        Strike,
        Hook,
        Unlock,
    };
    enum class HookPhase : std::uint8_t {
        None,
        Extending,
        Pulling,
    };
    ActionKind action_kind_ = ActionKind::None;
    bool action_active_ = false;
    bool action_hit_applied_ = false;
    std::uint8_t action_ticks_ = 0;
    std::uint8_t action_animation_ = 0;
    MoveDirection action_direction_ = MoveDirection::Right;
    std::optional<std::size_t> unlock_tile_;
    HookPhase hook_phase_ = HookPhase::None;
    std::uint16_t hook_tip_x_ = 0;
    std::uint16_t hook_target_x_ = 0;
    std::uint16_t hook_target_y_ = 0;
    std::uint8_t hook_progress_ = 0;
    std::int8_t hook_distance_ = 0;
    std::int32_t hook_target_original_state_ = -1;
    bool play_door_transitions_ = false;
    bool entering_ = false;
    bool exiting_ = false;
    bool used_secret_exit_ = false;
    std::uint16_t entrance_steps_remaining_ = 0;
    std::uint8_t transition_ticks_ = 0;
    MoveDirection transition_direction_ = MoveDirection::Right;
    bool completed_ = false;
    bool dead_ = false;
};

}  // namespace dr
