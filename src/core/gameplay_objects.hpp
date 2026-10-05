#pragma once

#include <cstdint>

namespace dr {

class GameplaySession;

// Object and trap updates run in one source-order phase. The session remains
// the compatibility owner of mutable state while this entry point is moved
// into its own translation unit for incremental rule extraction.
class GameplayObjectSystem final {
public:
    static bool step_actor_phase(
        GameplaySession& session,
        std::uint16_t min_x,
        std::uint16_t max_x,
        std::uint16_t min_y,
        std::uint16_t max_y);
};

}  // namespace dr
