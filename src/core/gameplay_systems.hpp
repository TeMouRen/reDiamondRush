#pragma once

#include <cstdint>
#include <optional>

#include "core/gameplay_objects.hpp"

namespace dr {

class GameplaySession;
enum class MoveResult : std::uint8_t;

class GameplayPlayerSystem final {
public:
    static std::optional<MoveResult> step_status(GameplaySession& session);
    static void advance_motion(GameplaySession& session) noexcept;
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
