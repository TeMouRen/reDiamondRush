#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace dr {

enum class GameplayEvent : std::uint8_t {
    Switch,
    Working,
    Riddle,
    DoorClose,
    ChestSearch,
    ChestOpen,
    HeroHurt,
    HeroDeath,
    EnemyHurt,
    Break,
    Checkpoint,
    Boulder,
    Mine,
    Hooking,
    HammerBlocked,
    Water,
};

// Simulation events are deliberately buffered behind a small queue boundary.
// Producers can emit in source order, while Runtime and future platform
// adapters consume an immutable batch after the logical tick completes.
class GameplayEventQueue final {
public:
    void push_back(GameplayEvent event);
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] bool empty() const noexcept;
    void clear() noexcept;
    [[nodiscard]] std::vector<GameplayEvent> take();

private:
    std::vector<GameplayEvent> events_;
};

}  // namespace dr
