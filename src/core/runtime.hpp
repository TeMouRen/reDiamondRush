#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "audio/audio_system.hpp"
#include "core/asset_report.hpp"
#include "world/level_session.hpp"
#include "core/story_script.hpp"
#include "input/input_state.hpp"
#include "render/frame_state.hpp"
#include "save/save_system.hpp"

namespace dr {

class Runtime {
public:
    explicit Runtime(std::filesystem::path resource_root);
    Runtime(
        std::filesystem::path resource_root,
        std::unique_ptr<AudioBackend> audio_backend,
        std::string locale = "xx");
    Runtime(std::filesystem::path resource_root, std::filesystem::path save_root);
    Runtime(
        std::filesystem::path resource_root,
        std::filesystem::path save_root,
        std::unique_ptr<AudioBackend> audio_backend,
        std::string locale = "xx");

    void tick(double dt_seconds);
    void on_key_down(int vk_code);
    void on_key_up(int vk_code);
    [[nodiscard]] bool set_host_language(std::size_t index);
    void set_host_sound_enabled(bool enabled);
    [[nodiscard]] bool set_host_midi_voice(std::uint8_t voice_index);
#ifdef _DEBUG
    void debug_set_teleport_enabled(bool enabled);
    [[nodiscard]] bool debug_teleport_player(int x, int y);
#endif

    [[nodiscard]] const FrameState& frame() const;
    [[nodiscard]] std::wstring window_title() const;

private:
    void handle_press(int vk_code);
    void handle_navigation(int direction);
    void navigate_world_map(int direction);
    void move_on_world_map(std::size_t destination, bool reveal = false);
    void update_world_map_move();
    void return_to_world_select(std::size_t world);
    void begin_world_seal(std::size_t world);
    void update_world_seal();
    void handle_action();
    void begin_confirmation(ConfirmationAction action, ScreenState return_screen);
    void execute_confirmation();
    void enter_shop();
    void refresh_shop_state();
    void buy_shop_item();
    void enter_world(std::size_t world_index);
    void enter_level();
    void load_active_level(bool restarting = false);
    [[nodiscard]] static bool prologue_completed(const GameSaveRecord& save);
    void start_prologue();
    void finish_prologue();
    void step_story(std::uint64_t now_ms);
    void reset_story();
    void process_gameplay_input(bool gated_before_step);
    [[nodiscard]] bool gameplay_input_gated() const noexcept;
    void move_player(MoveDirection direction, bool turn_requested);
    [[nodiscard]] std::optional<MoveDirection> held_move_direction() const noexcept;
    void set_player_animation(std::uint8_t animation);
    void refresh_player_support();
    void post_update_player_animation();
    void restore_checkpoint();
    void finish_checkpoint_restore();
    void play_level_theme();
    void update_player_pose();
    void publish_gameplay_frame();
    void update_compass_target();
    void play_gameplay_events(std::uint64_t now_ms);
    void persist_immediate_level_progress();
    void complete_active_level();
    void begin_ending();
    void update_ending();
    void load_save_record();
    bool store_save_record();
    void load_preferences();
    void store_preferences();
    [[nodiscard]] bool select_language(std::size_t index, bool persist);
    [[nodiscard]] bool rebuild_new_game();
    void return_to_menu();
    void return_to_world_map(std::size_t node_index, bool reveal = false);
    [[nodiscard]] std::optional<std::size_t> selected_archive_level() const;
    [[nodiscard]] std::wstring screen_label() const;
    void update_clear_color();
    void sync_world_map_progress();
    [[nodiscard]] std::wstring asset_status_label() const;

    AudioSystem audio_;
    AssetReport asset_report_;
    StoryPlayer story_;
    std::vector<std::string> default_text_;
    std::string game_version_;
    std::string language_locale_;
    SaveSystem save_;
    InputState input_;
    FrameState frame_;
    std::vector<WorldMap> maps_;
    std::vector<WorldArchive> worlds_;
    std::array<bool, 3> map_ready_{};
    std::array<bool, 3> world_ready_{};
    std::optional<GameSaveRecord> save_record_;
    std::optional<GameplaySession> gameplay_;
    double elapsed_seconds_ = 0.0;
    double visual_elapsed_seconds_ = 0.0;
    double gameplay_step_accumulator_ = 0.0;
    std::uint8_t input_turn_cooldown_ticks_ = 0;
    bool no_keys_pressed_ = true;
    bool gameplay_action_pending_ = false;
    bool gameplay_suicide_pending_ = false;
    bool player_has_support_ = true;
    std::size_t immediate_progress_applied_count_ = 0;
    std::size_t immediate_save_applied_count_ = 0;
    std::optional<std::uint64_t> world_treasure_save_retry_at_;
    std::uint64_t ending_started_at_ = 0;
    std::uint64_t ending_updated_at_ = 0;
};

}  // namespace dr
