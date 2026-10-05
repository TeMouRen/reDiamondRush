#pragma once

#include <cstdint>
#include <optional>

namespace dr {

class GameplaySession;
enum class MoveResult : std::uint8_t;

class GameplayPlayerSystem final {
public:
    static std::optional<MoveResult> step_status(GameplaySession& session);
    static void advance_motion(GameplaySession& session) noexcept;
};

// These system entry points are the migration seams for the source domains.
// They intentionally preserve the current session-owned state during the
// first refactor; moving a rule body behind one seam cannot change tick order.
class GameplayObjectSystem final {
public:
    static bool step_actor_phase(
        GameplaySession& session,
        std::uint16_t min_x,
        std::uint16_t max_x,
        std::uint16_t min_y,
        std::uint16_t max_y);
};

class GameplayWaterSystem final {
public:
    static bool step(GameplaySession& session);
};

class GameplayInteractionSystem final {
public:
    static bool collect_at_player(GameplaySession& session);
    static bool step_action(GameplaySession& session);
    static bool step_chest(GameplaySession& session);
    static MoveResult step_combat_gate_cutscene(GameplaySession& session);
};

class GameplaySaveSystem final {
public:
    static void capture_checkpoint(
        GameplaySession& session,
        bool emit_event = true);
    static void restore_checkpoint_with_effect(GameplaySession& session);
};

}  // namespace dr
