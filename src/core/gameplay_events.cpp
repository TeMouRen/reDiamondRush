#include "core/gameplay_events.hpp"

namespace dr {

void GameplayEventQueue::push_back(GameplayEvent event) {
    events_.push_back(event);
}

std::size_t GameplayEventQueue::size() const noexcept {
    return events_.size();
}

bool GameplayEventQueue::empty() const noexcept {
    return events_.empty();
}

void GameplayEventQueue::clear() noexcept {
    events_.clear();
}

std::vector<GameplayEvent> GameplayEventQueue::take() {
    auto events = std::move(events_);
    events_.clear();
    return events;
}

}  // namespace dr
