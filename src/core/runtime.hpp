#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "audio/audio_system.hpp"
#include "core/asset_report.hpp"
#include "core/gameplay_session.hpp"
#include "input/input_state.hpp"
#include "render/frame_state.hpp"
#include "save/save_system.hpp"

namespace dr {

class Runtime {
public:
    explicit Runtime(std::filesystem::path resource_root);
    Runtime(std::filesystem::path resource_root, std::filesystem::path save_root);

    void tick(double dt_seconds);
    void on_key_down(int vk_code);
    void on_key_up(int vk_code);

    [[nodiscard]] const FrameState& frame() const;
    [[nodiscard]] std::wstring window_title() const;
    [[nodiscard]] std::wstring status_text() const;

private:
    void handle_press(int vk_code);
    void handle_navigation(int direction);
    void handle_action();
    void enter_world(std::size_t world_index);
    void enter_level(std::size_t level_index);
    void load_active_level();
    [[nodiscard]] bool move_player(MoveDirection direction);
    [[nodiscard]] std::optional<MoveDirection> held_move_direction() const noexcept;
    void set_player_animation(std::uint8_t animation);
    void restore_checkpoint();
    void sync_gameplay_frame();
    void complete_active_level();
    void store_save_record();
    void rebuild_new_game();
    void return_to_menu();
    [[nodiscard]] std::size_t level_count_for_current_world() const;
    [[nodiscard]] std::optional<std::size_t> selected_archive_level() const;
    [[nodiscard]] bool current_level_is_gate() const;
    [[nodiscard]] std::wstring screen_label() const;
    void update_clear_color();
    [[nodiscard]] std::wstring asset_status_label() const;

    AudioSystem audio_;
    AssetReport asset_report_;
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
    double gameplay_step_accumulator_ = 0.0;
    std::uint64_t player_motion_until_tick_ = 0;
    std::optional<MoveDirection> buffered_move_direction_;
    std::optional<MoveDirection> preferred_held_direction_;
};

}  // namespace dr
