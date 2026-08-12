#include "core/runtime.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <sstream>
#include <string_view>
#include <utility>

#include "core/sprite_decoder.hpp"
#include "core/world_archive.hpp"
#include "core/world_map.hpp"

namespace dr {

namespace {

constexpr std::string_view kSaveFileName = "diamond_rush.sav";
constexpr double kGameplayStepSeconds = 1.0 / 12.0;

std::filesystem::path default_save_root() {
#if defined(_MSC_VER)
    char* local_app_data = nullptr;
    std::size_t value_size = 0;
    if (_dupenv_s(&local_app_data, &value_size, "LOCALAPPDATA") == 0 &&
        local_app_data != nullptr) {
        const std::filesystem::path root(local_app_data);
        std::free(local_app_data);
        return root / "DiamondRushPort";
    }
#else
    if (const char* local_app_data = std::getenv("LOCALAPPDATA")) {
        return std::filesystem::path(local_app_data) / "DiamondRushPort";
    }
#endif
    return std::filesystem::current_path() / "save";
}

const wchar_t* world_name(std::size_t index) {
    switch (index) {
    case 0:
        return L"Angkor Wat";
    case 1:
        return L"Scotland";
    case 2:
        return L"Tibet";
    default:
        return L"Unknown world";
    }
}

} // namespace

Runtime::Runtime(std::filesystem::path resource_root)
    : Runtime(std::move(resource_root), default_save_root()) {}

Runtime::Runtime(std::filesystem::path resource_root, std::filesystem::path save_root)
    : asset_report_(inspect_assets(std::move(resource_root))),
      save_(std::move(save_root)),
      maps_(3),
      worlds_(3) {
    frame_.menu.screen = ScreenState::Title;
    if (!asset_report_.found) {
        update_clear_color();
        return;
    }

    std::string decode_error;
    frame_.ui_sprite = load_first_ui_sprite(asset_report_.root, decode_error);
    if (!frame_.ui_sprite && !decode_error.empty()) {
        asset_report_.errors.push_back("ui.f[0] decode: " + decode_error);
    }

    constexpr std::array<std::string_view, 11> kGameSpritePacks{
        "ui.f", "0.f", "1.f", "2.f", "cm.f",
        "gen0.f", "gen1.f", "gen2.f", "gen3.f", "gen4.f", "o.f"};
    for (const auto pack_name : kGameSpritePacks) {
        std::string pack_error;
        auto pack = load_sprite_pack(
            asset_report_.root,
            std::string(pack_name),
            pack_error);
        if (pack) {
            frame_.sprite_packs.push_back(std::move(*pack));
        } else if (!pack_error.empty()) {
            asset_report_.errors.push_back(pack_error);
        }
    }

    for (std::size_t world = 0; world < 3; ++world) {
        std::string map_error;
        const auto map = load_world_map(
            asset_report_.root / ("map_" + std::string(world == 0 ? "angkor" : world == 1 ? "scotland" : "tibet") + ".out"),
            map_error);
        if (map) {
            maps_[world] = *map;
            map_ready_[world] = true;
        } else {
            asset_report_.errors.push_back("map decode: " + map_error);
        }

        std::string world_error;
        const auto archive = load_world_archive(
            asset_report_.root / ("w" + std::to_string(world) + ".bin"),
            world_error);
        if (archive) {
            worlds_[world] = *archive;
            world_ready_[world] = true;
        } else {
            asset_report_.errors.push_back("world decode: " + world_error);
        }
    }

    if (map_ready_[0]) {
        frame_.world_map = maps_.front();
    }
    if (world_ready_[0] && !worlds_.front().levels.empty()) {
        frame_.first_level = worlds_.front().levels.front();
    }

    const bool all_resources_ready =
        std::all_of(map_ready_.begin(), map_ready_.end(), [](bool ready) { return ready; }) &&
        std::all_of(world_ready_.begin(), world_ready_.end(), [](bool ready) { return ready; });
    if (all_resources_ready) {
        std::string save_error;
        save_record_ = build_new_game_save(worlds_, maps_, save_error);
        if (!save_record_) {
            asset_report_.errors.push_back("save initialization: " + save_error);
        } else {
            std::string parse_error;
            const auto parsed = parse_game_save(save_record_->bytes, parse_error);
            if (!parsed) {
                save_record_.reset();
                asset_report_.errors.push_back("save validation: " + parse_error);
            } else {
                std::string load_error;
                const auto stored_bytes = save_.load(kSaveFileName, load_error);
                if (stored_bytes) {
                    std::string stored_parse_error;
                    const auto stored_record = parse_game_save(*stored_bytes, stored_parse_error);
                    if (stored_record) {
                        save_record_ = stored_record;
                    } else {
                        save_record_.reset();
                        asset_report_.errors.push_back("stored save validation: " + stored_parse_error);
                    }
                } else if (!load_error.empty()) {
                    save_record_.reset();
                    asset_report_.errors.push_back("stored save load: " + load_error);
                } else {
                    std::string store_error;
                    if (!save_.store(kSaveFileName, *save_record_, store_error)) {
                        asset_report_.errors.push_back("save creation: " + store_error);
                    }
                }
            }
        }
    }
    frame_.menu.save_ready = save_record_.has_value();
    if (save_record_ && save_record_->bytes.size() >= 8) {
        frame_.menu.total_collected = static_cast<std::size_t>(
            save_record_->bytes[4] | (save_record_->bytes[5] << 8));
    }
    update_clear_color();
}

void Runtime::tick(double dt_seconds) {
    const auto clamped_dt = std::clamp(dt_seconds, 0.0, 0.25);
    elapsed_seconds_ += clamped_dt;
    frame_.menu.visual_tick = static_cast<std::uint64_t>(
        elapsed_seconds_ / kGameplayStepSeconds);
    if (frame_.menu.player_animation >= 4 &&
        frame_.menu.visual_tick >= player_motion_until_tick_ &&
        frame_.menu.player_motion_ticks == 0 &&
        !frame_.menu.player_entering &&
        !frame_.menu.player_exiting &&
        !frame_.menu.player_opening_chest &&
        frame_.menu.player_hurt_ticks == 0 &&
        frame_.menu.player_crush_ticks == 0) {
        set_player_animation(static_cast<std::uint8_t>(
            frame_.menu.player_facing - 1));
    }
    if (frame_.menu.screen == ScreenState::Game && gameplay_) {
        gameplay_step_accumulator_ += clamped_dt;
        while (gameplay_step_accumulator_ >= kGameplayStepSeconds) {
            gameplay_step_accumulator_ -= kGameplayStepSeconds;
            const auto result = gameplay_->step();
            sync_gameplay_frame();
            if (result == MoveResult::Completed) {
                complete_active_level();
                break;
            }
            if (result == MoveResult::Died) {
                frame_.menu.screen = ScreenState::GameOver;
                frame_.menu.selected_item = 0;
                break;
            }
            if (gameplay_->player_motion_ticks() == 0 &&
                !gameplay_->entering() && !gameplay_->exiting() &&
                !gameplay_->chest_opening()) {
                const auto next_move = buffered_move_direction_
                    ? buffered_move_direction_
                    : held_move_direction();
                if (next_move) {
                    buffered_move_direction_.reset();
                    static_cast<void>(move_player(*next_move));
                }
            }
        }
        frame_.menu.gameplay_step_fraction = static_cast<float>(std::clamp(
            gameplay_step_accumulator_ / kGameplayStepSeconds,
            0.0,
            1.0));
    } else {
        frame_.menu.gameplay_step_fraction = 0.0f;
    }
    update_clear_color();
}

void Runtime::on_key_down(int vk_code) {
    switch (vk_code) {
    case 0x25:
        if (!input_.left) {
            preferred_held_direction_ = MoveDirection::Left;
            handle_press(vk_code);
        }
        input_.left = true;
        break;
    case 0x27:
        if (!input_.right) {
            preferred_held_direction_ = MoveDirection::Right;
            handle_press(vk_code);
        }
        input_.right = true;
        break;
    case 0x26:
        if (!input_.up) {
            preferred_held_direction_ = MoveDirection::Up;
            handle_press(vk_code);
        }
        input_.up = true;
        break;
    case 0x28:
        if (!input_.down) {
            preferred_held_direction_ = MoveDirection::Down;
            handle_press(vk_code);
        }
        input_.down = true;
        break;
    case 0x20:
    case 0x0D:
        if (!input_.action) {
            handle_press(vk_code);
        }
        input_.action = true;
        break;
    case 0x1B:
        if (!input_.back) {
            handle_press(vk_code);
        }
        input_.back = true;
        break;
    default:
        break;
    }
}

void Runtime::on_key_up(int vk_code) {
    switch (vk_code) {
    case 0x25:
        input_.left = false;
        break;
    case 0x27:
        input_.right = false;
        break;
    case 0x26:
        input_.up = false;
        break;
    case 0x28:
        input_.down = false;
        break;
    case 0x20:
    case 0x0D:
        input_.action = false;
        break;
    case 0x1B:
        input_.back = false;
        break;
    default:
        break;
    }
}

void Runtime::handle_press(int vk_code) {
    if (vk_code == 0x1B) {
        auto& menu = frame_.menu;
        if (menu.screen == ScreenState::Game) {
            menu.selected_item = 0;
            menu.screen = ScreenState::Pause;
        } else if (menu.screen == ScreenState::Pause) {
            menu.screen = ScreenState::Game;
        } else if (menu.screen == ScreenState::GameOver) {
            restore_checkpoint();
        } else if (menu.screen == ScreenState::Options) {
            menu.screen = ScreenState::MainMenu;
            menu.selected_item = 2;
        } else if (menu.screen == ScreenState::LevelPreview) {
            menu.screen = ScreenState::LevelSelect;
            menu.selected_item = menu.level_index;
        } else if (menu.screen == ScreenState::LevelSelect) {
            menu.screen = ScreenState::WorldSelect;
            menu.selected_item = menu.world_index;
            frame_.active_level.reset();
        } else if (menu.screen == ScreenState::WorldSelect) {
            menu.screen = ScreenState::MainMenu;
            menu.selected_item = 0;
            frame_.active_map.reset();
        } else if (menu.screen != ScreenState::Title) {
            return_to_menu();
        }
        return;
    }

    if (vk_code == 0x25 || vk_code == 0x27 || vk_code == 0x26 || vk_code == 0x28) {
        if (frame_.menu.screen == ScreenState::Game && gameplay_) {
            const auto direction = vk_code == 0x25 ? MoveDirection::Left :
                vk_code == 0x27 ? MoveDirection::Right :
                vk_code == 0x26 ? MoveDirection::Up : MoveDirection::Down;
            buffered_move_direction_ = direction;
            if (move_player(direction)) {
                buffered_move_direction_.reset();
            }
            return;
        }
        const int direction = vk_code == 0x26 || vk_code == 0x25 ? -1 : 1;
        handle_navigation(direction);
        return;
    }
    if (vk_code == 0x20 || vk_code == 0x0D) {
        handle_action();
    }
}

void Runtime::handle_navigation(int direction) {
    auto& menu = frame_.menu;
    switch (menu.screen) {
    case ScreenState::Title:
        return;
    case ScreenState::MainMenu:
        menu.selected_item = static_cast<std::size_t>(
            (static_cast<int>(menu.selected_item) + direction + 4) % 4);
        break;
    case ScreenState::WorldSelect:
        menu.selected_item = static_cast<std::size_t>(
            (static_cast<int>(menu.selected_item) + direction + 3) % 3);
        break;
    case ScreenState::LevelSelect: {
        const auto count = level_count_for_current_world();
        if (count != 0) {
            menu.level_index = static_cast<std::size_t>(
                (static_cast<int>(menu.level_index) + direction + static_cast<int>(count)) %
                static_cast<int>(count));
            menu.archive_level_index = selected_archive_level().value_or(0);
        }
        break;
    }
    case ScreenState::LevelPreview:
        if (direction != 0) {
            menu.selected_item = static_cast<std::size_t>(
                (static_cast<int>(menu.selected_item) + direction + 2) % 2);
        }
        break;
    case ScreenState::Pause:
        menu.selected_item = static_cast<std::size_t>(
            (static_cast<int>(menu.selected_item) + direction + 4) % 4);
        break;
    case ScreenState::LevelComplete:
    case ScreenState::GameOver:
        break;
    case ScreenState::Options:
        menu.selected_item = static_cast<std::size_t>(
            (static_cast<int>(menu.selected_item) + direction + 2) % 2);
        break;
    case ScreenState::Game:
        break;
    }
}

void Runtime::handle_action() {
    auto& menu = frame_.menu;
    switch (menu.screen) {
    case ScreenState::Title:
        menu.screen = ScreenState::MainMenu;
        menu.selected_item = 0;
        break;
    case ScreenState::MainMenu:
        if (menu.selected_item == 0) {
            if (!menu.save_ready) {
                return;
            }
            menu.screen = ScreenState::WorldSelect;
            menu.selected_item = menu.world_index;
        } else if (menu.selected_item == 1) {
            rebuild_new_game();
            if (menu.save_ready) {
                menu.screen = ScreenState::WorldSelect;
                menu.selected_item = 0;
            }
        } else if (menu.selected_item == 2) {
            menu.screen = ScreenState::Options;
            menu.selected_item = 0;
        } else {
            menu.exit_requested = true;
        }
        break;
    case ScreenState::WorldSelect:
        enter_world(menu.selected_item);
        break;
    case ScreenState::LevelSelect:
        enter_level(menu.level_index);
        break;
    case ScreenState::LevelPreview:
        if (menu.selected_item == 0) {
            load_active_level();
        } else {
            menu.screen = ScreenState::LevelSelect;
            menu.selected_item = menu.level_index;
        }
        break;
    case ScreenState::Game:
        menu.screen = ScreenState::Pause;
        menu.selected_item = 0;
        break;
    case ScreenState::Pause:
        if (menu.selected_item == 0) {
            menu.screen = ScreenState::Game;
        } else if (menu.selected_item == 1) {
            restore_checkpoint();
        } else if (menu.selected_item == 2) {
            gameplay_.reset();
            menu.screen = ScreenState::LevelPreview;
            menu.selected_item = 0;
        } else {
            return_to_menu();
        }
        break;
    case ScreenState::LevelComplete:
        gameplay_.reset();
        menu.screen = ScreenState::LevelSelect;
        menu.selected_item = menu.level_index;
        frame_.active_level.reset();
        break;
    case ScreenState::GameOver:
        restore_checkpoint();
        break;
    case ScreenState::Options:
        if (menu.selected_item == 0) {
            menu.sound_enabled = !menu.sound_enabled;
            audio_.set_enabled(menu.sound_enabled);
        } else {
            menu.screen = ScreenState::MainMenu;
            menu.selected_item = 2;
        }
        break;
    }
}

void Runtime::enter_world(std::size_t world_index) {
    if (world_index >= worlds_.size() || world_index >= maps_.size() ||
        !world_ready_[world_index] || !map_ready_[world_index]) {
        return;
    }
    frame_.active_map = maps_[world_index];
    frame_.menu.world_index = world_index;
    frame_.menu.level_index = 0;
    frame_.menu.archive_level_index = selected_archive_level().value_or(0);
    frame_.menu.selected_item = 0;
    frame_.menu.screen = ScreenState::LevelSelect;
}

void Runtime::enter_level(std::size_t level_index) {
    if (level_index >= level_count_for_current_world()) {
        return;
    }
    frame_.menu.level_index = level_index;
    const auto archive_level = selected_archive_level();
    if (!archive_level) {
        return;
    }
    frame_.menu.archive_level_index = *archive_level;
    frame_.active_level = worlds_[frame_.menu.world_index].levels[*archive_level];
    frame_.menu.selected_item = 0;
    frame_.menu.screen = ScreenState::LevelPreview;
}

void Runtime::load_active_level() {
    const auto archive_level = selected_archive_level();
    if (!archive_level || frame_.menu.world_index >= worlds_.size()) {
        return;
    }
    auto level = worlds_[frame_.menu.world_index].levels[*archive_level];
    if (save_record_ && frame_.menu.world_index < save_record_->worlds.size() &&
        *archive_level < save_record_->worlds[frame_.menu.world_index].levels.size()) {
        const auto& saved_level =
            save_record_->worlds[frame_.menu.world_index].levels[*archive_level];
        for (std::uint16_t y = 0; y < level.height; ++y) {
            for (std::uint16_t x = 0; x < level.width; ++x) {
                const auto index = static_cast<std::size_t>(x) +
                    static_cast<std::size_t>(y) * level.width;
                const auto trigger = level.trigger_tiles[index] & 0xff;
                if (trigger != 14 && trigger != 33) {
                    continue;
                }
                const auto coordinate = std::pair{
                    static_cast<std::uint8_t>(x),
                    static_cast<std::uint8_t>(y)};
                const bool marker_remaining = coordinate !=
                        std::pair<std::uint8_t, std::uint8_t>{
                            static_cast<std::uint8_t>(0),
                            static_cast<std::uint8_t>(0)} &&
                    std::find(
                            saved_level.marker_positions.begin(),
                            saved_level.marker_positions.end(),
                            coordinate) != saved_level.marker_positions.end();
                if (!marker_remaining &&
                    level.base_tiles[index] < 80) {
                    level.base_tiles[index] = 0xff;
                    level.state_tiles[index] = -1;
                    level.trigger_tiles[index] = (255 << 8) | trigger;
                }
            }
        }
    }
    gameplay_.emplace(std::move(level), true);
    gameplay_step_accumulator_ = 0.0;
    buffered_move_direction_.reset();
    preferred_held_direction_.reset();
    frame_.menu.player_facing = 1;
    set_player_animation(0);
    player_motion_until_tick_ = 0;
    sync_gameplay_frame();
    frame_.menu.screen = ScreenState::Game;
}

bool Runtime::move_player(MoveDirection direction) {
    if (!gameplay_) {
        return false;
    }
    if (gameplay_->player_motion_ticks() > 0 ||
        gameplay_->entering() || gameplay_->exiting() ||
        gameplay_->chest_opening()) {
        return false;
    }
    const auto result = gameplay_->move(direction);
    const auto facing = direction == MoveDirection::Up ? 1u :
        direction == MoveDirection::Right ? 2u :
        direction == MoveDirection::Down ? 3u : 4u;
    frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
    if (result == MoveResult::Pushed) {
        set_player_animation(direction == MoveDirection::Right ? 8u : 9u);
        player_motion_until_tick_ = frame_.menu.visual_tick + 5;
    } else if (result == MoveResult::Moved || result == MoveResult::Collected ||
               result == MoveResult::Completed) {
        set_player_animation(static_cast<std::uint8_t>(facing + 3u));
        player_motion_until_tick_ = frame_.menu.visual_tick + 5;
    } else if (result == MoveResult::Damaged) {
        set_player_animation(10);
        player_motion_until_tick_ = frame_.menu.visual_tick + 5;
    } else if (result == MoveResult::Blocked) {
        set_player_animation(static_cast<std::uint8_t>(facing - 1u));
        player_motion_until_tick_ = 0;
    }
    frame_.menu.last_move_blocked = result == MoveResult::Blocked;
    sync_gameplay_frame();
    if (result == MoveResult::Completed) {
        complete_active_level();
    } else if (result == MoveResult::Died) {
        frame_.menu.screen = ScreenState::GameOver;
        frame_.menu.selected_item = 0;
    }
    return true;
}

std::optional<MoveDirection> Runtime::held_move_direction() const noexcept {
    if (preferred_held_direction_) {
        const auto held = *preferred_held_direction_;
        if ((held == MoveDirection::Left && input_.left) ||
            (held == MoveDirection::Right && input_.right) ||
            (held == MoveDirection::Up && input_.up) ||
            (held == MoveDirection::Down && input_.down)) {
            return held;
        }
    }
    if (input_.left) {
        return MoveDirection::Left;
    }
    if (input_.right) {
        return MoveDirection::Right;
    }
    if (input_.up) {
        return MoveDirection::Up;
    }
    if (input_.down) {
        return MoveDirection::Down;
    }
    return std::nullopt;
}

void Runtime::restore_checkpoint() {
    if (!gameplay_) {
        load_active_level();
        return;
    }
    gameplay_->restore_checkpoint();
    gameplay_step_accumulator_ = 0.0;
    buffered_move_direction_.reset();
    preferred_held_direction_.reset();
    frame_.menu.last_move_blocked = false;
    sync_gameplay_frame();
    frame_.menu.screen = ScreenState::Game;
    frame_.menu.selected_item = 0;
}

void Runtime::sync_gameplay_frame() {
    if (!gameplay_) {
        return;
    }
    frame_.active_level = gameplay_->level();
    frame_.menu.player_x = gameplay_->player_x();
    frame_.menu.player_y = gameplay_->player_y();
    frame_.menu.collected = gameplay_->diamonds_collected();
    frame_.menu.level_collectibles = gameplay_->diamond_total();
    frame_.menu.special_collected = gameplay_->special_collectibles_collected();
    frame_.menu.special_total = gameplay_->special_collectible_total();
    frame_.menu.player_health = gameplay_->health();
    frame_.menu.player_max_health = GameplaySession::kMaxHealth;
    frame_.menu.player_lives = gameplay_->lives();
    frame_.menu.gold_keys = gameplay_->gold_keys();
    frame_.menu.silver_keys = gameplay_->silver_keys();
    frame_.menu.player_invulnerability_ticks = gameplay_->invulnerability_ticks();
    frame_.menu.player_hurt_ticks = gameplay_->hurt_ticks();
    frame_.menu.player_crush_ticks = gameplay_->crush_ticks();
    frame_.menu.player_motion_ticks = gameplay_->player_motion_ticks();
    frame_.menu.player_motion_direction = gameplay_->player_motion_direction();
    frame_.menu.player_entering = gameplay_->entering();
    frame_.menu.player_exiting = gameplay_->exiting();
    frame_.menu.player_opening_chest = gameplay_->chest_opening();
    frame_.menu.player_searching_chest = gameplay_->chest_searching();
    frame_.menu.player_displaying_chest_reward = gameplay_->chest_displaying_reward();
    frame_.menu.chest_action_ticks = gameplay_->chest_action_ticks();
    frame_.menu.chest_reward_base = gameplay_->chest_reward_base();
    frame_.object_motions = gameplay_->object_motions();
    frame_.gameplay_effects = gameplay_->effects();
    if (frame_.menu.player_hurt_ticks > 0) {
        set_player_animation(10);
    } else if (frame_.menu.player_crush_ticks > 0) {
        set_player_animation(11);
    } else if (frame_.menu.player_entering || frame_.menu.player_exiting) {
        const auto direction = gameplay_->transition_direction();
        const auto facing = direction == MoveDirection::Up ? 1u :
            direction == MoveDirection::Right ? 2u :
            direction == MoveDirection::Down ? 3u : 4u;
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
        set_player_animation(static_cast<std::uint8_t>(facing + 3u));
    } else if (frame_.menu.player_searching_chest) {
        set_player_animation(40);
    } else if (frame_.menu.player_displaying_chest_reward) {
        set_player_animation(47);
    }

    frame_.menu.compass_dx = 0;
    frame_.menu.compass_dy = 0;
    const auto& level = gameplay_->level();
    const auto find_target = [&](int wanted_trigger) {
        int best_distance = std::numeric_limits<int>::max();
        int best_dx = 0;
        int best_dy = 0;
        for (std::uint16_t y = 0; y < level.height; ++y) {
            for (std::uint16_t x = 0; x < level.width; ++x) {
                const auto tile = static_cast<std::size_t>(x) +
                    static_cast<std::size_t>(y) * level.width;
                if ((level.trigger_tiles[tile] & 0xff) != wanted_trigger) {
                    continue;
                }
                const auto dx = static_cast<int>(x) - static_cast<int>(frame_.menu.player_x);
                const auto dy = static_cast<int>(y) - static_cast<int>(frame_.menu.player_y);
                const auto distance = std::abs(dx) + std::abs(dy);
                if (distance == 0 || distance >= best_distance) {
                    continue;
                }
                best_distance = distance;
                best_dx = dx;
                best_dy = dy;
            }
        }
        if (best_distance == std::numeric_limits<int>::max()) {
            return false;
        }
        frame_.menu.compass_dx = static_cast<std::int8_t>(
            std::clamp(best_dx, -127, 127));
        frame_.menu.compass_dy = static_cast<std::int8_t>(
            std::clamp(best_dy, -127, 127));
        return true;
    };
    if (!find_target(4)) {
        static_cast<void>(find_target(5));
    }
}

void Runtime::set_player_animation(std::uint8_t animation) {
    if (frame_.menu.player_animation == animation) {
        return;
    }
    frame_.menu.player_animation = animation;
    frame_.menu.player_animation_started_at = frame_.menu.visual_tick;
}

void Runtime::complete_active_level() {
    if (!gameplay_ || !save_record_ ||
        frame_.menu.world_index >= save_record_->worlds.size()) {
        frame_.menu.screen = ScreenState::LevelComplete;
        return;
    }
    const auto archive_level = selected_archive_level();
    if (!archive_level ||
        *archive_level >= save_record_->worlds[frame_.menu.world_index].levels.size()) {
        frame_.menu.screen = ScreenState::LevelComplete;
        return;
    }

    const auto before_diamonds = save_record_->bytes.size() >= 8
        ? static_cast<std::size_t>(save_record_->bytes[4] | (save_record_->bytes[5] << 8))
        : 0;
    std::string progress_error;
    if (!apply_level_progress(
            *save_record_,
            frame_.menu.world_index,
            *archive_level,
            gameplay_->processed_markers(),
            gameplay_->special_collectible_markers(),
            gameplay_->diamonds_collected(),
            progress_error)) {
        frame_.menu.save_ready = false;
        frame_.menu.screen = ScreenState::LevelComplete;
        return;
    }
    const auto after_diamonds = static_cast<std::size_t>(
        save_record_->bytes[4] | (save_record_->bytes[5] << 8));
    frame_.menu.total_collected += after_diamonds - before_diamonds;
    store_save_record();
    frame_.menu.screen = ScreenState::LevelComplete;
    frame_.menu.selected_item = 0;
}

void Runtime::store_save_record() {
    if (!save_record_) {
        return;
    }
    std::string store_error;
    frame_.menu.save_ready = save_.store(kSaveFileName, *save_record_, store_error);
}

void Runtime::rebuild_new_game() {
    if (!std::all_of(map_ready_.begin(), map_ready_.end(), [](bool ready) { return ready; }) ||
        !std::all_of(world_ready_.begin(), world_ready_.end(), [](bool ready) { return ready; })) {
        return;
    }
    std::string error;
    save_record_ = build_new_game_save(worlds_, maps_, error);
    frame_.menu.save_ready = save_record_.has_value();
    if (save_record_) {
        frame_.menu.total_collected = 0;
        frame_.menu.world_index = 0;
        frame_.menu.level_index = 0;
        frame_.menu.archive_level_index = 0;
        std::string store_error;
        if (!save_.store(kSaveFileName, *save_record_, store_error)) {
            frame_.menu.save_ready = false;
        }
    }
}

void Runtime::return_to_menu() {
    frame_.menu.screen = ScreenState::MainMenu;
    frame_.menu.selected_item = 0;
    frame_.active_level.reset();
    frame_.active_map.reset();
    gameplay_.reset();
}

std::size_t Runtime::level_count_for_current_world() const {
    if (frame_.menu.world_index >= maps_.size() || !map_ready_[frame_.menu.world_index]) {
        return 0;
    }
    return maps_[frame_.menu.world_index].nodes.size();
}

std::optional<std::size_t> Runtime::selected_archive_level() const {
    if (frame_.menu.world_index >= maps_.size() ||
        frame_.menu.world_index >= worlds_.size() ||
        !map_ready_[frame_.menu.world_index] || !world_ready_[frame_.menu.world_index] ||
        frame_.menu.level_index >= maps_[frame_.menu.world_index].nodes.size()) {
        return std::nullopt;
    }
    const auto& node = maps_[frame_.menu.world_index].nodes[frame_.menu.level_index];
    const auto archive_level = static_cast<std::size_t>(node.value);
    if (archive_level >= worlds_[frame_.menu.world_index].levels.size()) {
        return std::nullopt;
    }
    return archive_level;
}

bool Runtime::current_level_is_gate() const {
    if (frame_.menu.world_index >= maps_.size() || !map_ready_[frame_.menu.world_index] ||
        frame_.menu.level_index >= maps_[frame_.menu.world_index].nodes.size()) {
        return false;
    }
    return maps_[frame_.menu.world_index].nodes[frame_.menu.level_index].kind == 1;
}

const FrameState& Runtime::frame() const {
    return frame_;
}

std::wstring Runtime::window_title() const {
    std::wstringstream ss;
    ss << L"Diamond Rush Port | " << screen_label()
       << L" | " << asset_status_label();
    if (frame_.menu.screen == ScreenState::Game) {
        ss << L" | arrows move | Esc pause";
    }
    return ss.str();
}

std::wstring Runtime::status_text() const {
    std::wstringstream ss;
    ss << L"Diamond Rush\n";
    switch (frame_.menu.screen) {
    case ScreenState::Title:
        ss << L"\nA native reconstruction of the S40 adventure.\n\nPress Enter to begin";
        break;
    case ScreenState::MainMenu:
        ss << L"\nMAIN MENU\n\n";
        ss << (frame_.menu.selected_item == 0 ? L"> " : L"  ") << L"Play\n";
        ss << (frame_.menu.selected_item == 1 ? L"> " : L"  ") << L"New game\n";
        ss << (frame_.menu.selected_item == 2 ? L"> " : L"  ") << L"Options\n";
        ss << (frame_.menu.selected_item == 3 ? L"> " : L"  ") << L"Quit\n\n";
        ss << L"Arrow keys select   Enter confirms";
        break;
    case ScreenState::WorldSelect:
        ss << L"\nSELECT WORLD\n\n";
        for (std::size_t index = 0; index < 3; ++index) {
            ss << (frame_.menu.selected_item == index ? L"> " : L"  ")
               << world_name(index) << L"\n";
        }
        ss << L"\nEnter opens the world   Esc returns";
        break;
    case ScreenState::LevelSelect: {
        ss << L"\n" << world_name(frame_.menu.world_index) << L"  |  SELECT LEVEL\n\n";
        const auto archive_level = selected_archive_level();
        ss << L"Map node " << frame_.menu.level_index + 1 << L" / "
           << level_count_for_current_world();
        if (archive_level) {
            ss << L"\nLevel " << *archive_level + 1;
        }
        if (current_level_is_gate()) {
            ss << L"\nGate challenge";
        } else {
            ss << L"\nReady";
        }
        ss << L"\n\nUp/Down changes level   Enter previews   Esc returns";
        break;
    }
    case ScreenState::LevelPreview: {
        const auto level = selected_archive_level();
        if (!level) {
            ss << L"\nInvalid map node";
            break;
        }
        const auto& archive = worlds_[frame_.menu.world_index];
        const auto& selected = archive.levels[*level];
        const auto summary = summarize_world_level(selected);
        ss << L"\n" << world_name(frame_.menu.world_index) << L"  |  LEVEL " << *level + 1 << L"\n\n"
           << selected.width << L" x " << selected.height << L" tiles\n"
           << L"Collectibles: " << summary.collectible_tiles << L"\n"
           << L"Markers: " << summary.marker_tiles << L"\n\n"
           << (frame_.menu.selected_item == 0 ? L"> " : L"  ") << L"Start level\n"
           << (frame_.menu.selected_item == 1 ? L"> " : L"  ") << L"Back\n\n"
           << L"Enter confirms   Esc returns";
        break;
    }
    case ScreenState::Game:
        if (frame_.active_level) {
            ss << L"\n" << world_name(frame_.menu.world_index) << L"  |  LEVEL "
               << selected_archive_level().value_or(0) + 1 << L"\n\n"
               << L"Native gameplay core\n"
               << L"Player tile: (" << frame_.menu.player_x << L", "
               << frame_.menu.player_y << L")\n"
               << L"Collectibles: " << frame_.menu.collected << L" / "
               << frame_.menu.level_collectibles << L"\n\n"
               << (frame_.menu.last_move_blocked ? L"Blocked\n" : L"")
               << L"Arrow keys move the player\n"
               << L"Esc pauses the level";
        }
        break;
    case ScreenState::Pause:
        ss << L"\nPAUSED\n\n"
           << (frame_.menu.selected_item == 0 ? L"> " : L"  ") << L"Resume\n"
           << (frame_.menu.selected_item == 1 ? L"> " : L"  ") << L"Restart checkpoint\n"
           << (frame_.menu.selected_item == 2 ? L"> " : L"  ") << L"Level preview\n"
           << (frame_.menu.selected_item == 3 ? L"> " : L"  ") << L"Main menu\n\n"
           << L"Enter confirms   Esc resumes";
        break;
    case ScreenState::LevelComplete:
        ss << L"\nLEVEL COMPLETE\n\n"
           << L"Diamonds collected: " << frame_.menu.collected << L" / "
           << frame_.menu.level_collectibles << L"\n\n"
           << L"Press Enter to return to the world map";
        break;
    case ScreenState::GameOver:
        ss << L"\nGAME OVER\n\n"
           << L"Press Enter to restart the level\n"
           << L"Esc also restarts";
        break;
    case ScreenState::Options:
        ss << L"\nOPTIONS\n\n"
           << (frame_.menu.selected_item == 0 ? L"> " : L"  ") << L"Sound: "
           << (frame_.menu.sound_enabled ? L"On" : L"Off") << L"\n"
           << (frame_.menu.selected_item == 1 ? L"> " : L"  ") << L"Back\n\n"
           << L"Enter changes the selected option";
        break;
    }
    return ss.str();
}

void Runtime::update_clear_color() {
    const auto screen = frame_.menu.screen;
    std::uint32_t color = 0x162536;
    if (screen == ScreenState::Title) {
        color = 0x0B1726;
    } else if (screen == ScreenState::Game) {
        color = 0x1B2838;
    } else if (screen == ScreenState::GameOver) {
        color = 0x281B1B;
    } else if (screen == ScreenState::LevelPreview) {
        color = 0x202B35;
    }
    const auto pulse = static_cast<std::uint32_t>(
        (std::sin(elapsed_seconds_ * 1.5) + 1.0) * 2.0);
    frame_.clear_color = color + (pulse << 16);
}

std::wstring Runtime::asset_status_label() const {
    if (!asset_report_.found) {
        return L"assets missing";
    }
    if (!asset_report_.errors.empty()) {
        return L"assets partial";
    }
    return L"assets ready";
}

std::wstring Runtime::screen_label() const {
    switch (frame_.menu.screen) {
    case ScreenState::Title: return L"title";
    case ScreenState::MainMenu: return L"menu";
    case ScreenState::WorldSelect: return L"world select";
    case ScreenState::LevelSelect: return L"level select";
    case ScreenState::LevelPreview: return L"level preview";
    case ScreenState::Game: return L"game";
    case ScreenState::Pause: return L"pause";
    case ScreenState::LevelComplete: return L"level complete";
    case ScreenState::GameOver: return L"game over";
    case ScreenState::Options: return L"options";
    }
    return L"unknown";
}

} // namespace dr
