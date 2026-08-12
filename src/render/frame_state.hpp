#pragma once

#include <cstdint>
#include <optional>
#include <cstddef>

#include "core/world_map.hpp"
#include "core/world_archive.hpp"
#include "core/gameplay_session.hpp"
#include "core/sprite_decoder.hpp"
#include "render/image.hpp"

namespace dr {

enum class ScreenState : std::uint8_t {
    Title,
    MainMenu,
    WorldSelect,
    LevelSelect,
    LevelPreview,
    Game,
    Pause,
    LevelComplete,
    GameOver,
    Options,
};

struct MenuFrame final {
    ScreenState screen = ScreenState::Title;
    std::size_t selected_item = 0;
    std::size_t world_index = 0;
    std::size_t level_index = 0;
    std::size_t archive_level_index = 0;
    bool save_ready = false;
    bool sound_enabled = true;
    bool exit_requested = false;
    std::uint16_t player_x = 0;
    std::uint16_t player_y = 0;
    std::size_t collected = 0;
    std::size_t level_collectibles = 0;
    std::size_t special_collected = 0;
    std::size_t special_total = 0;
    std::size_t total_collected = 0;
    std::uint64_t visual_tick = 0;
    std::uint64_t player_animation_started_at = 0;
    float gameplay_step_fraction = 0.0f;
    std::uint8_t player_animation = 0;
    std::uint8_t player_facing = 1;
    std::uint8_t player_health = 4;
    std::uint8_t player_max_health = 4;
    std::uint8_t player_lives = 5;
    std::uint8_t gold_keys = 0;
    std::uint8_t silver_keys = 0;
    std::uint8_t player_invulnerability_ticks = 0;
    std::uint8_t player_hurt_ticks = 0;
    std::uint8_t player_crush_ticks = 0;
    std::uint8_t player_motion_ticks = 0;
    MoveDirection player_motion_direction = MoveDirection::Right;
    bool player_entering = false;
    bool player_exiting = false;
    bool player_opening_chest = false;
    bool player_searching_chest = false;
    bool player_displaying_chest_reward = false;
    std::uint8_t chest_action_ticks = 0;
    std::optional<std::uint8_t> chest_reward_base;
    std::int8_t compass_dx = 0;
    std::int8_t compass_dy = 0;
    bool last_move_blocked = false;
};

struct FrameState {
    std::uint32_t clear_color = 0x00233A5A;
    std::optional<DecodedImage> ui_sprite;
    std::vector<SpritePack> sprite_packs;
    std::optional<WorldMap> world_map;
    std::optional<WorldLevel> first_level;
    std::optional<WorldMap> active_map;
    std::optional<WorldLevel> active_level;
    std::vector<ObjectMotionState> object_motions;
    std::vector<GameplayEffectState> gameplay_effects;
    MenuFrame menu;
};

}  // namespace dr
