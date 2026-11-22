#pragma once

#include "world/level_session.hpp"

#include <array>
#include <cstdint>
#include <utility>

namespace dr::detail {

constexpr std::uint8_t kEmpty = 0xff;
constexpr std::int32_t kTileSize = 24;
constexpr std::uint8_t kEntrance = 79;
constexpr std::uint8_t kDiamond = 1;
constexpr std::uint8_t kSpecialCollectible = 2;
constexpr std::uint8_t kToolHintTrigger = 2;
constexpr std::int32_t kHammerHintMarker = kToolHintTrigger;
constexpr std::int32_t kHookHintMarker = (1 << 8) | kToolHintTrigger;
constexpr std::uint8_t kExitTrigger = 5;
constexpr std::uint8_t kAutoWalkExitTrigger = 28;
constexpr std::uint8_t kDoorTrigger = 7;
constexpr std::uint8_t kStateGateTrigger = 3;
constexpr std::array<std::uint8_t, 3> kDiggableTerrainFramesByWorld{8, 6, 7};
constexpr std::int32_t kRuntimeDoorState = 0x10000;
constexpr std::int32_t kCombatDoorState = 0x20000;
constexpr std::uint8_t kObjectStep = 6;
constexpr std::uint8_t kObjectActivityTicks = 24;
constexpr std::uint8_t kObjectActivityWakeTicks = 48;
constexpr std::uint8_t kRockLandingActivityTicks = 30;
// The original 20 Hz loop advances object pixel offsets by six pixels per tick.
constexpr std::uint8_t kRockFallMotionUnits = 18;
constexpr std::uint8_t kRockRollMotionUnits = 12;
constexpr std::uint8_t kChestNormalOpenSoundTick = 37;
constexpr std::uint8_t kChestNormalRewardTick = 39;
constexpr std::uint8_t kChestNormalEndTick = 67;
constexpr std::uint8_t kChestQuickRewardTick = 23;
constexpr std::uint8_t kChestQuickEndTick = 46;
constexpr std::uint8_t kChestDisplaySteps = 42;
constexpr std::uint64_t kChestQuickWindowMs = 5000;
constexpr std::uint8_t kCommonEffectSteps = 10;
constexpr std::uint8_t kPlayerVanishEffectSteps = 22;
constexpr std::uint8_t kTerrainEffectSteps = 8;
constexpr std::uint8_t kEnemyDeathEffectSteps = 14;
constexpr std::uint8_t kToolImpactEffectSteps = 8;
// gen0.f[3], animation 0 has durations 2+2+1+1+2+2+2 in the source asset.
constexpr std::uint8_t kMineAnimationSteps = 12;
constexpr std::uint8_t kHookStep = 6;
constexpr std::uint8_t kHookMotionUnits = 18;
constexpr std::uint8_t kHookSegmentStartActivityTicks = 30;
// o.f animations 17/18 hold frame 0 for 10 ticks, then frame 1 for 7.
// method_210 checks the current frame before advancing it each tick.
constexpr std::uint8_t kUnlockRaiseSteps = 10;
constexpr std::uint8_t kUnlockCommitStep = kUnlockRaiseSteps + 1;
constexpr std::uint8_t kUnlockAnimationSteps = kUnlockRaiseSteps + 7;
constexpr std::uint8_t kUpStrikeAnimationSteps = 11;
constexpr std::uint8_t kHorizontalStrikeAnimationSteps = 12;
constexpr std::uint8_t kVerticalBlockedStrikeAnimationSteps = 16;
constexpr std::uint8_t kHorizontalBlockedStrikeAnimationSteps = 17;
constexpr std::uint8_t kIceProjectileStep = 12;
constexpr std::uint8_t kIceProjectileSpawnOffset = 18;
constexpr std::uint8_t kIceProjectileImpactSteps = 14;
constexpr std::uint8_t kPatrollerMotionUnits = 21;
constexpr std::uint8_t kPatrollerMotionStep = 3;
constexpr std::uint8_t kWallCrawlerMotionUnits = 18;
constexpr std::uint8_t kWallCrawlerMotionStep = 5;
constexpr std::int32_t kPatrollerStoredDirectionMask = 0x7000;
constexpr std::int32_t kPatrollerTargetXMask = 0x00fe0000;
constexpr std::int32_t kPatrollerTargetYMask = 0x7f000000;
constexpr std::int32_t kMonkeyAnimationTickMask = 0x001fe000;
constexpr std::uint32_t kFrozenAppearanceMask = 0x0fc00000u;
constexpr std::uint32_t kFrozenOriginalBase43 = 0x10000000u;
constexpr std::uint8_t kFrozenPlayerAppearance = 33;

constexpr std::pair<int, int> ice_direction_delta(std::uint8_t direction) noexcept {
    switch (direction) {
    case 1: return {0, -1};
    case 2: return {1, 0};
    case 3: return {0, 1};
    case 4: return {-1, 0};
    default: return {0, 0};
    }
}

constexpr std::uint8_t opposite_direction(std::uint8_t direction) noexcept {
    switch (direction) {
    case 1: return 3;
    case 2: return 4;
    case 3: return 1;
    case 4: return 2;
    default: return 0;
    }
}

constexpr std::uint8_t direction_code(MoveDirection direction) noexcept {
    switch (direction) {
    case MoveDirection::Up: return 1;
    case MoveDirection::Right: return 2;
    case MoveDirection::Down: return 3;
    case MoveDirection::Left: return 4;
    }
    return 0;
}

constexpr MoveDirection move_direction(std::uint8_t direction) noexcept {
    switch (direction) {
    case 1: return MoveDirection::Up;
    case 2: return MoveDirection::Right;
    case 3: return MoveDirection::Down;
    case 4: return MoveDirection::Left;
    default: return MoveDirection::Up;
    }
}

constexpr std::uint8_t monkey_animation_duration(std::uint8_t animation) noexcept {
    constexpr std::array<std::uint8_t, 11> kDurations{
        16, 16, 6, 6, 12, 12, 12, 12, 12, 12, 100};
    return animation < kDurations.size() ? kDurations[animation] : 1;
}

constexpr std::uint8_t ice_wasp_animation_duration(std::uint8_t animation) noexcept {
    switch (animation) {
    case 0:
    case 1:
    case 2:
    case 3:
        return 28;
    case 4:
    case 5:
    case 6:
    case 7:
        return 16;
    case 8:
    case 9:
    case 15:
    case 16:
    case 17:
        return 2;
    case 10:
    case 11:
        return 8;
    default:
        return 1;
    }
}

constexpr std::uint8_t ice_wasp_projectile_tick(std::uint8_t animation) noexcept {
    // gen3.f entry 7 animations 4..7 begin with a two-tick AFrame.
    // cGame.method_312() fires at method_205(sprite, animation, 1), the end
    // of that first AFrame, rather than at an arbitrary global tick.
    return animation >= 4 && animation <= 7 ? 2 : 0;
}

inline bool is_contact_enemy(std::uint8_t base) noexcept {
    return base == 19 || base == 43 || base == 45 || base == 46 || base == 49;
}

inline bool is_crushable_enemy(std::uint8_t base) noexcept {
    // cGame.method_351() has one additional rock-only target (base 11).
    // It remains a solid tile for hero movement, so it must not be folded
    // into is_contact_enemy().
    return base == 11 || base == 16 || is_contact_enemy(base);
}

inline bool is_rock_support(std::uint8_t base) noexcept {
    // cGame.method_344(): only these falling-object bases can support a
    // horizontal roll. Base 47 is updated by method_351(), but it is not a
    // roll support tile.
    return base == 0 || base == 1 || base == 8 || base == 9;
}

inline std::uint8_t diggable_terrain_frames(std::uint8_t world_index) noexcept {
    if (world_index >= kDiggableTerrainFramesByWorld.size()) {
        return kDiggableTerrainFramesByWorld.front();
    }
    return kDiggableTerrainFramesByWorld[world_index];
}

inline std::uint8_t combat_gate_enemy_message(const WorldLevel& level) noexcept {
    if (level.world_index == 0 && level.archive_level_index == 8) {
        return 51;
    }
    if (level.world_index == 1 && level.archive_level_index == 9) {
        return 52;
    }
    if (level.world_index == 2 && level.archive_level_index == 10) {
        return 53;
    }
    return 56;
}

}  // namespace dr::detail
