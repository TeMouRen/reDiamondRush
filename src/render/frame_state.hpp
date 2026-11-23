#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "world/world_map.hpp"
#include "world/world_archive.hpp"
#include "world/level_session.hpp"
#include "core/sprite_decoder.hpp"
#include "core/story_script.hpp"
#include "render/image.hpp"

namespace dr {

enum class ScreenState : std::uint8_t {
    Title,
    MainMenu,
    WorldSelect,
    Shop,
    LevelSelect,
    LevelPreview,
    Game,
    Pause,
    LevelComplete,
    Ending,
    Credits,
    GameOver,
    Help,
    Confirm,
};

enum class ConfirmationAction : std::uint8_t {
    None,
    NewGame,
    RestartLevel,
    ReturnToMap,
    ReturnToMenu,
    ExitGame,
};

struct WorldMapMove final {
    static constexpr int grid_spacing = 13;
    static constexpr int dot_spacing = 8;
    static constexpr int dot_ticks = 4;
    static constexpr int walk_step = 10;

    std::size_t destination;
    std::uint64_t started_at;
    int pixels;
    int sparkle_ticks;
    bool reveals;

    [[nodiscard]] int reveal_ticks() const noexcept {
        // First dot on the second frame, then one every four frames.
        const int dots = (pixels + 1) / dot_spacing;
        return reveals ? std::max(0, dots * dot_ticks - 2) : 0;
    }
    [[nodiscard]] int walk_start() const noexcept {
        return reveal_ticks() + sparkle_ticks + (sparkle_ticks > 0);
    }
    [[nodiscard]] int duration() const noexcept {
        return walk_start() + (pixels + walk_step - 1) / walk_step;
    }
};

inline constexpr std::array<std::pair<int, int>, 3> kSealGemPositions{{
    {96, 113}, {144, 113}, {120, 159}}};

inline constexpr std::array<std::pair<int, int>, 4> kSealPointerOffsets{{
    {-33, -54}, {14, -54}, {-8, -8}, {22, 2}}};

struct WorldSealPointerMove final {
    std::size_t from;
    std::size_t to;
    std::uint64_t started_at;
};

struct WorldSealGem final {
    static constexpr int start = 10;
    static constexpr int x_step = 3;
    static constexpr int y_step = 2;
    static constexpr int flash_ticks = 20;
    static constexpr std::size_t sparkle_animation = 5;
    static constexpr int sparkle_ticks = 22; // cm.f entry 7, animation 5

    std::size_t world;
    std::uint64_t started_at;

