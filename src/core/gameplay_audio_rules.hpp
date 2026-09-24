#pragma once

#include "audio/audio_system.hpp"
#include "core/gameplay_session.hpp"

#include <exception>

namespace dr {

// Keep the JAR-derived event-to-snd.f table separate from Runtime's queueing
// code so it is directly testable without depending on a Windows audio backend.
[[nodiscard]] constexpr SoundId sound_for_gameplay_event(
    GameplayEvent event) noexcept {
    switch (event) {
    case GameplayEvent::Switch:
        return SoundId::Switch;
    case GameplayEvent::Working:
        return SoundId::Working;
    case GameplayEvent::Riddle:
        return SoundId::Riddle;
    case GameplayEvent::DoorClose:
        return SoundId::Boulder;
    case GameplayEvent::ChestSearch:
        return SoundId::ChestSearch;
    case GameplayEvent::ChestOpen:
        return SoundId::ChestOpen;
    case GameplayEvent::HeroHurt:
        return SoundId::HeroHurt;
    case GameplayEvent::HeroDeath:
        return SoundId::Death;
    case GameplayEvent::EnemyHurt:
        return SoundId::EnemyHurt;
    case GameplayEvent::Break:
        return SoundId::Break;
    case GameplayEvent::Checkpoint:
        return SoundId::Checkpoint;
    case GameplayEvent::Boulder:
        return SoundId::Boulder;
    case GameplayEvent::Mine:
        return SoundId::Mine;
    case GameplayEvent::Hooking:
        return SoundId::Hooking;
    case GameplayEvent::HammerBlocked:
        return SoundId::HammerBlocked;
    case GameplayEvent::Water:
        return SoundId::Water;
    }
    std::terminate();
}

}  // namespace dr
