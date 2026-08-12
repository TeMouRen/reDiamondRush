#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "core/world_archive.hpp"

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
    Completed,
    Died,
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
};

struct GameplayEffectState final {
    GameplayEffectKind kind = GameplayEffectKind::Common;
    std::uint16_t x = 0;
    std::uint16_t y = 0;
    std::uint8_t animation = 0;
    std::uint8_t age = 0;
    std::uint8_t duration = 0;
};

class GameplaySession final {
public:
    static constexpr std::uint8_t kMaxHealth = 4;
    static constexpr std::uint8_t kCrushGraceSteps = 40;
    static constexpr std::uint8_t kDamageInvulnerabilitySteps = 40;

    explicit GameplaySession(WorldLevel level, bool play_door_transitions = false);

    [[nodiscard]] MoveResult move(MoveDirection direction);
    [[nodiscard]] MoveResult step();
    void restore_checkpoint();
    [[nodiscard]] const WorldLevel& level() const noexcept;
    [[nodiscard]] std::uint16_t player_x() const noexcept;
    [[nodiscard]] std::uint16_t player_y() const noexcept;
    [[nodiscard]] std::size_t diamonds_collected() const noexcept;
    [[nodiscard]] std::size_t diamond_total() const noexcept;
    [[nodiscard]] std::size_t special_collectibles_collected() const noexcept;
    [[nodiscard]] std::size_t special_collectible_total() const noexcept;
    [[nodiscard]] std::uint8_t lives() const noexcept;
    [[nodiscard]] std::uint8_t gold_keys() const noexcept;
    [[nodiscard]] std::uint8_t silver_keys() const noexcept;
    [[nodiscard]] const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
        special_collectible_markers() const noexcept;
    [[nodiscard]] const std::vector<std::pair<std::uint8_t, std::uint8_t>>&
        processed_markers() const noexcept;
    [[nodiscard]] bool completed() const noexcept;
    [[nodiscard]] bool dead() const noexcept;
    [[nodiscard]] std::uint8_t health() const noexcept;
    [[nodiscard]] std::uint8_t invulnerability_ticks() const noexcept;
    [[nodiscard]] std::uint8_t hurt_ticks() const noexcept;
    [[nodiscard]] std::uint8_t crush_ticks() const noexcept;
    [[nodiscard]] std::uint8_t player_motion_ticks() const noexcept;
    [[nodiscard]] MoveDirection player_motion_direction() const noexcept;
    [[nodiscard]] const std::vector<ObjectMotionState>& object_motions() const noexcept;
    [[nodiscard]] const std::vector<GameplayEffectState>& effects() const noexcept;
    [[nodiscard]] bool chest_opening() const noexcept;
    [[nodiscard]] bool chest_searching() const noexcept;
    [[nodiscard]] bool chest_displaying_reward() const noexcept;
    [[nodiscard]] std::uint8_t chest_action_ticks() const noexcept;
    [[nodiscard]] std::optional<std::uint8_t> chest_reward_base() const noexcept;
    [[nodiscard]] bool entering() const noexcept;
    [[nodiscard]] bool exiting() const noexcept;
    [[nodiscard]] MoveDirection transition_direction() const noexcept;
    [[nodiscard]] std::uint64_t state_fingerprint() const noexcept;

private:
    [[nodiscard]] std::size_t index(std::uint16_t x, std::uint16_t y) const noexcept;
    [[nodiscard]] bool in_bounds(int x, int y) const noexcept;
    [[nodiscard]] bool can_enter(int x, int y) const noexcept;
    [[nodiscard]] bool can_accept_object(int x, int y) const noexcept;
    [[nodiscard]] bool is_closed_door(int x, int y) const noexcept;
    [[nodiscard]] bool try_unlock_adjacent_lock();
    void open_linked_doors(std::uint8_t lock_id);
    [[nodiscard]] bool try_push(int x, int y, int dx, int dy);
    [[nodiscard]] MoveResult step_transition();
    [[nodiscard]] bool settle_world();
    [[nodiscard]] bool move_patrolling_objects(
        std::uint16_t min_x,
        std::uint16_t max_x,
        std::uint16_t min_y,
        std::uint16_t max_y);
    [[nodiscard]] bool can_patroller_enter(int x, int y) const noexcept;
    [[nodiscard]] bool dig_at_player();
    [[nodiscard]] bool collect_at_player();
    [[nodiscard]] bool collect_reward(std::size_t tile, bool from_chest);
    [[nodiscard]] bool step_chest();
    [[nodiscard]] bool apply_damage(std::uint8_t amount);
    [[nodiscard]] bool apply_flame_damage();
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
    [[nodiscard]] bool is_patroller(std::uint8_t base) const noexcept;
    void move_object(
        std::size_t source,
        std::size_t destination,
        ObjectMotionPhase phase,
        std::uint8_t progress,
        std::uint8_t fall_chain = 0);
    void normalize_loaded_level();
    void rebuild_linked_door_states();
    void begin_entrance(std::uint16_t target_x, std::uint16_t target_y);
    void begin_exit(std::size_t tile);
    void close_door(std::uint16_t x, std::uint16_t y);
    void capture_checkpoint();

    WorldLevel level_;
    std::uint16_t player_x_ = 0;
    std::uint16_t player_y_ = 0;
    std::size_t diamonds_collected_ = 0;
    std::size_t diamond_total_ = 0;
    std::size_t special_collectibles_collected_ = 0;
    std::size_t special_collectible_total_ = 0;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> special_collectible_markers_;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> processed_markers_;
    std::vector<ObjectMotionState> object_motions_;
    std::vector<GameplayEffectState> effects_;
    std::optional<std::size_t> diamond_gate_tile_;
    std::size_t diamond_gate_remaining_ = 0;
    WorldLevel checkpoint_level_;
    std::uint16_t checkpoint_player_x_ = 0;
    std::uint16_t checkpoint_player_y_ = 0;
    std::size_t checkpoint_diamonds_collected_ = 0;
    std::size_t checkpoint_special_collectibles_collected_ = 0;
    std::uint8_t checkpoint_gold_keys_ = 0;
    std::uint8_t checkpoint_silver_keys_ = 0;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> checkpoint_special_collectible_markers_;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> checkpoint_processed_markers_;
    std::vector<ObjectMotionState> checkpoint_object_motions_;
    std::optional<std::size_t> checkpoint_diamond_gate_tile_;
    std::size_t checkpoint_diamond_gate_remaining_ = 0;
    std::uint8_t health_ = kMaxHealth;
    std::uint8_t lives_ = 5;
    std::uint8_t gold_keys_ = 0;
    std::uint8_t silver_keys_ = 0;
    std::uint8_t invulnerability_ticks_ = 0;
    std::uint8_t hurt_ticks_ = 0;
    std::uint8_t crush_ticks_ = 0;
    std::uint8_t player_motion_ticks_ = 0;
    MoveDirection player_motion_direction_ = MoveDirection::Right;
    std::optional<std::size_t> chest_tile_;
    std::uint8_t chest_ticks_ = 0;
    bool chest_displaying_reward_ = false;
    std::optional<std::uint8_t> chest_reward_base_;
    std::uint64_t world_ticks_ = 0;
    bool play_door_transitions_ = false;
    bool entering_ = false;
    bool exiting_ = false;
    std::uint16_t entrance_steps_remaining_ = 0;
    std::uint8_t transition_ticks_ = 0;
    MoveDirection transition_direction_ = MoveDirection::Right;
    bool completed_ = false;
    bool dead_ = false;
};

}  // namespace dr
