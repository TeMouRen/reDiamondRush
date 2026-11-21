#include "core/runtime.hpp"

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
#include "text/text_catalog.hpp"
#include "world/world_archive.hpp"
#include "world/world_map.hpp"

namespace dr {

namespace {

constexpr double kGameplayStepSeconds = 1.0 / 20.0;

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

std::string load_midlet_property(const std::filesystem::path& resource_root, std::string_view field) {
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

    frame_.game_name = load_midlet_property(resource_root, "MIDlet-Name: ");
    game_version_ = load_midlet_property(resource_root, "MIDlet-Version: ");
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

    load_save_record();
    if (!audio_.ready() && !audio_.error().empty()) {
        asset_report_.errors.push_back("audio: " + audio_.error());
    }
    static_cast<void>(audio_.play(SoundId::TitleTheme, 0));
    update_clear_color();
}

void Runtime::tick(double dt_seconds) {
    const auto& menu = frame_.menu;
    const auto clamped_dt = menu.screen == ScreenState::LevelOverview
        ? 0.0 : std::clamp(dt_seconds, 0.0, 0.25);
    elapsed_seconds_ += clamped_dt;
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
    if (menu.screen == ScreenState::LevelSelect && menu.world_map_move) {
        update_world_map_move();
    }
    if (menu.screen == ScreenState::Ending || menu.screen == ScreenState::Credits) {
        update_ending();
    } else if (menu.screen == ScreenState::WorldSelect && menu.world_seal_gem) {
        update_world_seal();
    }
    if (world_treasure_save_retry_at_ && menu.visual_tick >= *world_treasure_save_retry_at_) {
        world_treasure_save_retry_at_ = menu.visual_tick + 20;
        store_save_record();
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
    case ScreenState::LevelOverview: return L"level map";
    case ScreenState::Pause: return L"pause";
    case ScreenState::LevelComplete: return L"level complete";
    case ScreenState::Ending: return L"ending";
    case ScreenState::Credits: return L"credits";
    case ScreenState::GameOver: return L"game over";
    case ScreenState::Help: return L"help";
    case ScreenState::Confirm: return L"confirm";
    }
    return L"unknown";
}

} // namespace dr