    [[nodiscard]] int flash_start() const noexcept {
        const auto [x, y] = kSealGemPositions[world];
        // The handset moves the gem before drawing each frame and flashes on arrival.
        return std::max((x - start + x_step - 1) / x_step,
                        (y - start + y_step - 1) / y_step) - 1;
    }
    [[nodiscard]] int sparkle_start() const noexcept {
        return flash_start() + flash_ticks;
    }
    [[nodiscard]] int duration() const noexcept {
        return sparkle_start() + sparkle_ticks;
    }
};

struct MenuFrame final {
    ScreenState screen = ScreenState::Title;
    ScreenState return_screen = ScreenState::MainMenu;
    ConfirmationAction confirmation_action = ConfirmationAction::None;
    std::size_t return_selected_item = 0;
    std::size_t selected_item = 0;
    std::size_t shop_selected_item = 0;
    std::size_t world_index = 0;
    std::size_t level_index = 0;
    std::size_t archive_level_index = 0;
    bool world_map_facing_left = false;
    std::optional<WorldMapMove> world_map_move;
    bool save_ready = false;
    bool sound_enabled = true;
    std::uint8_t midi_voice = 0;
    std::size_t language_index = 0;
    bool exit_requested = false;
    std::uint16_t player_x = 0;
    std::uint16_t player_y = 0;
    std::uint16_t next_checkpoint_order = 0;
    bool checkpoint_notice_active = false;
    std::size_t collected = 0;
    std::size_t level_collectibles = 0;
    std::size_t special_collected = 0;
    std::size_t special_total = 0;
    unsigned level_hits = 0;
    unsigned level_retries = 0;
    std::uint64_t result_started_at = 0;
    std::uint8_t new_result_awards = 0;
    bool result_revealed = false;
    [[nodiscard]] std::array<bool, 4> earned_result_awards() const noexcept {
        return {collected == level_collectibles, special_collected == special_total,
            level_hits == 0, level_retries == 0};
    }
    [[nodiscard]] std::array<std::uint64_t, 6> result_phase_starts() const noexcept {
        const auto red_gems = 41 + std::max<std::uint64_t>(41, collected * 2 + 1);
        return {0, 41, red_gems, red_gems + 41, red_gems + 52, red_gems + 63};
    }
    std::size_t total_collected = 0;
    std::size_t total_special_collected = 0;
    std::size_t total_special_collectibles = 0;
    std::uint8_t world_treasure_mask = 0;
    std::optional<WorldSealGem> world_seal_gem;
    std::optional<WorldSealPointerMove> world_seal_pointer_move;
    static constexpr std::array<std::size_t, 3> seal_requirements{0, 10, 25};
    [[nodiscard]] bool seal_destination_available(std::size_t destination) const noexcept {
        return destination == 3 || (destination < seal_requirements.size() &&
            total_special_collected >= seal_requirements[destination]);
    }
    std::uint16_t shop_balance = 0;
    std::int32_t shop_price = 150;
    std::uint8_t shop_message_text = 6;
    std::uint8_t shop_preview_max_health = 5;
    bool shop_purchase_notice = false;
    std::uint64_t shop_notice_until_ms = 0;
    std::uint64_t visual_tick = 0;
    std::uint64_t gameplay_tick = 0;
    std::uint8_t color_switch_progress = 0;
    std::int8_t color_switch_direction = 0;
    AngkorLevel5State angkor_level5;
    AngkorBossState angkor_boss;
    BavariaBossState bavaria_boss;
    TibetBossState tibet_boss;
    std::uint64_t player_animation_started_at = 0;
    std::uint8_t player_animation = 0;
    std::uint8_t player_facing = 1;
    std::uint8_t player_health = 4;
    std::uint8_t player_max_health = 4;
    std::uint8_t player_lives = 5;
    ToolHint player_tool_hint = ToolHint::None;
    std::uint8_t gold_keys = 0;
    std::uint8_t silver_keys = 0;
    std::uint8_t player_invulnerability_ticks = 0;
    std::uint8_t player_hurt_ticks = 0;
    std::uint8_t player_burn_ticks = 0;
    std::uint8_t player_death_ticks = 0;
    std::uint8_t player_suicide_ticks = 0;
    std::uint8_t player_crush_ticks = 0;
    std::uint8_t player_motion_ticks = 0;
    std::uint8_t player_turn_ticks = 0;
    MoveDirection player_motion_direction = MoveDirection::Right;
    bool player_frozen = false;
    std::uint8_t freeze_inputs_remaining = 0;
    std::int8_t freeze_offset_x = 0;
    std::int8_t freeze_offset_y = 0;
    bool player_entering = false;
    bool player_exiting = false;
    bool player_opening_chest = false;
    bool player_searching_chest = false;
    bool player_displaying_chest_reward = false;
    bool player_actioning = false;
    std::uint8_t player_action_ticks = 0;
    MoveDirection player_action_direction = MoveDirection::Right;
    std::optional<std::uint8_t> held_unlock_key;
    std::uint8_t chest_action_ticks = 0;
    std::uint8_t chest_search_animation = 40;
    std::optional<std::uint8_t> chest_reward_base;
    std::uint16_t chest_reward_amount = 0;
    bool has_compass = false;
    std::int8_t compass_dx = 0;
    std::int8_t compass_dy = 0;
    bool last_move_blocked = false;
#ifdef _DEBUG
    bool debug_teleport_enabled = false;
#endif
    bool combat_gate_cutscene_active = false;
    bool story_prologue = false;
    bool prologue_crossing_active = false;
    bool prologue_player_hidden = false;
    std::int32_t combat_camera_focus_x = 0;
    std::int32_t combat_camera_focus_y = 0;
    std::uint8_t combat_gate_message_text = 57;
    std::uint8_t combat_gate_message_ticks = 0;
};

struct LanguageOption final {
    std::string locale;
    std::string display_name;
};

enum class EndingPhase { Seal, Flash, Shake, Still, Rain, Congratulations };

struct EndingFrame {
    EndingPhase phase = EndingPhase::Seal;
    bool wheel_visible = true;
    std::uint32_t flash_color = 0;
    int offset_y = 0;
    std::uint64_t rain_ticks = 0;
    int credits_scroll = 0;
    std::vector<std::string> credits_lines;
};

struct FrameState {
    std::uint32_t clear_color = 0x00233A5A;
    std::optional<DecodedImage> ui_sprite;
    std::array<std::vector<std::uint8_t>, 3> splash_images;
    std::vector<SpritePack> sprite_packs;
    std::vector<bool> world_levels_unlocked;
    [[nodiscard]] bool world_level_unlocked(std::size_t archive_level) const noexcept {
        return archive_level == 0 || (archive_level < world_levels_unlocked.size() &&
            world_levels_unlocked[archive_level]);
    }
    std::vector<std::uint8_t> world_level_special_collected_counts;
    std::vector<std::uint8_t> world_level_special_collectible_totals;
    std::optional<WorldMap> world_map;
    std::optional<WorldLevel> first_level;
    std::optional<WorldMap> active_map;
    std::optional<WorldLevel> active_level;
    std::vector<ObjectMotionState> object_motions;
    std::vector<GameplayEffectState> gameplay_effects;
    std::vector<IceBeamState> ice_beams;
    std::array<WaterFlowState, 16> water_flows{};
    std::array<std::int8_t, 16> water_flow_directions{};
    std::vector<LanguageOption> available_languages;
    std::string game_name;
    std::vector<std::string> localized_text;
    std::array<std::uint8_t, 256> font_character_map{};
    bool font_character_map_ready = false;
    MenuFrame menu;
    StoryFrame story;
    EndingFrame ending;
};

}  // namespace dr
