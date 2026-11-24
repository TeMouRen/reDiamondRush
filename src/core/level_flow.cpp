#include "core/runtime.hpp"

#include <algorithm>
#include <cstdlib>
#include <span>
#include <string_view>
#include <utility>

namespace dr {

namespace {

constexpr std::string_view kSaveFileName = "diamond_rush.sav";

bool is_treasure_level(std::size_t world_index, std::size_t level_index) noexcept {
    return (world_index == 0 && level_index == 8) ||
        (world_index == 1 && level_index == 9) ||
        (world_index == 2 && level_index == 10);
}

const WorldMapNode* linked_node(const WorldMap& map, const WorldMapLink& link) {
    const auto node = std::find_if(map.nodes.begin(), map.nodes.end(),
        [&](const WorldMapNode& candidate) { return candidate.x == link.x && candidate.y == link.y; });
    return node == map.nodes.end() ? nullptr : &*node;
}

bool unlock_level(GameSaveRecord& save, std::size_t world_index, std::size_t level) {
    auto& world = save.worlds[world_index];
    if (level >= world.levels.size() || (world.levels[level].flags & SavedLevel::unlocked_flag)) {
        return false;
    }
    auto& flags = world.levels[level].flags;
    flags |= SavedLevel::unlocked_flag;
    save.bytes[world.level_offsets[level] + 2] = flags;
    return true;
}

std::optional<std::size_t> next_node_after_clear(const WorldMap& map, const WorldMapNode& node) {
    if (node.value == 0 || node.links.size() > 1) {
        for (const auto& link : node.links) {
            const auto* next = linked_node(map, link);
            if (next && next->value == node.value + 1) {
                return static_cast<std::size_t>(next - map.nodes.data());
            }
        }
    }
    return std::nullopt;
}

void restore_legacy_unlocks(GameSaveRecord& save, const std::vector<WorldMap>& maps) {
    for (std::size_t w = 0; w < std::min(maps.size(), save.worlds.size()); ++w) {
        const auto& map = maps[w];
        const auto& levels = save.worlds[w].levels;
        if (std::any_of(levels.begin(), levels.end(), [](const SavedLevel& level) {
                return (level.flags & SavedLevel::unlocked_flag) != 0;
            })) {
            continue;
        }
        for (const auto& node : map.nodes) {
            if (node.value >= levels.size() || !(levels[node.value].flags & SavedLevel::cleared_flag)) {
                continue;
            }
            // Older port saves could clear stages out of order. Make each cleared
            // stage reachable by opening its earlier links back to the start.
            for (const auto* route = &node; route && route->value != 0;) {
                unlock_level(save, w, route->value);
                const auto* previous = route;
                route = nullptr;
                for (const auto& link : previous->links) {
                    const auto* neighbor = linked_node(map, link);
                    if (neighbor && neighbor->value < previous->value) {
                        route = neighbor;
                        break;
                    }
                }
            }
            if (const auto next = next_node_after_clear(map, node)) {
                unlock_level(save, w, map.nodes[*next].value);
            }
        }
    }
}

std::uint8_t world_treasure_mask(const GameSaveRecord& save, const std::vector<WorldArchive>& worlds) {
    std::uint8_t mask = save.bytes[2] & 7u;
    // Older port saves cleared the treasure chest coordinate without setting byte 2.
    for (std::size_t w = 0; w < std::min(save.worlds.size(), worlds.size()); ++w) {
        const auto& levels = worlds[w].levels;
        const auto& saved = save.worlds[w].levels;
        for (std::size_t l = 0; l < std::min(levels.size(), saved.size()); ++l) {
            if (!is_treasure_level(w, l)) continue;
            const auto& level = levels[l];
            const auto& markers = saved[l].marker_positions;
            constexpr std::pair<std::uint8_t, std::uint8_t> cleared{};
            if (std::find(markers.begin(), markers.end(), cleared) == markers.end()) continue;
            for (std::size_t i = 0; i < level.base_tiles.size(); ++i) {
                const auto base = level.base_tiles[i];
                const auto trigger = level.trigger_tiles[i] & 0xff;
                if (base < 51 || base > 53 || (trigger != 14 && trigger != 33)) continue;
                const auto coordinate = std::pair{static_cast<std::uint8_t>(i % level.width),
                    static_cast<std::uint8_t>(i / level.width)};
                if (std::find(markers.begin(), markers.end(), coordinate) == markers.end()) {
                    mask |= base == 53 ? 1u : base == 51 ? 2u : 4u;
                }
            }
        }
    }
    return mask;
}

void read_boss_timings(
    std::span<const SpriteAnimation> animations,
    std::vector<std::vector<std::uint8_t>>& durations,
    std::vector<std::vector<std::int16_t>>& y_offsets) {
    durations.reserve(animations.size());
    y_offsets.reserve(animations.size());
    for (const auto& animation : animations) {
        auto& duration = durations.emplace_back();
        auto& y_offset = y_offsets.emplace_back();
        duration.reserve(animation.frames.size());
        y_offset.reserve(animation.frames.size());
        for (const auto& frame : animation.frames) {
            duration.push_back(frame.duration);
            y_offset.push_back(frame.y);
        }
    }
}

} // namespace

bool Runtime::prologue_completed(const GameSaveRecord& save) {
    if (save.bytes.size() > 13 && save.bytes[13] != 0) {
        return true;
    }
    // Older port saves never wrote the demo flag.
    return std::any_of(save.worlds.begin(), save.worlds.end(), [](const SavedWorld& world) {
        return std::any_of(world.levels.begin(), world.levels.end(),
            [](const SavedLevel& level) { return (level.flags & SavedLevel::cleared_flag) != 0; });
    });
}

void Runtime::load_save_record() {
    const bool all_resources_ready =
        std::all_of(map_ready_.begin(), map_ready_.end(), [](bool ready) { return ready; }) &&
        std::all_of(world_ready_.begin(), world_ready_.end(), [](bool ready) { return ready; });
    if (all_resources_ready) {
        std::string load_error;
        const auto stored_bytes = save_.load(kSaveFileName, load_error);
        if (stored_bytes) {
            std::string stored_parse_error;
            auto stored_record = parse_game_save(*stored_bytes, stored_parse_error);
            if (stored_record) {
                restore_legacy_unlocks(*stored_record, maps_);
                save_record_ = std::move(stored_record);
            } else {
                asset_report_.errors.push_back("stored save validation: " + stored_parse_error);
            }
        } else if (!load_error.empty()) {
            asset_report_.errors.push_back("stored save load: " + load_error);
        }
    }
    frame_.menu.save_ready = save_record_.has_value();
    if (save_record_ && save_record_->bytes.size() >= 8) {
        frame_.menu.world_treasure_mask = world_treasure_mask(*save_record_, worlds_);
        frame_.menu.total_collected = static_cast<std::size_t>(
            save_record_->bytes[4] | (save_record_->bytes[5] << 8));
        frame_.menu.total_special_collected = static_cast<std::size_t>(
            save_record_->bytes[6] | (save_record_->bytes[7] << 8));
        frame_.menu.player_lives = save_record_->player_lives;
    }
}

void Runtime::enter_world(std::size_t world_index) {
    if (world_index >= worlds_.size() || world_index >= maps_.size() ||
        !world_ready_[world_index] || !map_ready_[world_index]) {
        return;
    }
    reset_story();
    frame_.menu.story_prologue = false;
    frame_.active_map = maps_[world_index];
    if (save_record_) {
        const auto minimum_tool_state = static_cast<std::uint8_t>(
            world_index == 1 ? 1 : world_index == 2 ? 2 : 0);
        save_record_->tool_state = std::max(
            save_record_->tool_state,
            minimum_tool_state);
        save_record_->bytes[9] = save_record_->tool_state;
    }
    frame_.menu.world_index = world_index;
    frame_.menu.level_index = 0;
    frame_.menu.world_map_facing_left = false;
    frame_.menu.world_map_move.reset();
    frame_.menu.archive_level_index = selected_archive_level().value_or(0);
    frame_.menu.selected_item = 0;
    frame_.menu.screen = ScreenState::LevelSelect;
    sync_world_map_progress();
}

void Runtime::enter_level() {
    const auto archive_level = selected_archive_level();
    if (!archive_level || !frame_.world_level_unlocked(*archive_level)) {
        return;
    }
    frame_.menu.archive_level_index = *archive_level;
    frame_.menu.selected_item = 0;
    load_active_level();
}

void Runtime::load_active_level(bool restarting) {
    const auto archive_level = selected_archive_level();
    if (!archive_level || frame_.menu.world_index >= worlds_.size()) {
        return;
    }
    reset_story();
    std::vector<SpriteAnimation> angkor_animations;
    std::vector<std::vector<std::uint8_t>> bavaria_animation_durations;
    std::vector<std::vector<std::int16_t>> bavaria_animation_y_offsets;
    std::vector<std::vector<std::uint8_t>> tibet_animation_durations;
    std::vector<std::vector<std::int16_t>> tibet_animation_y_offsets;
    const auto load_boss_animations = [&](std::string_view file, std::size_t required,
                                          const std::string& error) -> const std::vector<SpriteAnimation>* {
        const auto pack = std::find_if(frame_.sprite_packs.begin(), frame_.sprite_packs.end(),
            [file](const SpritePack& candidate) { return candidate.file_name == file; });
        if (pack != frame_.sprite_packs.end() && !pack->entries.empty() &&
            pack->entries.front().blob) {
            const auto& animations = pack->entries.front().blob->animations;
            if (animations.size() >= required &&
                std::none_of(animations.begin(), animations.begin() + required,
                    [](const SpriteAnimation& animation) { return animation.frames.empty(); })) {
                return &animations;
            }
        }
        auto& errors = asset_report_.errors;
        if (std::find(errors.begin(), errors.end(), error) == errors.end()) {
            errors.push_back(error);
        }
        return nullptr;
    };
    if (frame_.menu.world_index == 0 && *archive_level == 8) {
        const auto* animations = load_boss_animations("b0.f", 9,
            "Angkor Boss requires b0.f[0] animations 0-8; level was not loaded.");
        if (!animations) return;
        angkor_animations = *animations;
    } else if (frame_.menu.world_index == 1 && *archive_level == 9) {
        const auto* animations = load_boss_animations("b1.f", 14,
            "Bavaria Boss requires b1.f[0] animations 0-13; level was not loaded.");
        if (!animations) return;
        read_boss_timings(*animations, bavaria_animation_durations, bavaria_animation_y_offsets);
    } else if (frame_.menu.world_index == 2 && *archive_level == 10) {
        const auto* animations = load_boss_animations("mm1.f", 15,
            "Tibet Snowman requires mm1.f[0] animations 0-14; level was not loaded.");
        if (!animations) return;
        read_boss_timings(std::span(*animations).first(15),
            tibet_animation_durations, tibet_animation_y_offsets);
    }
    auto level = worlds_[frame_.menu.world_index].levels[*archive_level];
    if (save_record_ && frame_.menu.world_index < save_record_->worlds.size() &&
        *archive_level < save_record_->worlds[frame_.menu.world_index].levels.size()) {
        const auto& saved_level =
            save_record_->worlds[frame_.menu.world_index].levels[*archive_level];
        apply_saved_chest_markers(
            level,
            saved_level,
            is_treasure_level(frame_.menu.world_index, *archive_level));
    }
    const auto saved_max_health = save_record_
        ? save_record_->max_health
        : static_cast<std::uint8_t>(4);
    const auto saved_tool_state = save_record_
        ? save_record_->tool_state
        : static_cast<std::uint8_t>(0);
    // method_85() reloads the board while keeping the live life count and gear.
    const auto* previous_run = restarting && gameplay_ ? &*gameplay_ : nullptr;
    const auto player_lives = previous_run ? previous_run->lives()
        : save_record_ ? save_record_->player_lives : std::uint8_t{5};
    const auto diving_gear = previous_run ? previous_run->diving_gear()
        : save_record_ && save_record_->diving_gear;
    const bool saved_compass = !frame_.menu.story_prologue && save_record_ &&
        prologue_completed(*save_record_);
    gameplay_.emplace(
        std::move(level),
        true,
        saved_max_health,
        saved_tool_state,
        player_lives,
        diving_gear,
        saved_compass,
        std::move(bavaria_animation_durations),
        std::move(bavaria_animation_y_offsets),
        std::move(tibet_animation_durations),
        std::move(tibet_animation_y_offsets),
        std::move(angkor_animations));
    gameplay_->reset_push_hold_counter();
    immediate_progress_applied_count_ = 0;
    immediate_save_applied_count_ = 0;
    gameplay_step_accumulator_ = 0.0;
    frame_.menu.last_move_blocked = false;
    frame_.menu.player_facing = 1;
    set_player_animation(0);
    update_player_pose();
    publish_gameplay_frame();
    play_level_theme();
    frame_.menu.screen = ScreenState::Game;
    frame_.menu.selected_item = 0;
}

void Runtime::start_prologue() {
    if (!story_.ready() || !world_ready_[0] || worlds_[0].levels.size() <= 13) {
        return;
    }
    reset_story();
    frame_.menu.world_index = 0;
    frame_.menu.level_index = 0;
    frame_.menu.archive_level_index = 13;
    frame_.menu.story_prologue = true;
    frame_.active_map = maps_[0];
    frame_.menu.selected_item = 0;
    audio_.stop();
    load_active_level();
}

void Runtime::reset_story() {
    story_.stop();
    frame_.story = {};
    if (gameplay_) {
        gameplay_->set_story_active(false);
    }
    input_ = {};
    gameplay_action_pending_ = false;
    gameplay_suicide_pending_ = false;
    no_keys_pressed_ = true;
    input_turn_cooldown_ticks_ = 0;
}

void Runtime::finish_prologue() {
    // i.bVoid(true) saves the tutorial flag before replacing the demo stage.
    // The demo is not a completed node in the world map.
    persist_immediate_level_progress();
    if (gameplay_ && save_record_ && save_record_->bytes.size() > 13) {
        save_record_->player_lives = gameplay_->lives();
        save_record_->max_health = gameplay_->max_health();
        save_record_->tool_state = gameplay_->tool_state();
        save_record_->diving_gear = gameplay_->diving_gear();
        save_record_->bytes[3] = save_record_->player_lives;
        save_record_->bytes[8] = save_record_->max_health;
        save_record_->bytes[9] = save_record_->tool_state;
        save_record_->bytes[10] = save_record_->diving_gear ? 1 : 0;
        save_record_->bytes[13] = 1;
        store_save_record();
    }
    enter_world(0);
    enter_level();
}

void Runtime::step_story(std::uint64_t now_ms) {
    if (!gameplay_) {
        return;
    }
    const bool was_active = story_.active();
    // A checkpoint can queue tutorial instructions. Let the restore play out
    // before opening a Hint or resuming the script that updates the route.
    if (!was_active && !gameplay_->player_vanish_effect_active()) {
        if (const auto request = gameplay_->take_story_request()) {
            std::string error;
            if (!story_.start(*request, now_ms, error)) {
                const auto message = "story: " + error;
                if (std::find(asset_report_.errors.begin(), asset_report_.errors.end(), message) ==
                    asset_report_.errors.end()) {
                    asset_report_.errors.push_back(message);
                }
            }
            input_ = {};
            gameplay_action_pending_ = false;
            gameplay_suicide_pending_ = false;
        }
    }
    const auto& level = gameplay_->level();
    const StoryContext context{
        now_ms,
        gameplay_->player_x(), gameplay_->player_y(),
        gameplay_->player_motion_ticks(),
        frame_.story.camera_x.value_or(std::clamp(
            static_cast<int>(gameplay_->player_x()) * 24 - 108,
            0, std::max(0, static_cast<int>(level.width) * 24 - 240))),
        frame_.story.camera_y.value_or(std::clamp(
            static_cast<int>(gameplay_->player_y()) * 24 - 108,
            0, std::max(0, static_cast<int>(level.height) * 24 - 240))),
        level.width, level.height};
    for (const auto& action : story_.tick(context)) {
        switch (action.kind) {
        case StoryAction::Kind::SetPlayerLayer:
            if (gameplay_->scripted_set_base(action.x, action.y, action.value)) {
                static_cast<void>(gameplay_->scripted_set_state(action.x, action.y, action.aux));
            }
            break;
        case StoryAction::Kind::SetForeground:
            static_cast<void>(gameplay_->scripted_set_trigger(action.x, action.y, action.value));
            break;
        case StoryAction::Kind::SetState:
            static_cast<void>(gameplay_->scripted_set_state(action.x, action.y, action.value));
            break;
        case StoryAction::Kind::HeroDirection:
            if (action.value >= 1 && action.value <= 4) {
                const auto direction = action.value == 1 ? MoveDirection::Up :
                    action.value == 2 ? MoveDirection::Right :
                    action.value == 3 ? MoveDirection::Down : MoveDirection::Left;
                const auto result = gameplay_->scripted_move(direction);
                frame_.menu.player_facing = static_cast<std::uint8_t>(action.value);
                frame_.menu.last_move_blocked = result == MoveResult::Blocked;
                if (result == MoveResult::Pushed ||
                    (result == MoveResult::Blocked && gameplay_->push_attempted())) {
                    set_player_animation(direction == MoveDirection::Right ? 8u : 9u);
                } else {
                    set_player_animation(static_cast<std::uint8_t>(
                        result == MoveResult::Blocked ? action.value - 1 : action.value + 3));
                }
            }
            break;
        }
    }
    frame_.story = story_.frame();
    if (gameplay_->prologue_player_hidden() && !frame_.story.letterbox &&
        gameplay_->player_vanish_effect_active()) {
        // Skip may finish the script before its last effect. Hold the current
        // camera and letterboxing until the effect is done.
        frame_.story.active = true;
        frame_.story.letterbox = true;
        frame_.story.camera_x = context.camera_x;
        frame_.story.camera_y = context.camera_y;
    }
    gameplay_->set_story_active(story_.active());
    if (was_active && !story_.active()) {
        input_ = {};
        gameplay_action_pending_ = false;
        gameplay_suicide_pending_ = false;
        no_keys_pressed_ = true;
    }
}

void Runtime::persist_immediate_level_progress() {
    if (!gameplay_ || !save_record_ ||
        frame_.menu.world_index >= save_record_->worlds.size()) {
        return;
    }
    const bool has_pending_progress = immediate_progress_applied_count_ <
        gameplay_->immediate_processed_markers().size();
    const bool has_pending_save = immediate_save_applied_count_ <
        gameplay_->immediate_saved_markers().size();
    if (!has_pending_progress && !has_pending_save) {
        return;
    }
    const auto archive_level = selected_archive_level();
    if (!archive_level ||
        *archive_level >= save_record_->worlds[frame_.menu.world_index].levels.size()) {
        return;
    }

    save_record_->player_lives = gameplay_->lives();
    save_record_->max_health = gameplay_->max_health();
    save_record_->tool_state = gameplay_->tool_state();
    save_record_->diving_gear = gameplay_->diving_gear();
    save_record_->bytes[3] = save_record_->player_lives;
    save_record_->bytes[8] = save_record_->max_health;
    save_record_->bytes[9] = save_record_->tool_state;
    save_record_->bytes[10] = save_record_->diving_gear ? 1 : 0;

    if (has_pending_progress) {
        std::string progress_error;
        if (!apply_level_markers(
                *save_record_,
                frame_.menu.world_index,
                *archive_level,
                gameplay_->immediate_processed_markers(),
                std::span<const std::pair<std::uint8_t, std::uint8_t>>{},
                progress_error)) {
            frame_.menu.save_ready = false;
            return;
        }
        immediate_progress_applied_count_ =
            gameplay_->immediate_processed_markers().size();
    }
    if (has_pending_save) {
        // The original sets byte 2 before saving the collected treasure immediately.
        const bool world_treasure = gameplay_->celebrating_world_treasure();
        frame_.menu.world_treasure_mask = world_treasure_mask(*save_record_, worlds_);
        if (world_treasure) {
            frame_.menu.world_treasure_mask |= static_cast<std::uint8_t>(1u << frame_.menu.world_index);
        }
        save_record_->bytes[2] |= frame_.menu.world_treasure_mask;
        if (store_save_record()) {
            immediate_save_applied_count_ =
                gameplay_->immediate_saved_markers().size();
        } else if (world_treasure) {
            // Gameplay keeps retrying until it leaves the level for the seal.
            world_treasure_save_retry_at_ = frame_.menu.visual_tick + 20;
        }
    }
}

void Runtime::complete_active_level() {
    auto& menu = frame_.menu;
    if (gameplay_ && gameplay_->has_treasure_completion()) {
        if (gameplay_->celebrating_world_treasure()) {
            begin_world_seal(menu.world_index);
        } else if (gameplay_->completing_boss_treasure_replay()) {
            return_to_world_select(menu.world_index);
        }
        return;
    }
    menu.result_started_at = menu.visual_tick;
    menu.result_revealed = false;
    menu.new_result_awards = 0;
    menu.selected_item = menu.level_index;
    reset_story();
    audio_.stop();
    menu.screen = ScreenState::LevelComplete;
    if (!gameplay_ || !save_record_ ||
        frame_.menu.world_index >= save_record_->worlds.size()) {
        return;
    }
    const auto archive_level = selected_archive_level();
    if (!archive_level ||
        *archive_level >= save_record_->worlds[frame_.menu.world_index].levels.size()) {
        return;
    }
    const auto& map = *frame_.active_map;
    const auto& node = map.nodes[menu.level_index];
    const bool secret_exit = node.kind == 0 && gameplay_->used_secret_exit();

    save_record_->player_lives = gameplay_->lives();
    save_record_->max_health = gameplay_->max_health();
    save_record_->tool_state = gameplay_->tool_state();
    save_record_->diving_gear = gameplay_->diving_gear();
    save_record_->bytes[3] = save_record_->player_lives;
    save_record_->bytes[8] = save_record_->max_health;
    save_record_->bytes[9] = save_record_->tool_state;
    save_record_->bytes[10] = save_record_->diving_gear ? 1 : 0;

    std::string progress_error;
    if (!apply_level_progress(
            *save_record_,
            frame_.menu.world_index,
            *archive_level,
            gameplay_->processed_markers(),
            gameplay_->special_collectible_markers(),
            secret_exit ? 0 : gameplay_->diamonds_collected(),
            progress_error)) {
        frame_.menu.save_ready = false;
        return;
    }
    if (secret_exit) {
        bool reveal = false;
        for (const auto& link : node.links) {
            const auto* next = linked_node(map, link);
            if (next && next->kind == 1 && next->value > node.value &&
                next->value < save_record_->worlds[menu.world_index].levels.size()) {
                reveal = unlock_level(*save_record_, menu.world_index, next->value);
                menu.selected_item = static_cast<std::size_t>(next - map.nodes.data());
            }
        }
        store_save_record();
        return_to_world_map(menu.selected_item, reveal);
        return;
    }

    static_cast<void>(audio_.play(
        SoundId::LevelClear,
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
    auto& world = save_record_->worlds[menu.world_index];
    auto& flags = world.levels[*archive_level].flags;
    flags |= SavedLevel::cleared_flag;
    const auto earned = menu.earned_result_awards();
    for (std::size_t row = 0; row < earned.size(); ++row) {
        const auto bit = static_cast<std::uint8_t>(4u << row);
        if (earned[row] && !(flags & bit) && save_record_->player_lives < 99) {
            flags |= bit;
            menu.new_result_awards |= bit;
            ++save_record_->player_lives;
        }
    }
    save_record_->bytes[world.level_offsets[*archive_level] + 2] = flags;
    save_record_->bytes[3] = save_record_->player_lives;
    if (const auto next = next_node_after_clear(map, node);
        next && unlock_level(*save_record_, menu.world_index, map.nodes[*next].value)) {
        menu.selected_item = *next;
    }
    store_save_record();
    sync_world_map_progress();
}

bool Runtime::store_save_record() {
    if (!save_record_) {
        return false;
    }
    std::string store_error;
    const bool stored = save_.store(kSaveFileName, *save_record_, store_error);
    // A failed replacement leaves any previous save available to continue.
    if (stored) {
        frame_.menu.save_ready = true;
        world_treasure_save_retry_at_.reset();
    }
    return stored;
}

bool Runtime::rebuild_new_game() {
    if (!std::all_of(map_ready_.begin(), map_ready_.end(), [](bool ready) { return ready; }) ||
        !std::all_of(world_ready_.begin(), world_ready_.end(), [](bool ready) { return ready; })) {
        return false;
    }
    std::string error;
    auto new_record = build_new_game_save(worlds_, maps_, error);
    if (!new_record || !save_.store(kSaveFileName, *new_record, error)) {
        return false;
    }
    save_record_ = std::move(new_record);
    world_treasure_save_retry_at_.reset();
    reset_story();
    auto& menu = frame_.menu;
    menu.story_prologue = false;
    menu.save_ready = true;
    menu.total_collected = 0;
    menu.total_special_collected = 0;
    menu.world_treasure_mask = 0;
    menu.player_lives = save_record_->player_lives;
    menu.world_index = 0;
    menu.level_index = 0;
    menu.archive_level_index = 0;
    return true;
}

void Runtime::sync_world_map_progress() {
    frame_.world_levels_unlocked.clear();
    frame_.world_level_special_collected_counts.clear();
    frame_.world_level_special_collectible_totals.clear();
    if (!save_record_ || frame_.menu.world_index >= save_record_->worlds.size()) {
        return;
    }
    const auto& levels = save_record_->worlds[frame_.menu.world_index].levels;
    frame_.world_levels_unlocked.reserve(levels.size());
    frame_.world_level_special_collected_counts.reserve(levels.size());
    frame_.world_level_special_collectible_totals.reserve(levels.size());
    for (const auto& level : levels) {
        frame_.world_levels_unlocked.push_back((level.flags & SavedLevel::unlocked_flag) != 0);
        frame_.world_level_special_collected_counts.push_back(level.special_collected_count);
        frame_.world_level_special_collectible_totals.push_back(level.special_collectible_total);
    }
    frame_.menu.total_collected = save_record_->diamonds_collected;
    frame_.menu.total_special_collected = save_record_->special_collectibles_collected;
    frame_.menu.total_special_collectibles = save_record_->total_special_collectibles;
    frame_.menu.player_lives = save_record_->player_lives;
}

void Runtime::move_on_world_map(std::size_t destination, bool reveal) {
    auto& menu = frame_.menu;
    if (destination == menu.level_index) {
        return;
    }
    const auto& nodes = frame_.active_map->nodes;
    const auto& from = nodes[menu.level_index];
    const auto& to = nodes[destination];
    const int pixels = WorldMapMove::grid_spacing * std::max(
        std::abs(static_cast<int>(to.x) - from.x),
        std::abs(static_cast<int>(to.y) - from.y));
    int sparkle_ticks = 0;
    if (reveal) {
        const auto pack = std::find_if(frame_.sprite_packs.begin(), frame_.sprite_packs.end(),
            [](const SpritePack& sprite) { return sprite.file_name == "cm.f"; });
        if (pack != frame_.sprite_packs.end() && pack->entries.size() > 7) {
            const auto& sparkle = pack->entries[7].blob;
            if (sparkle && !sparkle->animations.empty()) {
                sparkle_ticks = static_cast<int>(sparkle->animations.front().frames.size());
            }
        }
    }
    menu.world_map_move = WorldMapMove{destination, menu.visual_tick, pixels, sparkle_ticks, reveal};
}

void Runtime::update_world_map_move() {
    auto& menu = frame_.menu;
    const auto& move = *menu.world_map_move;
    if (menu.visual_tick - move.started_at < static_cast<std::uint64_t>(move.duration())) {
        return;
    }
    const auto& nodes = frame_.active_map->nodes;
    menu.world_map_facing_left = nodes[move.destination].x < nodes[menu.level_index].x;
    menu.level_index = move.destination;
    menu.selected_item = menu.level_index;
    menu.archive_level_index = nodes[menu.level_index].value;
    menu.world_map_move.reset();
}

void Runtime::return_to_world_map(std::size_t node_index, bool reveal) {
    gameplay_.reset();
    frame_.active_level.reset();
    auto& menu = frame_.menu;
    menu.screen = ScreenState::LevelSelect;
    menu.selected_item = menu.level_index;
    menu.archive_level_index = selected_archive_level().value_or(0);
    sync_world_map_progress();
    move_on_world_map(node_index, reveal);
}

std::optional<std::size_t> Runtime::selected_archive_level() const {
    if (frame_.menu.story_prologue && world_ready_[0] &&
        worlds_[0].levels.size() > 13) {
        return 13;
    }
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

} // namespace dr
