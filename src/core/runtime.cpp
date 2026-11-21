#include "core/runtime.hpp"

#include "core/gameplay_audio_rules.hpp"
#include "core/gameplay_session_detail.hpp"
#include "core/player_animation_rules.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>
#include <utility>

#include "core/sprite_decoder.hpp"
#include "core/shop_rules.hpp"
#include "core/text_catalog.hpp"
#include "core/world_archive.hpp"
#include "core/world_map.hpp"

namespace dr {

namespace {

constexpr std::string_view kSaveFileName = "diamond_rush.sav";
constexpr std::string_view kPreferencesFileName = "preferences.bin";
constexpr std::array<std::uint8_t, 4> kPreferencesMagic{'D', 'R', 'P', 2};
constexpr double kGameplayStepSeconds = 1.0 / 20.0;
constexpr std::uint8_t kShopOwnedText = 0;
constexpr std::uint8_t kShopBuyText = 6;
constexpr std::uint8_t kShopInsufficientDiamondsText = 41;

int handset_key(int key) noexcept {
    switch (key) {
    // Top row and numeric keypad, in the handset's layout.
    case '2': case 0x62: return 0x26; // Up
    case '4': case 0x64: return 0x25; // Left
    case '6': case 0x66: return 0x27; // Right
    case '8': case 0x68: return 0x28; // Down
    case '5': case 0x65: return 0x0D; // Fire / confirm
    case 0x6A: return 0x08;           // Keypad *
    default: return key;
    }
}

std::string normalized_locale(std::string_view locale) {
    std::string normalized(locale);
    for (auto& character : normalized) {
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        } else if (character == '_') {
            character = '-';
        }
    }
    return normalized;
}

std::string load_game_name(const std::filesystem::path& resource_root) {
    constexpr std::string_view field = "MIDlet-Name: ";
    std::ifstream manifest(resource_root / "META-INF" / "MANIFEST.MF");
    for (std::string line; std::getline(manifest, line) && !line.empty();) {
        if (line.starts_with(field)) {
            if (line.back() == '\r') {
                line.pop_back();
            }
            return line.substr(field.size());
        }
    }
    return {};
}

std::string language_display_name(std::string_view locale) {
    const auto normalized = normalized_locale(locale);
    if (normalized == "xx") {
        return "English";
    }
    if (normalized == "sq") {
        return "Shqip";
    }
    if (normalized == "zh-cn") {
        return "\xE7\xAE\x80\xE4\xBD\x93\xE4\xB8\xAD\xE6\x96\x87";
    }
    if (normalized == "zh-tw") {
        return "\xE7\xB9\x81\xE9\xAB\x94\xE4\xB8\xAD\xE6\x96\x87";
    }
    return std::string(locale);
}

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

bool is_treasure_level(std::size_t world_index, std::size_t level_index) noexcept {
    return (world_index == 0 && level_index == 8) ||
        (world_index == 1 && level_index == 9) ||
        (world_index == 2 && level_index == 10);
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

bool prologue_completed(const GameSaveRecord& save) {
    if (save.bytes.size() > 13 && save.bytes[13] != 0) {
        return true;
    }
    // Older port saves never wrote the demo flag.
    return std::any_of(save.worlds.begin(), save.worlds.end(), [](const SavedWorld& world) {
        return std::any_of(world.levels.begin(), world.levels.end(),
            [](const SavedLevel& level) { return (level.flags & 2u) != 0; });
    });
}

std::optional<SpritePack> load_story_sprites(
    const std::filesystem::path& resource_root, std::string& error) {
    std::ifstream stream(resource_root / "demoSpr.bin", std::ios::binary);
    const std::vector<std::uint8_t> bytes{
        std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    const auto read_u16 = [&](std::size_t offset) {
        return static_cast<std::uint16_t>(bytes[offset] |
            (static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
    };
    if (bytes.size() < 2) {
        error = "demoSpr.bin is missing or truncated";
        return std::nullopt;
    }
    const auto count = read_u16(0);
    SpritePack pack;
    pack.file_name = "demoSpr.bin";
    pack.entries.resize(count);
    std::vector<bool> seen(count, false);
    std::size_t cursor = 2;
    for (std::size_t index = 0; index < count; ++index) {
        if (bytes.size() - cursor < 6) {
            error = "demoSpr.bin has a truncated sprite record";
            return std::nullopt;
        }
        const auto id = read_u16(cursor);
        const auto size = static_cast<std::uint32_t>(read_u16(cursor + 2)) |
            (static_cast<std::uint32_t>(read_u16(cursor + 4)) << 16);
        cursor += 6;
        if (id >= count || size > bytes.size() - cursor || seen[id]) {
            error = "demoSpr.bin has an invalid sprite record";
            return std::nullopt;
        }
        seen[id] = true;
        auto& entry = pack.entries[id];
        entry.byte_size = size;
        const std::vector<std::uint8_t> sprite_bytes(
            bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
            bytes.begin() + static_cast<std::ptrdiff_t>(cursor + size));
        entry.blob = decode_sprite_blob(sprite_bytes, entry.error);
        if (!entry.blob && id == 0) {
            const auto strict_error = entry.error;
            std::string compatible_error;
            entry.blob = decode_sprite_blob_for_export(sprite_bytes, compatible_error);
            if (entry.blob) {
                entry.error = "static portrait frame compatibility: " + strict_error;
            } else if (!compatible_error.empty()) {
                entry.error += "; compatible decode: " + compatible_error;
            }
        }
        if (!entry.blob) {
            if (!error.empty()) {
                error += "; ";
            }
            error += "demoSpr.bin[" + std::to_string(id) + "]: " + entry.error;
        }
        cursor += size;
    }
    return pack;
}

} // namespace

Runtime::Runtime(std::filesystem::path resource_root)
    : Runtime(std::move(resource_root), default_save_root(), {}, "xx") {}

Runtime::Runtime(
    std::filesystem::path resource_root,
    std::unique_ptr<AudioBackend> audio_backend,
    std::string locale)
    : Runtime(
          std::move(resource_root),
          default_save_root(),
          std::move(audio_backend),
          std::move(locale)) {}

Runtime::Runtime(std::filesystem::path resource_root, std::filesystem::path save_root)
    : Runtime(std::move(resource_root), std::move(save_root), {}, "xx") {}

Runtime::Runtime(
    std::filesystem::path resource_root,
    std::filesystem::path save_root,
    std::unique_ptr<AudioBackend> audio_backend,
    std::string locale)
    : audio_(resource_root, std::move(audio_backend)),
      asset_report_(inspect_assets(resource_root)),
      story_(resource_root),
      save_(std::move(save_root)),
      maps_(3),
      worlds_(3) {
    frame_.menu.screen = ScreenState::Title;
    load_preferences();
    if (!asset_report_.found || !asset_report_.target_manifest_valid) {
        update_clear_color();
        return;
    }

    frame_.game_name = load_game_name(resource_root);
    std::string language_error;
    if (const auto fallback = TextCatalog::load_exact(resource_root, "xx", language_error)) {
        default_text_ = fallback->entries();
        frame_.localized_text = default_text_;
    }

    for (const auto& available_locale : TextCatalog::available_locales(resource_root)) {
        frame_.available_languages.push_back({
            available_locale, language_display_name(available_locale)});
    }
    const auto find_language = [&](std::string_view requested_locale) {
        const auto requested = normalized_locale(requested_locale);
        return std::find_if(
            frame_.available_languages.begin(), frame_.available_languages.end(),
            [&](const LanguageOption& option) {
                return normalized_locale(option.locale) == requested;
            });
    };
    auto language = find_language(language_locale_);
    if (language == frame_.available_languages.end()) {
        language = find_language(locale);
    }
    if (language == frame_.available_languages.end()) {
        language = find_language(std::string_view(locale).substr(0, locale.find_first_of("-_")));
    }
    if (language == frame_.available_languages.end()) {
        language = find_language("xx");
    }
    if (language != frame_.available_languages.end()) {
        static_cast<void>(select_language(static_cast<std::size_t>(
            std::distance(frame_.available_languages.begin(), language)), false));
    } else {
        asset_report_.errors.push_back("language: no valid language catalogs are available");
    }

    std::ifstream character_map_stream(resource_root / "mc", std::ios::binary);
    std::array<std::uint8_t, 256> character_map{};
    if (character_map_stream.read(
            reinterpret_cast<char*>(character_map.data()),
            static_cast<std::streamsize>(character_map.size())) &&
        character_map_stream.peek() == std::char_traits<char>::eof()) {
        frame_.font_character_map = character_map;
        frame_.font_character_map_ready = true;
    } else {
        asset_report_.errors.push_back("mc: expected a 256-byte font character map");
    }

    std::string decode_error;
    frame_.ui_sprite = load_first_ui_sprite(asset_report_.root, decode_error);
    if (!frame_.ui_sprite && !decode_error.empty()) {
        asset_report_.errors.push_back("ui.f[0] decode: " + decode_error);
    }

    for (std::size_t index = 0; index < frame_.splash_images.size(); ++index) {
        std::string splash_error;
        if (auto entry = read_pack_entry(asset_report_.root / "spl.f", index, splash_error)) {
            frame_.splash_images[index] = std::move(*entry);
        } else if (!splash_error.empty()) {
            asset_report_.errors.push_back("spl.f[" + std::to_string(index) + "]: " + splash_error);
        }
    }

    constexpr std::array<std::string_view, 18> kGameSpritePacks{
        "ui.f", "0.f", "1.f", "2.f", "cm.f",
        "gen0.f", "gen1.f", "gen2.f", "gen3.f", "gen4.f", "o.f",
        "ms.f", "mmv.f", "mm0.f", "b0.f", "b1.f", "mm1.f", "demoui.f"};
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

    std::string story_sprite_error;
    if (auto sprites = load_story_sprites(asset_report_.root, story_sprite_error)) {
        frame_.sprite_packs.push_back(std::move(*sprites));
    }
    if (!story_sprite_error.empty()) {
        asset_report_.errors.push_back(story_sprite_error);
    }
    if (!story_.ready()) {
        asset_report_.errors.push_back("story: " + story_.error());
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
        std::string load_error;
        const auto stored_bytes = save_.load(kSaveFileName, load_error);
        if (stored_bytes) {
            std::string stored_parse_error;
            const auto stored_record = parse_game_save(*stored_bytes, stored_parse_error);
            if (stored_record) {
                save_record_ = stored_record;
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
    if (!audio_.ready() && !audio_.error().empty()) {
        asset_report_.errors.push_back("audio: " + audio_.error());
    }
    static_cast<void>(audio_.play(SoundId::TitleTheme, 0));
    update_clear_color();
}

void Runtime::tick(double dt_seconds) {
    const auto clamped_dt = std::clamp(dt_seconds, 0.0, 0.25);
    elapsed_seconds_ += clamped_dt;
    const auto& menu = frame_.menu;
    const auto game_is_paused = menu.screen == ScreenState::Pause ||
        ((menu.screen == ScreenState::Confirm || menu.screen == ScreenState::Help) &&
         menu.return_screen == ScreenState::Pause);
    if (!game_is_paused) {
        visual_elapsed_seconds_ += clamped_dt;
    }
    frame_.menu.visual_tick = static_cast<std::uint64_t>(
        visual_elapsed_seconds_ / kGameplayStepSeconds);
    const auto now_ms = static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0);
    if (frame_.menu.shop_purchase_notice &&
        now_ms >= frame_.menu.shop_notice_until_ms) {
        frame_.menu.shop_purchase_notice = false;
    }
    audio_.tick(now_ms);
    if (menu.screen == ScreenState::LevelComplete &&
        menu.visual_tick - menu.result_started_at >= menu.result_phase_starts().back()) {
        frame_.menu.result_revealed = true;
    }
    if (frame_.menu.screen == ScreenState::Game && gameplay_) {
        gameplay_step_accumulator_ += clamped_dt;
        // The target JAR's run() loop invokes f() once per outer iteration.
        // Keep any elapsed remainder for a later host iteration, but never
        // replay several world frames in one Runtime::tick() call.  A burst
        // here would skip the observable intermediate input/action states
        // that exist between two Java iterations.
        for (int logical_steps = 0;
             logical_steps < 1 &&
             gameplay_step_accumulator_ >= kGameplayStepSeconds;
             ++logical_steps) {
            gameplay_step_accumulator_ -= kGameplayStepSeconds;
            const bool player_direction_active =
                gameplay_->player_motion_ticks() > 0 ||
                held_move_direction().has_value();
            // Java UVoid() runs the nearby-world scan before it commits the
            // direction/action selected by handleKeyPresses(). Keep the
            // pre-step gate so the tick that consumes the last 6 pixels does
            // not immediately start a second move or tool action.
            const auto gated_before_step = gameplay_input_gated();
            const auto result = gameplay_->step(now_ms);
            if (result != MoveResult::Restored && result != MoveResult::Died &&
                result != MoveResult::Completed) {
                // Java's no-direction branch can still settle the pose while
                // input is locked. A scripted move issued below takes priority.
                const auto animation = frame_.menu.player_animation;
                if ((story_.active() || gameplay_->has_story_request() ||
                     gameplay_->combat_gate_cutscene_active()) &&
                    gameplay_->player_motion_ticks() == 0 &&
                    ((animation >= 4 && animation <= 9) ||
                     (animation >= 24 && animation <= 27))) {
                    set_player_animation(static_cast<std::uint8_t>(
                        frame_.menu.player_facing - 1u));
                }
                step_story(now_ms);
                if (frame_.menu.story_prologue && !story_.active() &&
                    !gameplay_->has_story_request() &&
                    !gameplay_->player_vanish_effect_active() &&
                    gameplay_->player_motion_ticks() == 0 &&
                    gameplay_->player_y() == 3 &&
                    (gameplay_->player_x() == 60 || gameplay_->player_x() == 61)) {
                    finish_prologue();
                    break;
                }
            }
            if (result != MoveResult::Completed &&
                result != MoveResult::Restored &&
                result != MoveResult::Died) {
                process_gameplay_input(gated_before_step);
            }
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                break;
            }
            // Java applies Boss death-explosion damage during repaint, after
            // player input commits. Keep it on the simulation tick, not the
            // host paint rate, using the simulation frame counter.
            gameplay_->finish_boss_death_effect_frame();
            if (!no_keys_pressed_ && frame_.menu.player_facing != 0) {
                input_turn_cooldown_ticks_ = 10;
            }
            if (input_turn_cooldown_ticks_ > 0) {
                --input_turn_cooldown_ticks_;
            }
            update_player_pose();
            if (player_direction_active) {
                // Java updates nBoolean after UVoid() has committed the
                // current direction, not before the world pass. Refresh
                // against the post-input player cell.
                refresh_player_support();
            }
            post_update_player_animation();
            if (result != MoveResult::Restored) {
                publish_gameplay_frame();
            }
            play_gameplay_events(now_ms);
            persist_immediate_level_progress();
            if (result == MoveResult::Completed) {
                complete_active_level();
                break;
            }
            if (result == MoveResult::Restored) {
                finish_checkpoint_restore();
                break;
            }
            if (result == MoveResult::Died) {
                reset_story();
                frame_.menu.screen = ScreenState::GameOver;
                frame_.menu.selected_item = 0;
                break;
            }
        }
    }
    update_clear_color();
}

#ifdef _DEBUG
void Runtime::debug_set_teleport_enabled(bool enabled) {
    frame_.menu.debug_teleport_enabled = enabled;
    input_ = {};
    no_keys_pressed_ = true;
    gameplay_action_pending_ = false;
    gameplay_suicide_pending_ = false;
    input_turn_cooldown_ticks_ = 0;
}

bool Runtime::debug_teleport_player(int x, int y) {
    if (!frame_.menu.debug_teleport_enabled ||
        frame_.menu.screen != ScreenState::Game || !gameplay_ ||
        !gameplay_->debug_teleport_player(x, y)) {
        return false;
    }
    debug_set_teleport_enabled(true);
    gameplay_step_accumulator_ = 0.0;
    frame_.menu.last_move_blocked = false;
    player_has_support_ = true;
    refresh_player_support();
    set_player_animation(static_cast<std::uint8_t>(
        frame_.menu.player_facing == 0 ? 0 : frame_.menu.player_facing - 1));
    frame_.menu.player_animation_started_at = frame_.menu.visual_tick;
    update_player_pose();
    post_update_player_animation();
    publish_gameplay_frame();
    return true;
}
#endif

void Runtime::on_key_down(int vk_code) {
    vk_code = handset_key(vk_code);
    if (frame_.menu.screen == ScreenState::Game && story_.active()) {
        if (vk_code == 0x20 || vk_code == 0x0D || vk_code == 0x58 || vk_code == 0x5A) {
            if (!input_.action) {
                story_.advance(static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0));
            }
            input_.action = true;
        } else if (vk_code == 0x1B) {
            if (!input_.back) {
                story_.skip();
                if (!gameplay_ || !gameplay_->prologue_player_hidden()) {
                    frame_.story = story_.frame();
                }
            }
            input_.back = true;
        }
        return;
    }
    if (frame_.menu.screen == ScreenState::Game && gameplay_ &&
        gameplay_->prologue_player_hidden()) {
        return;
    }
    switch (vk_code) {
    case 0x25:
    case 0x27:
    case 0x26:
    case 0x28:
    case 0x20:
    case 0x0D:
    case 0x58:
    case 0x5A:
    case 0x08:
    case 0x1B:
        no_keys_pressed_ = false;
        break;
    default:
        break;
    }
    if (frame_.menu.shop_purchase_notice) {
        switch (vk_code) {
        case 0x25:
            if (!input_.left) {
                input_.left = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x27:
            if (!input_.right) {
                input_.right = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x26:
            if (!input_.up) {
                input_.up = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x28:
            if (!input_.down) {
                input_.down = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x20:
        case 0x0D:
        case 0x58:
        case 0x5A:
            if (!input_.action) {
                input_.action = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x08:
            if (!input_.suicide) {
                input_.suicide = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        case 0x1B:
            if (!input_.back) {
                input_.back = true;
                frame_.menu.shop_purchase_notice = false;
            }
            return;
        default:
            break;
        }
    }
    switch (vk_code) {
    case 0x25:
        if (!input_.left) {
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                handle_press(vk_code);
            }
        }
        input_.left = true;
        break;
    case 0x27:
        if (!input_.right) {
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                handle_press(vk_code);
            }
        }
        input_.right = true;
        break;
    case 0x26:
        if (!input_.up) {
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                handle_press(vk_code);
            }
        }
        input_.up = true;
        break;
    case 0x28:
        if (!input_.down) {
            if (frame_.menu.screen != ScreenState::Game || !gameplay_) {
                handle_press(vk_code);
            }
        }
        input_.down = true;
        break;
    case 0x20:
    case 0x0D:
    case 0x58:
    case 0x5A:
        if (!input_.action) {
            if (frame_.menu.screen == ScreenState::Game && gameplay_) {
                gameplay_action_pending_ = true;
            } else {
                handle_press(vk_code);
            }
        }
        input_.action = true;
        break;
    case 0x08:
        if (!input_.suicide) {
            if (frame_.menu.screen == ScreenState::Game && gameplay_) {
                gameplay_suicide_pending_ = true;
            } else {
                handle_press(vk_code);
            }
        }
        input_.suicide = true;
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
    vk_code = handset_key(vk_code);
    switch (vk_code) {
    case 0x25:
    case 0x27:
    case 0x26:
    case 0x28:
    case 0x20:
    case 0x0D:
    case 0x58:
    case 0x5A:
    case 0x08:
    case 0x1B:
        no_keys_pressed_ = true;
        break;
    default:
        break;
    }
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
    case 0x58:
    case 0x5A:
        input_.action = false;
        gameplay_action_pending_ = false;
        break;
    case 0x08:
        input_.suicide = false;
        gameplay_suicide_pending_ = false;
        break;
    case 0x1B:
        input_.back = false;
        break;
    default:
        break;
    }
}

void Runtime::handle_press(int vk_code) {
    if (vk_code == 0x08) {
        if (frame_.menu.screen == ScreenState::Game && gameplay_) {
            const auto animation = frame_.menu.player_animation;
            const auto stable_water_animation = static_cast<std::uint8_t>(
                35u + frame_.menu.player_facing);
            const auto animation_allows_suicide =
                animation <= 3 || animation == 34 || animation == 35 ||
                animation == stable_water_animation;
            if (!animation_allows_suicide || gameplay_->player_vanish_effect_active() ||
                gameplay_->health() == 0 || gameplay_->hurt_ticks() > 0 ||
                gameplay_->burn_ticks() > 0 ||
                gameplay_->death_ticks() > 0 || gameplay_->suicide_ticks() > 0 ||
                gameplay_->player_frozen() || gameplay_->entering() ||
                gameplay_->exiting() || gameplay_->chest_opening() ||
                gameplay_->actioning() || gameplay_->player_motion_ticks() > 0) {
                return;
            }
            const auto now_ms = static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0);
            const auto player_tile = static_cast<std::size_t>(gameplay_->player_x()) +
                static_cast<std::size_t>(gameplay_->player_y()) * gameplay_->level().width;
            const auto on_checkpoint = player_tile < gameplay_->level().trigger_tiles.size() &&
                (gameplay_->level().trigger_tiles[player_tile] & 0xff) == 4;
            if (on_checkpoint) {
                gameplay_->restore_checkpoint_with_effect();
                static_cast<void>(gameplay_->take_events());
                finish_checkpoint_restore();
                return;
            }

            if (gameplay_->suicide()) {
                update_player_pose();
                play_gameplay_events(now_ms);
            }
        }
        return;
    }
    if (frame_.menu.screen == ScreenState::Title) {
        handle_action();
        return;
    }
    if (vk_code == 0x1B) {
        auto& menu = frame_.menu;
        if (menu.screen == ScreenState::Game) {
            menu.selected_item = 0;
            menu.screen = ScreenState::Pause;
        } else if (menu.screen == ScreenState::Pause) {
            menu.screen = ScreenState::Game;
        } else if (menu.screen == ScreenState::Help || menu.screen == ScreenState::Confirm) {
            menu.screen = menu.return_screen;
            menu.selected_item = menu.return_selected_item;
            menu.confirmation_action = ConfirmationAction::None;
        } else if (menu.screen == ScreenState::LevelComplete) {
            handle_action();
        } else if (menu.screen == ScreenState::GameOver) {
            restore_checkpoint();
        } else if (menu.screen == ScreenState::Shop) {
            menu.shop_selected_item = menu.selected_item;
            menu.screen = ScreenState::WorldSelect;
            menu.selected_item = 3;
        } else if (menu.screen == ScreenState::LevelPreview) {
            menu.screen = ScreenState::LevelSelect;
            menu.selected_item = menu.level_index;
        } else if (menu.screen == ScreenState::LevelSelect) {
            menu.screen = ScreenState::WorldSelect;
            menu.selected_item = menu.world_index;
            frame_.active_level.reset();
        } else if (menu.screen == ScreenState::WorldSelect) {
            menu.screen = ScreenState::MainMenu;
            menu.selected_item = menu.save_ready ? 0 : 1;
            frame_.active_map.reset();
        } else if (menu.screen == ScreenState::MainMenu) {
            begin_confirmation(ConfirmationAction::ExitGame, ScreenState::MainMenu);
        } else if (menu.screen != ScreenState::Title) {
            return_to_menu();
        }
        return;
    }

    if (vk_code == 0x25 || vk_code == 0x27 || vk_code == 0x26 || vk_code == 0x28) {
        if (frame_.menu.screen == ScreenState::Game && gameplay_) {
            return;
        }
        const int direction = vk_code == 0x25 ? -1 :
            vk_code == 0x27 ? 1 : vk_code == 0x26 ? -2 : 2;
        handle_navigation(direction);
        return;
    }
    if (vk_code == 0x20 || vk_code == 0x0D || vk_code == 0x58 || vk_code == 0x5A) {
        handle_action();
    }
}

void Runtime::handle_navigation(int direction) {
    auto& menu = frame_.menu;
    switch (menu.screen) {
    case ScreenState::Title:
        return;
    case ScreenState::MainMenu: {
        direction = direction < 0 ? -1 : 1;
        constexpr std::array<std::size_t, 4> main_menu_order{0, 1, 2, 4};
        auto position = std::find(
            main_menu_order.begin(), main_menu_order.end(), menu.selected_item);
        auto order_index = position == main_menu_order.end()
            ? 0
            : static_cast<int>(std::distance(main_menu_order.begin(), position));
        do {
            order_index = (order_index + direction + static_cast<int>(main_menu_order.size())) %
                static_cast<int>(main_menu_order.size());
            menu.selected_item = main_menu_order[static_cast<std::size_t>(order_index)];
        } while (!menu.save_ready && menu.selected_item == 0);
        break;
    }
    case ScreenState::WorldSelect: {
        constexpr std::array<std::array<int, 4>, 4> seal_move_direction{{
            {{-1, -1, 0, -1}},
            {{1, -1, 3, -1}},
            {{2, 2, -1, -1}},
            {{-1, 0, -1, 2}},
        }};
        const auto direction_index = direction == -2 ? 0u :
            direction == 1 ? 1u : direction == 2 ? 2u : 3u;
        const auto selected = std::min<std::size_t>(menu.selected_item, 3);
        const auto next = seal_move_direction[direction_index][selected];
        if (next >= 0) {
            menu.selected_item = static_cast<std::size_t>(next);
        }
        break;
    }
    case ScreenState::Shop:
        if (direction == -2 || direction == 2) {
            const auto step = direction < 0 ? -1 : 1;
            menu.selected_item = static_cast<std::size_t>(
                (static_cast<int>(menu.selected_item) + step + 4) % 4);
            menu.shop_selected_item = menu.selected_item;
            refresh_shop_state();
        }
        break;
    case ScreenState::LevelSelect: {
        navigate_world_map(direction);
        break;
    }
    case ScreenState::LevelPreview:
        if (direction != 0) {
            direction = direction < 0 ? -1 : 1;
            menu.selected_item = static_cast<std::size_t>(
                (static_cast<int>(menu.selected_item) + direction + 2) % 2);
        }
        break;
    case ScreenState::Pause:
        direction = direction < 0 ? -1 : 1;
        menu.selected_item = static_cast<std::size_t>(
            (static_cast<int>(menu.selected_item) + direction + 6) % 6);
        break;
    case ScreenState::LevelComplete:
    case ScreenState::GameOver:
    case ScreenState::Help:
        break;
    case ScreenState::Confirm:
        direction = direction < 0 ? -1 : 1;
        menu.selected_item = static_cast<std::size_t>(
            (static_cast<int>(menu.selected_item) + direction + 2) % 2);
        break;
    case ScreenState::Game:
        break;
    }
}

void Runtime::navigate_world_map(int direction) {
    if (!frame_.active_map || frame_.menu.level_index >= frame_.active_map->nodes.size()) {
        return;
    }
    const auto& map = *frame_.active_map;
    const auto& current = map.nodes[frame_.menu.level_index];
    std::optional<std::size_t> first_candidate;
    std::optional<std::size_t> last_candidate;
    for (const auto& link : current.links) {
        const auto found = std::find_if(
            map.nodes.begin(), map.nodes.end(), [&](const WorldMapNode& node) {
                return node.x == link.x && node.y == link.y;
            });
        if (found == map.nodes.end()) {
            continue;
        }
        const int dx = static_cast<int>(found->x) - static_cast<int>(current.x);
        const int dy = static_cast<int>(found->y) - static_cast<int>(current.y);
        const bool matches = direction == -1 ? dx < 0 :
            direction == 1 ? dx > 0 : direction == -2 ? dy < 0 : dy > 0;
        if (!matches) {
            continue;
        }
        const auto index = static_cast<std::size_t>(std::distance(map.nodes.begin(), found));
        // i.java:1574-1632 keeps the first matching link and the last
        // additional matching link, in the resource's original order.
        if (!first_candidate) {
            first_candidate = index;
        } else {
            last_candidate = index;
        }
    }
    auto selected = first_candidate;
    if (first_candidate && last_candidate) {
        const auto& first = map.nodes[*first_candidate];
        const auto& last = map.nodes[*last_candidate];
        // i.java:1651-1675 prefers a straight link. Its fallback differs
        // by axis: wider horizontal displacement, or greater target x.
        const bool prefer_first = direction == -1 || direction == 1
            ? first.y == current.y ||
                (last.y != current.y &&
                 std::abs(static_cast<int>(first.x) - current.x) >
                     std::abs(static_cast<int>(last.x) - current.x))
            : first.x == current.x ||
                (last.x != current.x && first.x > last.x);
        selected = prefer_first ? first_candidate : last_candidate;
    }
    if (selected) {
        frame_.menu.world_map_facing_left = map.nodes[*selected].x < current.x;
        frame_.menu.level_index = *selected;
        frame_.menu.archive_level_index = selected_archive_level().value_or(0);
    }
}

void Runtime::handle_action() {
    auto& menu = frame_.menu;
    switch (menu.screen) {
    case ScreenState::Title:
        menu.screen = ScreenState::MainMenu;
        menu.selected_item = menu.save_ready ? 0 : 1;
        break;
    case ScreenState::MainMenu:
        if (menu.selected_item == 0) {
            if (!menu.save_ready) {
                return;
            }
            if (save_record_ && !prologue_completed(*save_record_)) {
                start_prologue();
                break;
            }
            audio_.stop();
            menu.screen = ScreenState::WorldSelect;
            menu.selected_item = menu.world_index;
        } else if (menu.selected_item == 1) {
            if (menu.save_ready) {
                begin_confirmation(ConfirmationAction::NewGame, ScreenState::MainMenu);
            } else if (rebuild_new_game()) {
                start_prologue();
            }
        } else if (menu.selected_item == 2) {
            menu.return_screen = ScreenState::MainMenu;
            menu.return_selected_item = menu.selected_item;
            menu.screen = ScreenState::Help;
        } else if (menu.selected_item == 4) {
            begin_confirmation(ConfirmationAction::ExitGame, ScreenState::MainMenu);
        }
        break;
    case ScreenState::WorldSelect:
        if (menu.selected_item == 3) {
            enter_shop();
        } else if (menu.seal_destination_available(menu.selected_item)) {
            enter_world(menu.selected_item);
        }
        break;
    case ScreenState::Shop:
        buy_shop_item();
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
        if (gameplay_) {
            const auto direction = menu.player_facing == 1 ? MoveDirection::Up :
                menu.player_facing == 2 ? MoveDirection::Right :
                menu.player_facing == 3 ? MoveDirection::Down : MoveDirection::Left;
            if (!gameplay_->activate(direction)) {
                break;
            }
            gameplay_step_accumulator_ = 0.0;
            update_player_pose();
            play_gameplay_events(static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0));
        }
        break;
    case ScreenState::Pause:
        if (menu.selected_item == 0) {
            menu.screen = ScreenState::Game;
        } else if (menu.selected_item == 1) {
            begin_confirmation(ConfirmationAction::RestartLevel, ScreenState::Pause);
        } else if (menu.selected_item == 2) {
            menu.return_screen = ScreenState::Pause;
            menu.return_selected_item = menu.selected_item;
            menu.screen = ScreenState::Help;
        } else if (menu.selected_item == 3) {
            if (!menu.story_prologue) {
                begin_confirmation(ConfirmationAction::ReturnToMap, ScreenState::Pause);
            }
        } else if (menu.selected_item == 4) {
            begin_confirmation(ConfirmationAction::ReturnToMenu, ScreenState::Pause);
        } else {
            begin_confirmation(ConfirmationAction::ExitGame, ScreenState::Pause);
        }
        break;
    case ScreenState::LevelComplete:
        if (!menu.result_revealed) {
            menu.result_revealed = true;
            break;
        }
        gameplay_.reset();
        menu.screen = ScreenState::LevelSelect;
        menu.selected_item = menu.level_index;
        frame_.active_level.reset();
        sync_world_map_progress();
        break;
    case ScreenState::GameOver:
        restore_checkpoint();
        break;
    case ScreenState::Help:
        menu.screen = menu.return_screen;
        break;
    case ScreenState::Confirm:
        if (menu.selected_item == 0) {
            menu.screen = menu.return_screen;
            menu.selected_item = menu.return_selected_item;
            menu.confirmation_action = ConfirmationAction::None;
        } else {
            execute_confirmation();
        }
        break;
    }
}

void Runtime::begin_confirmation(ConfirmationAction action, ScreenState return_screen) {
    frame_.menu.confirmation_action = action;
    frame_.menu.return_screen = return_screen;
    frame_.menu.return_selected_item = frame_.menu.selected_item;
    frame_.menu.selected_item = 0;
    frame_.menu.screen = ScreenState::Confirm;
}

void Runtime::execute_confirmation() {
    auto& menu = frame_.menu;
    const auto action = menu.confirmation_action;
    menu.confirmation_action = ConfirmationAction::None;
    switch (action) {
    case ConfirmationAction::NewGame:
        if (rebuild_new_game()) {
            start_prologue();
        } else {
            menu.screen = menu.return_screen;
            menu.selected_item = menu.return_selected_item;
        }
        break;
    case ConfirmationAction::RestartLevel:
        restore_checkpoint();
        break;
    case ConfirmationAction::ReturnToMap:
        reset_story();
        menu.story_prologue = false;
        gameplay_.reset();
        frame_.active_level.reset();
        menu.screen = ScreenState::LevelSelect;
        menu.selected_item = menu.level_index;
        sync_world_map_progress();
        break;
    case ConfirmationAction::ReturnToMenu:
        return_to_menu();
        break;
    case ConfirmationAction::ExitGame:
        menu.exit_requested = true;
        break;
    case ConfirmationAction::None:
        menu.screen = menu.return_screen;
        break;
    }
}

void Runtime::enter_shop() {
    if (!save_record_) {
        return;
    }
    auto& menu = frame_.menu;
    menu.screen = ScreenState::Shop;
    menu.selected_item = std::min<std::size_t>(menu.shop_selected_item, 3);
    refresh_shop_state();
}

void Runtime::refresh_shop_state() {
    auto& menu = frame_.menu;
    const auto item = std::min<std::size_t>(menu.selected_item, kShopPrices.size() - 1);
    menu.shop_selected_item = item;
    menu.shop_balance = save_record_ ? save_record_->diamonds_collected : 0;
    menu.shop_preview_max_health = shop_item_max_health(item);
    if (save_record_ && shop_availability(
            save_record_->diamonds_collected,
            save_record_->max_health,
            item) == ShopAvailability::Owned) {
        menu.shop_price = -1;
        menu.shop_message_text = kShopOwnedText;
        return;
    }
    menu.shop_price = kShopPrices[item];
    menu.shop_message_text = kShopBuyText;
}

void Runtime::buy_shop_item() {
    if (!save_record_) {
        return;
    }
    auto& menu = frame_.menu;
    const auto item = std::min<std::size_t>(menu.selected_item, kShopPrices.size() - 1);
    const auto target_health = shop_item_max_health(item);
    const auto availability = shop_availability(
        save_record_->diamonds_collected,
        save_record_->max_health,
        item);
    if (availability == ShopAvailability::Owned) {
        menu.shop_price = -1;
        menu.shop_message_text = kShopOwnedText;
        return;
    }
    const auto price = kShopPrices[item];
    if (availability == ShopAvailability::InsufficientDiamonds) {
        menu.shop_price = price;
        menu.shop_message_text = kShopInsufficientDiamondsText;
        return;
    }

    save_record_->diamonds_collected = static_cast<std::uint16_t>(
        save_record_->diamonds_collected - price);
    save_record_->max_health = target_health;
    save_record_->bytes[4] = static_cast<std::uint8_t>(
        save_record_->diamonds_collected & 0xffu);
    save_record_->bytes[5] = static_cast<std::uint8_t>(
        save_record_->diamonds_collected >> 8);
    save_record_->bytes[8] = save_record_->max_health;
    menu.total_collected = save_record_->diamonds_collected;
    menu.player_max_health = save_record_->max_health;
    store_save_record();

    refresh_shop_state();
    menu.shop_message_text = kShopOwnedText;
    menu.shop_purchase_notice = true;
    menu.shop_notice_until_ms =
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0) +
        kShopPurchaseNoticeDurationMs;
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
    frame_.menu.archive_level_index = selected_archive_level().value_or(0);
    frame_.menu.selected_item = 0;
    frame_.menu.screen = ScreenState::LevelSelect;
    sync_world_map_progress();
}

void Runtime::enter_level(std::size_t level_index) {
    if (level_index >= level_count_for_current_world()) {
        return;
    }
    reset_story();
    frame_.menu.story_prologue = false;
    frame_.menu.level_index = level_index;
    const auto archive_level = selected_archive_level();
    if (!archive_level) {
        return;
    }
    frame_.menu.archive_level_index = *archive_level;
    frame_.menu.selected_item = 0;
    load_active_level();
}

void Runtime::load_active_level() {
    const auto archive_level = selected_archive_level();
    if (!archive_level || frame_.menu.world_index >= worlds_.size()) {
        return;
    }
    reset_story();
    std::vector<SpriteAnimation> angkor_animations;
    if (frame_.menu.world_index == 0 && *archive_level == 8) {
        const auto pack = std::find_if(frame_.sprite_packs.begin(), frame_.sprite_packs.end(),
            [](const SpritePack& candidate) { return candidate.file_name == "b0.f"; });
        if (pack == frame_.sprite_packs.end() || pack->entries.empty() ||
            !pack->entries.front().blob || pack->entries.front().blob->animations.size() < 9 ||
            std::any_of(pack->entries.front().blob->animations.begin(),
                pack->entries.front().blob->animations.begin() + 9,
                [](const SpriteAnimation& animation) { return animation.frames.empty(); })) {
            const std::string error = "Angkor Boss requires b0.f[0] animations 0-8; level was not loaded.";
            if (std::find(asset_report_.errors.begin(), asset_report_.errors.end(), error) ==
                asset_report_.errors.end()) asset_report_.errors.push_back(error);
            return;
        }
        angkor_animations = pack->entries.front().blob->animations;
    }
    std::vector<std::vector<std::uint8_t>> bavaria_animation_durations;
    std::vector<std::vector<std::int16_t>> bavaria_animation_y_offsets;
    std::vector<std::vector<std::uint8_t>> tibet_animation_durations;
    std::vector<std::vector<std::int16_t>> tibet_animation_y_offsets;
    if (frame_.menu.world_index == 1 && *archive_level == 9) {
        const auto pack = std::find_if(
            frame_.sprite_packs.begin(),
            frame_.sprite_packs.end(),
            [](const SpritePack& candidate) { return candidate.file_name == "b1.f"; });
        const auto* boss = pack != frame_.sprite_packs.end() &&
                !pack->entries.empty() && pack->entries.front().blob
            ? &*pack->entries.front().blob
            : nullptr;
        if (boss == nullptr || boss->animations.size() < 14 ||
            std::any_of(
                boss->animations.begin(),
                boss->animations.begin() + 14,
                [](const SpriteAnimation& animation) { return animation.frames.empty(); })) {
            const std::string error =
                "Bavaria Boss requires b1.f[0] animations 0-13; level was not loaded.";
            if (std::find(asset_report_.errors.begin(), asset_report_.errors.end(), error) ==
                asset_report_.errors.end()) {
                asset_report_.errors.push_back(error);
            }
            return;
        }
        bavaria_animation_durations.reserve(boss->animations.size());
        bavaria_animation_y_offsets.reserve(boss->animations.size());
        for (const auto& animation : boss->animations) {
            auto& durations = bavaria_animation_durations.emplace_back();
            auto& y_offsets = bavaria_animation_y_offsets.emplace_back();
            durations.reserve(animation.frames.size());
            y_offsets.reserve(animation.frames.size());
            for (const auto& animation_frame : animation.frames) {
                durations.push_back(animation_frame.duration);
                y_offsets.push_back(animation_frame.y);
            }
        }
    }
    if (frame_.menu.world_index == 2 && *archive_level == 10) {
        const auto pack = std::find_if(
            frame_.sprite_packs.begin(),
            frame_.sprite_packs.end(),
            [](const SpritePack& candidate) { return candidate.file_name == "mm1.f"; });
        const auto* boss = pack != frame_.sprite_packs.end() &&
                !pack->entries.empty() && pack->entries.front().blob
            ? &*pack->entries.front().blob
            : nullptr;
        if (boss == nullptr || boss->animations.size() < 15 ||
            std::any_of(
                boss->animations.begin(),
                boss->animations.begin() + 15,
                [](const SpriteAnimation& animation) { return animation.frames.empty(); })) {
            const std::string error =
                "Tibet Snowman requires mm1.f[0] animations 0-14; level was not loaded.";
            if (std::find(asset_report_.errors.begin(), asset_report_.errors.end(), error) ==
                asset_report_.errors.end()) {
                asset_report_.errors.push_back(error);
            }
            return;
        }
        tibet_animation_durations.reserve(15);
        tibet_animation_y_offsets.reserve(15);
        for (std::size_t animation_index = 0; animation_index < 15; ++animation_index) {
            auto& durations = tibet_animation_durations.emplace_back();
            auto& y_offsets = tibet_animation_y_offsets.emplace_back();
            const auto& animation = boss->animations[animation_index];
            durations.reserve(animation.frames.size());
            y_offsets.reserve(animation.frames.size());
            for (const auto& animation_frame : animation.frames) {
                durations.push_back(animation_frame.duration);
                y_offsets.push_back(animation_frame.y);
            }
        }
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
    const auto saved_player_lives = save_record_
        ? save_record_->player_lives
        : static_cast<std::uint8_t>(5);
    const auto saved_diving_gear = save_record_
        ? save_record_->diving_gear
        : false;
    const bool saved_compass = !frame_.menu.story_prologue && save_record_ &&
        prologue_completed(*save_record_);
    gameplay_.emplace(
        std::move(level),
        true,
        saved_max_health,
        saved_tool_state,
        saved_player_lives,
        saved_diving_gear,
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
    frame_.menu.player_facing = 1;
    set_player_animation(0);
    update_player_pose();
    publish_gameplay_frame();
    play_level_theme();
    frame_.menu.screen = ScreenState::Game;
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
    enter_level(0);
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

bool Runtime::gameplay_input_gated() const noexcept {
    if (!gameplay_) {
        return true;
    }
    return story_.active() || gameplay_->has_story_request() ||
        gameplay_->prologue_player_hidden() || gameplay_->player_motion_ticks() > 0 ||
        gameplay_->hurt_ticks() > 0 || gameplay_->burn_ticks() > 0 ||
        gameplay_->death_ticks() > 0 || gameplay_->suicide_ticks() > 0 ||
        gameplay_->health() == 0 || gameplay_->entering() ||
        gameplay_->exiting() || gameplay_->combat_gate_cutscene_active() ||
        gameplay_->chest_opening() || gameplay_->actioning();
}

void Runtime::process_gameplay_input(bool gated_before_step) {
    if (!gameplay_ || frame_.menu.screen != ScreenState::Game) {
        return;
    }
    if (story_.active()) {
        gameplay_action_pending_ = false;
        gameplay_suicide_pending_ = false;
        return;
    }
    const bool action_pressed = gameplay_action_pending_;
    const bool suicide_pressed = gameplay_suicide_pending_;
    if (gameplay_->player_frozen()) {
        const auto struggle_direction = held_move_direction();
        if (struggle_direction || action_pressed) {
            // Frozen input precedes the ordinary walking/turning gates in
            // handleKeyPresses(), including during the shell's fall.
            if (struggle_direction) {
                static_cast<void>(gameplay_->move(*struggle_direction));
            } else {
                static_cast<void>(gameplay_->activate(MoveDirection::Down));
            }
            // Java consumes all key bits here. The Windows shell filters
            // repeated WM_KEYDOWN messages, so a held key cannot count again
            // or turn into a walking input after the fifth struggle.
            input_ = {};
            gameplay_action_pending_ = false;
            gameplay_suicide_pending_ = false;
            update_player_pose();
        }
        return;
    }
    const auto next_move = held_move_direction();
    if (gated_before_step) {
        // handleKeyPresses() consumes KEY_OK as soon as no direction bit is
        // selected, even when UVoid() still refuses the action. A held
        // direction remains live and may retry on a later logical frame.
        if (!next_move && action_pressed) {
            gameplay_action_pending_ = false;
        }
        return;
    }
    if (next_move) {
        const auto requested_facing = *next_move == MoveDirection::Up ? 1u :
            *next_move == MoveDirection::Right ? 2u :
            *next_move == MoveDirection::Down ? 3u : 4u;
        const bool turn_requested =
            frame_.menu.player_facing != requested_facing &&
            input_turn_cooldown_ticks_ == 0;
        static_cast<void>(move_player(*next_move, turn_requested));
        return;
    }

    const bool input_gated_after_step = gameplay_input_gated();
    if (action_pressed) {
        // Java checks direction bits before KEY_OK. Once no direction bit is
        // present, the KEY_OK branch clears keysPressed immediately; UVoid()
        // may still reject the resulting action while movement or another
        // gate is active, but it is not queued for a later frame.
        gameplay_action_pending_ = false;
        if (!input_gated_after_step) {
            handle_action();
        }
        return;
    }
    if (suicide_pressed) {
        if (input_gated_after_step) {
            return;
        }
        gameplay_suicide_pending_ = false;
        handle_press(0x08);
        return;
    }
    if (input_gated_after_step) {
        return;
    }
    if (!gameplay_->player_frozen()) {
        // UVoid() reaches case 0 only when no direction/action branch was
        // selected; a tool action uses aByte 5/6 and must not reset aXInt.
        gameplay_->reset_push_hold_counter();
    }
    if (frame_.menu.player_animation >= 4 &&
        frame_.menu.player_crush_ticks == 0) {
        set_player_animation(static_cast<std::uint8_t>(
            frame_.menu.player_facing - 1));
    }
}

bool Runtime::move_player(MoveDirection direction, bool turn_requested) {
    if (!gameplay_) {
        return false;
    }
    if (gameplay_->player_motion_ticks() > 0 ||
        gameplay_->hurt_ticks() > 0 || gameplay_->burn_ticks() > 0 || gameplay_->death_ticks() > 0 ||
        gameplay_->suicide_ticks() > 0 ||
        gameplay_->health() == 0 ||
        gameplay_->entering() || gameplay_->exiting() ||
        gameplay_->combat_gate_cutscene_active() ||
        gameplay_->chest_opening() || gameplay_->actioning()) {
        return false;
    }
    const auto facing = direction == MoveDirection::Up ? 1u :
        direction == MoveDirection::Right ? 2u :
        direction == MoveDirection::Down ? 3u : 4u;
    if (turn_requested && frame_.menu.player_facing != facing) {
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
        set_player_animation(static_cast<std::uint8_t>(facing - 1u));
        gameplay_->begin_player_turn(direction);
        gameplay_->mark_player_input_committed_after_world_step();
        frame_.menu.last_move_blocked = false;
        update_player_pose();
        return true;
    }
    const bool player_was_frozen = gameplay_->player_frozen();
    const auto result = gameplay_->move(direction);
    if (!player_was_frozen) {
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
    }
    gameplay_->mark_player_input_committed_after_world_step();
    if (result == MoveResult::Pushed) {
        set_player_animation(direction == MoveDirection::Right ? 8u : 9u);
    } else if (result == MoveResult::Moved || result == MoveResult::Collected ||
               result == MoveResult::Completed) {
        set_player_animation(static_cast<std::uint8_t>(facing + 3u));
    } else if (result == MoveResult::Damaged) {
        if (gameplay_->player_motion_ticks() > 0) {
            const auto knockback = gameplay_->player_motion_direction();
            frame_.menu.player_facing = knockback == MoveDirection::Up ? 1u :
                knockback == MoveDirection::Right ? 2u :
                knockback == MoveDirection::Down ? 3u : 4u;
        }
        set_player_animation(10);
    } else if (result == MoveResult::Blocked) {
        if (gameplay_->push_attempted() &&
            (direction == MoveDirection::Left ||
             direction == MoveDirection::Right)) {
            // cGame.a(dx, dy, false) still selects the push animation when
            // the two-cell destination test fails. The hero stays put while
            // a vertically moving rock continues its own motion.
            set_player_animation(direction == MoveDirection::Right ? 8u : 9u);
        } else {
            set_player_animation(static_cast<std::uint8_t>(facing - 1u));
        }
    }
    frame_.menu.last_move_blocked = result == MoveResult::Blocked;
    update_player_pose();
    play_gameplay_events(static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0));
    // A move that changes screens bypasses the tick's frame publication.
    if (result == MoveResult::Completed || result == MoveResult::Died) {
        publish_gameplay_frame();
        persist_immediate_level_progress();
    }
    if (result == MoveResult::Completed) {
        complete_active_level();
    } else if (result == MoveResult::Died) {
        frame_.menu.screen = ScreenState::GameOver;
        frame_.menu.selected_item = 0;
    }
    return true;
}

void Runtime::play_gameplay_events(std::uint64_t now_ms) {
    if (!gameplay_) {
        return;
    }
    for (const auto event : gameplay_->take_events()) {
        const auto sound = sound_for_gameplay_event(event);
        static_cast<void>(audio_.play(sound, now_ms));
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
        frame_.menu.world_treasure_mask = world_treasure_mask(*save_record_, worlds_);
        save_record_->bytes[2] |= frame_.menu.world_treasure_mask;
        if (store_save_record()) {
            immediate_save_applied_count_ =
                gameplay_->immediate_saved_markers().size();
        }
    }
}

std::optional<MoveDirection> Runtime::held_move_direction() const noexcept {
    if (input_.up) {
        return MoveDirection::Up;
    }
    if (input_.down) {
        return MoveDirection::Down;
    }
    if (input_.left) {
        return MoveDirection::Left;
    }
    if (input_.right) {
        return MoveDirection::Right;
    }
    return std::nullopt;
}

void Runtime::restore_checkpoint() {
    if (!gameplay_) {
        load_active_level();
        return;
    }
    gameplay_->restore_checkpoint();
    reset_story();
    gameplay_step_accumulator_ = 0.0;
    frame_.menu.last_move_blocked = false;
    update_player_pose();
    publish_gameplay_frame();
    play_level_theme();
    frame_.menu.screen = ScreenState::Game;
    frame_.menu.selected_item = 0;
}

void Runtime::finish_checkpoint_restore() {
    reset_story();
    gameplay_step_accumulator_ = 0.0;
    frame_.menu.last_move_blocked = false;
    // cGame.method_347() displays animation 2 during the restore effect but
    // writes field_233 direction 2, so the next right input must not turn first.
    frame_.menu.player_facing = 2;
    update_player_pose();
    set_player_animation(2);
    publish_gameplay_frame();
    frame_.menu.screen = ScreenState::Game;
    frame_.menu.selected_item = 0;
}

void Runtime::play_level_theme() {
    audio_.stop();
    static_cast<void>(audio_.play(
        AudioSystem::world_theme(frame_.menu.world_index),
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
}

void Runtime::publish_gameplay_frame() {
    if (!gameplay_) {
        return;
    }
    frame_.active_level = gameplay_->level();
    frame_.menu.player_x = gameplay_->player_x();
    frame_.menu.player_y = gameplay_->player_y();
    frame_.menu.next_checkpoint_order = gameplay_->next_checkpoint_order();
    frame_.menu.checkpoint_notice_active = gameplay_->checkpoint_notice_active();
    frame_.menu.collected = gameplay_->diamonds_collected();
    frame_.menu.level_collectibles = gameplay_->diamond_total();
    frame_.menu.special_collected = gameplay_->special_collectibles_collected();
    frame_.menu.special_total = gameplay_->special_collectible_total();
    frame_.menu.level_hits = gameplay_->level_hits();
    frame_.menu.level_retries = gameplay_->level_retries();
    frame_.menu.gameplay_tick = gameplay_->world_ticks();
    frame_.menu.color_switch_progress = gameplay_->color_switch_progress();
    frame_.menu.color_switch_direction = gameplay_->color_switch_direction();
    const auto angkor_level5 = gameplay_->angkor_level5_state();
    frame_.menu.angkor_level5_active = angkor_level5.active;
    frame_.menu.angkor_level5_stage = angkor_level5.trigger_stage;
    frame_.menu.angkor_level5_fire_line = angkor_level5.fire_line;
    frame_.menu.angkor_level5_pillar_animation = angkor_level5.pillar_animation;
    frame_.menu.angkor_level5_pillar_animation_tick =
        angkor_level5.pillar_animation_tick;
    frame_.menu.angkor_level5_fire_animation = angkor_level5.fire_animation;
    frame_.menu.angkor_level5_flash_ticks = angkor_level5.flash_ticks;
    frame_.menu.angkor_boss = gameplay_->angkor_boss_state();
    frame_.menu.bavaria_boss = gameplay_->bavaria_boss_state();
    frame_.menu.tibet_boss = gameplay_->tibet_boss_state();
    frame_.menu.player_health = gameplay_->health();
    frame_.menu.player_max_health = gameplay_->max_health();
    frame_.menu.player_lives = gameplay_->lives();
    frame_.menu.player_tool_state = gameplay_->tool_state();
    frame_.menu.gold_keys = gameplay_->gold_keys();
    frame_.menu.silver_keys = gameplay_->silver_keys();
    frame_.menu.player_invulnerability_ticks = gameplay_->invulnerability_ticks();
    frame_.menu.player_hurt_ticks = gameplay_->hurt_ticks();
    frame_.menu.player_burn_ticks = gameplay_->burn_ticks();
    frame_.menu.player_death_ticks = gameplay_->death_ticks();
    frame_.menu.player_suicide_ticks = gameplay_->suicide_ticks();
    frame_.menu.player_crush_ticks = gameplay_->crush_ticks();
    const auto player_turning = gameplay_->player_turning();
    frame_.menu.player_motion_ticks = player_turning
        ? 0
        : gameplay_->player_motion_ticks();
    frame_.menu.player_turn_ticks = player_turning
        ? gameplay_->player_motion_ticks()
        : 0;
    frame_.menu.player_motion_direction = gameplay_->player_motion_direction();
    frame_.menu.player_frozen = gameplay_->player_frozen();
    frame_.menu.freeze_inputs_remaining = gameplay_->freeze_inputs_remaining();
    frame_.menu.freeze_offset_x = gameplay_->freeze_offset_x();
    frame_.menu.freeze_offset_y = gameplay_->freeze_offset_y();
    frame_.menu.player_entering = gameplay_->entering();
    frame_.menu.player_exiting = gameplay_->exiting();
    frame_.menu.player_opening_chest = gameplay_->chest_opening();
    frame_.menu.player_searching_chest = gameplay_->chest_searching();
    frame_.menu.player_displaying_chest_reward = gameplay_->chest_displaying_reward();
    frame_.menu.chest_action_ticks = gameplay_->chest_action_ticks();
    frame_.menu.chest_search_animation = gameplay_->chest_search_animation();
    frame_.menu.chest_reward_base = gameplay_->chest_reward_base();
    frame_.menu.chest_reward_amount = gameplay_->chest_reward_amount();
    frame_.menu.player_actioning = gameplay_->actioning();
    frame_.menu.player_action_ticks = gameplay_->action_ticks();
    frame_.menu.player_action_direction = gameplay_->action_direction();
    frame_.menu.combat_gate_cutscene_active =
        gameplay_->combat_gate_cutscene_active();
    frame_.menu.prologue_crossing_active = gameplay_->prologue_crossing_active() &&
        !gameplay_->has_story_request() && !story_.active();
    frame_.menu.prologue_player_hidden = gameplay_->prologue_player_hidden();
    frame_.menu.combat_camera_focus_x = gameplay_->combat_camera_focus_x();
    frame_.menu.combat_camera_focus_y = gameplay_->combat_camera_focus_y();
    frame_.menu.combat_gate_message_text = gameplay_->combat_gate_message_text();
    frame_.menu.combat_gate_message_ticks = gameplay_->combat_gate_message_ticks();
    frame_.object_motions = gameplay_->object_motions();
    frame_.gameplay_effects = gameplay_->effects();
    frame_.ice_beams = gameplay_->ice_beams();
    frame_.water_flows = gameplay_->water_flows();
    frame_.water_flow_directions = gameplay_->water_flow_directions();
    update_compass_target();
}

void Runtime::update_player_pose() {
    if (gameplay_->burn_ticks() > 0) {
        set_player_animation(64);
    } else if (gameplay_->player_frozen()) {
        set_player_animation(0);
    } else if (gameplay_->hurt_ticks() > 0) {
        set_player_animation(10);
    } else if (gameplay_->death_ticks() > 0) {
        set_player_animation(12);
    } else if (gameplay_->suicide_ticks() > 0) {
        set_player_animation(19);
    } else if (gameplay_->crush_ticks() > 0 &&
               (gameplay_->player_turning() || gameplay_->player_motion_ticks() == 0)) {
        set_player_animation(11);
    } else if (gameplay_->entering() || gameplay_->exiting()) {
        const auto direction = gameplay_->transition_direction();
        const auto facing = direction == MoveDirection::Up ? 1u :
            direction == MoveDirection::Right ? 2u :
            direction == MoveDirection::Down ? 3u : 4u;
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
        set_player_animation(static_cast<std::uint8_t>(facing + 3u));
    } else if (gameplay_->chest_searching()) {
        set_player_animation(gameplay_->chest_search_animation());
    } else if (gameplay_->chest_displaying_reward()) {
        set_player_animation(47);
    } else if (gameplay_->actioning()) {
        const auto direction = gameplay_->action_direction();
        const auto facing = direction == MoveDirection::Up ? 1u :
            direction == MoveDirection::Right ? 2u :
            direction == MoveDirection::Down ? 3u : 4u;
        frame_.menu.player_facing = static_cast<std::uint8_t>(facing);
        set_player_animation(gameplay_->action_animation());
    } else if (frame_.menu.player_animation == 64) {
        set_player_animation(static_cast<std::uint8_t>(frame_.menu.player_facing - 1));
    } else if (player_action_animation_is_finite(
                   frame_.menu.player_animation)) {
        set_player_animation(static_cast<std::uint8_t>(frame_.menu.player_facing - 1));
    } else if (frame_.menu.player_animation == 10 ||
               frame_.menu.player_animation == 12 ||
               frame_.menu.player_animation == 19 ||
               frame_.menu.player_animation == 47) {
        set_player_animation(static_cast<std::uint8_t>(frame_.menu.player_facing - 1));
    }
}

void Runtime::update_compass_target() {
    frame_.menu.has_compass = gameplay_->has_compass();
    frame_.menu.compass_dx = 0;
    frame_.menu.compass_dy = 0;
    if (!frame_.menu.has_compass) {
        return;
    }
    const auto& level = gameplay_->level();
    const auto point_at = [&](std::size_t tile) {
        const auto dx = static_cast<int>(tile % level.width) - frame_.menu.player_x;
        const auto dy = static_cast<int>(tile / level.width) - frame_.menu.player_y;
        frame_.menu.compass_dx = static_cast<std::int8_t>(
            std::clamp(dx, -127, 127));
        frame_.menu.compass_dy = static_cast<std::int8_t>(
            std::clamp(dy, -127, 127));
    };

    const auto& triggers = level.trigger_tiles;
    const auto next_checkpoint = (static_cast<int>(frame_.menu.next_checkpoint_order) << 8) | 4;
    const auto checkpoint = std::find(triggers.begin(), triggers.end(), next_checkpoint);
    if (checkpoint != triggers.end()) {
        point_at(static_cast<std::size_t>(checkpoint - triggers.begin()));
        return;
    }
    if (frame_.menu.story_prologue && frame_.menu.next_checkpoint_order >= 2) {
        // The tutorial has a scripted ending instead of a regular exit marker.
        frame_.menu.compass_dx = 2;
        frame_.menu.compass_dy = -1;
        return;
    }
    for (const auto exit_code : {detail::kExitTrigger, detail::kAutoWalkExitTrigger}) {
        const auto exit = std::find_if(triggers.begin(), triggers.end(), [exit_code](int trigger) {
            return (trigger & 0xff) == exit_code;
        });
        if (exit != triggers.end()) {
            point_at(static_cast<std::size_t>(exit - triggers.begin()));
            return;
        }
    }
}

void Runtime::set_player_animation(std::uint8_t animation) {
    if (gameplay_) {
        const auto& level = gameplay_->level();
        const auto player_x = gameplay_->player_x();
        const auto player_y = gameplay_->player_y();
        const bool interior = player_x > 0 && player_y > 0 &&
            player_x + 1 < level.width && player_y + 1 < level.height;
        if (interior) {
            const auto player_tile = static_cast<std::size_t>(player_x) +
                static_cast<std::size_t>(player_y) * level.width;
            const auto below_tile = player_tile + level.width;
            const auto environment_cell =
                player_tile < level.environment_tiles.size()
                ? level.environment_tiles[player_tile]
                : 0;
            animation = map_player_animation_request(
                animation,
                frame_.menu.player_facing,
                true,
                environment_cell,
                level.base_tiles[below_tile]);
        }
    }
    if (frame_.menu.player_animation == animation) {
        return;
    }
    frame_.menu.player_animation = animation;
    frame_.menu.player_animation_started_at = frame_.menu.visual_tick;
}

void Runtime::refresh_player_support() {
    if (!gameplay_) {
        return;
    }
    const auto& level = gameplay_->level();
    const auto player_x = gameplay_->player_x();
    const auto player_y = gameplay_->player_y();
    if (player_x == 0 || player_y == 0 ||
        player_x + 1 >= level.width || player_y + 1 >= level.height) {
        return;
    }
    const auto below = static_cast<std::size_t>(player_x) +
        static_cast<std::size_t>(player_y + 1) * level.width;
    player_has_support_ = static_cast<std::int8_t>(level.base_tiles[below]) >= 0;
}

void Runtime::post_update_player_animation() {
    const auto requested = post_update_player_animation_request(
        frame_.menu.player_animation,
        frame_.menu.player_facing,
        player_has_support_);
    set_player_animation(requested);
}

void Runtime::complete_active_level() {
    auto& menu = frame_.menu;
    menu.result_started_at = menu.visual_tick;
    menu.result_revealed = false;
    menu.new_result_awards = 0;
    reset_story();
    audio_.stop();
    static_cast<void>(audio_.play(
        SoundId::LevelClear,
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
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

    save_record_->player_lives = gameplay_->lives();
    save_record_->max_health = gameplay_->max_health();
    save_record_->tool_state = gameplay_->tool_state();
    save_record_->diving_gear = gameplay_->diving_gear();
    save_record_->bytes[3] = save_record_->player_lives;
    save_record_->bytes[8] = save_record_->max_health;
    save_record_->bytes[9] = save_record_->tool_state;
    save_record_->bytes[10] = save_record_->diving_gear ? 1 : 0;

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
    auto& world = save_record_->worlds[menu.world_index];
    auto& flags = world.levels[*archive_level].flags;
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
    frame_.menu.total_collected += after_diamonds - before_diamonds;
    frame_.menu.total_special_collected = save_record_->special_collectibles_collected;
    frame_.menu.player_lives = save_record_->player_lives;
    store_save_record();
    frame_.menu.screen = ScreenState::LevelComplete;
    frame_.menu.selected_item = 0;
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
    }
    return stored;
}

void Runtime::load_preferences() {
    std::string error;
    const auto bytes = save_.load(kPreferencesFileName, error);
    if (!bytes || bytes->size() < 6 ||
        !std::equal(kPreferencesMagic.begin(), kPreferencesMagic.begin() + 3, bytes->begin())) {
        return;
    }
    const auto version = (*bytes)[3];
    if ((version == 1 && bytes->size() != 6) ||
        (version == 2 && (bytes->size() < 7 || bytes->size() != 7u + (*bytes)[6])) ||
        (version != 1 && version != 2)) {
        return;
    }
    frame_.menu.sound_enabled = (*bytes)[4] != 0;
    audio_.set_enabled(frame_.menu.sound_enabled);
    const auto voice = (*bytes)[5] == 1
        ? MidiVoice::LloydBank
        : MidiVoice::Nokia3110cFirmware;
    if (audio_.set_midi_voice(voice)) {
        frame_.menu.midi_voice = static_cast<std::uint8_t>(voice);
    }
    if (version == 2) {
        language_locale_.assign(bytes->begin() + 7, bytes->end());
    }
}

void Runtime::store_preferences() {
    std::vector<std::uint8_t> bytes{
        kPreferencesMagic[0], kPreferencesMagic[1],
        kPreferencesMagic[2], kPreferencesMagic[3],
        static_cast<std::uint8_t>(frame_.menu.sound_enabled),
        frame_.menu.midi_voice,
        static_cast<std::uint8_t>(language_locale_.size()),
    };
    bytes.insert(bytes.end(), language_locale_.begin(), language_locale_.end());
    std::string error;
    static_cast<void>(save_.store_bytes(kPreferencesFileName, bytes, error));
}

bool Runtime::select_language(std::size_t index, bool persist) {
    if (index >= frame_.available_languages.size()) {
        return false;
    }
    const auto& locale = frame_.available_languages[index].locale;
    std::string error;
    auto catalog = TextCatalog::load_exact(asset_report_.root, locale, error);
    if (!catalog) {
        const auto message = "language: " + error;
        if (std::find(asset_report_.errors.begin(), asset_report_.errors.end(), message) ==
            asset_report_.errors.end()) {
            asset_report_.errors.push_back(message);
        }
        return false;
    }
    auto localized_text = default_text_;
    const auto& entries = catalog->entries();
    localized_text.resize(std::max(localized_text.size(), entries.size()));
    for (std::size_t entry = 0; entry < entries.size(); ++entry) {
        if (!entries[entry].empty()) {
            localized_text[entry] = entries[entry];
        }
    }
    frame_.localized_text = std::move(localized_text);
    language_locale_ = locale;
    frame_.menu.language_index = index;
    if (persist) {
        store_preferences();
    }
    return true;
}

bool Runtime::set_host_language(std::size_t index) {
    return select_language(index, true);
}

void Runtime::set_host_sound_enabled(bool enabled) {
    auto& menu = frame_.menu;
    if (menu.sound_enabled == enabled) {
        return;
    }
    menu.sound_enabled = enabled;
    audio_.set_enabled(enabled);
    store_preferences();
    const auto screen = menu.screen == ScreenState::Help || menu.screen == ScreenState::Confirm
        ? menu.return_screen : menu.screen;
    if (enabled && (screen == ScreenState::Title || screen == ScreenState::MainMenu)) {
        static_cast<void>(audio_.play(
            SoundId::TitleTheme,
            static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
    }
}

bool Runtime::set_host_midi_voice(std::uint8_t voice_index) {
    if (voice_index != static_cast<std::uint8_t>(MidiVoice::Nokia3110cFirmware) &&
        voice_index != static_cast<std::uint8_t>(MidiVoice::LloydBank)) {
        return false;
    }
    if (voice_index == frame_.menu.midi_voice) {
        return true;
    }
    const auto active_sound = audio_.current_sound();
    if (!audio_.set_midi_voice(static_cast<MidiVoice>(voice_index))) {
        return false;
    }
    frame_.menu.midi_voice = voice_index;
    store_preferences();
    static_cast<void>(audio_.play(
        active_sound.value_or(SoundId::Switch),
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
    return true;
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
    frame_.world_level_flags.clear();
    frame_.world_level_special_collected_counts.clear();
    frame_.world_level_special_collectible_totals.clear();
    if (!save_record_ || frame_.menu.world_index >= save_record_->worlds.size()) {
        return;
    }
    const auto& levels = save_record_->worlds[frame_.menu.world_index].levels;
    frame_.world_level_flags.reserve(levels.size());
    frame_.world_level_special_collected_counts.reserve(levels.size());
    frame_.world_level_special_collectible_totals.reserve(levels.size());
    for (const auto& level : levels) {
        frame_.world_level_flags.push_back(level.flags);
        frame_.world_level_special_collected_counts.push_back(level.special_collected_count);
        frame_.world_level_special_collectible_totals.push_back(level.special_collectible_total);
    }
    frame_.menu.total_collected = save_record_->diamonds_collected;
    frame_.menu.total_special_collected = save_record_->special_collectibles_collected;
    frame_.menu.total_special_collectibles = save_record_->total_special_collectibles;
    frame_.menu.player_lives = save_record_->player_lives;
}

void Runtime::return_to_menu() {
    reset_story();
    frame_.menu.story_prologue = false;
    audio_.stop();
    static_cast<void>(audio_.play(
        SoundId::TitleTheme,
        static_cast<std::uint64_t>(elapsed_seconds_ * 1000.0)));
    frame_.menu.screen = ScreenState::MainMenu;
    frame_.menu.selected_item = frame_.menu.save_ready ? 0 : 1;
    frame_.menu.confirmation_action = ConfirmationAction::None;
    frame_.active_level.reset();
    frame_.active_map.reset();
    gameplay_.reset();
    immediate_progress_applied_count_ = 0;
    immediate_save_applied_count_ = 0;
}

std::size_t Runtime::level_count_for_current_world() const {
    if (frame_.menu.world_index >= maps_.size() || !map_ready_[frame_.menu.world_index]) {
        return 0;
    }
    return maps_[frame_.menu.world_index].nodes.size();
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

const FrameState& Runtime::frame() const {
    return frame_;
}

std::wstring Runtime::window_title() const {
    std::wstringstream ss;
    ss << L"Diamond Rush Port | " << screen_label()
       << L" | " << asset_status_label();
    if (frame_.menu.screen == ScreenState::Game) {
        ss << L" | arrows turn/move | Space/Z action | Backspace self-destruct | Esc pause";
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
    case ScreenState::Shop: return L"shop";
    case ScreenState::LevelSelect: return L"level select";
    case ScreenState::LevelPreview: return L"level preview";
    case ScreenState::Game: return L"game";
    case ScreenState::Pause: return L"pause";
    case ScreenState::LevelComplete: return L"level complete";
    case ScreenState::GameOver: return L"game over";
    case ScreenState::Help: return L"help";
    case ScreenState::Confirm: return L"confirm";
    }
    return L"unknown";
}

} // namespace dr
