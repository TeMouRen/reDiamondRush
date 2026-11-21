#include "skel/win/win_replay.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include "core/runtime.hpp"
#include "render/win_renderer.hpp"

namespace dr::win {
namespace {

constexpr int kWidth = render::CanvasViewport::kWidth;
constexpr int kHeight = render::CanvasViewport::kHeight;
constexpr int kStride = (kWidth * 3 + 3) & ~3;
constexpr double kFrameSeconds = 1.0 / 20.0;

HANDLE std_handle(DWORD which) noexcept {
    const auto handle = GetStdHandle(which);
    return handle == INVALID_HANDLE_VALUE ? nullptr : handle;
}

void write_handle(HANDLE handle, std::string_view text) noexcept {
    while (handle && !text.empty()) {
        DWORD written = 0;
        if (!WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) || !written) {
            break;
        }
        text.remove_prefix(written);
    }
}

class ConsoleInput {
public:
    explicit ConsoleInput(HANDLE handle) : handle_(handle) {}

    bool read_line(std::string& line) {
        line.clear();
        for (;;) {
            if (next_ == end_) {
                DWORD count = 0;
                if (!ReadFile(handle_, buffer_.data(), static_cast<DWORD>(buffer_.size()), &count, nullptr)) {
                    if (GetLastError() == ERROR_BROKEN_PIPE) return !line.empty();
                    throw std::runtime_error("Could not read replay commands from standard input");
                }
                if (!count) return !line.empty();
                next_ = 0;
                end_ = count;
            }
            const auto ch = buffer_[next_++];
            if (ch == '\n') return true;
            if (line.size() == 4096) throw std::runtime_error("Replay command is too long");
            line.push_back(ch);
        }
    }

private:
    HANDLE handle_;
    std::array<char, 4096> buffer_;
    std::size_t next_ = 0;
    std::size_t end_ = 0;
};

void check(HRESULT result, const char* error) {
    if (FAILED(result)) throw std::runtime_error(error);
}

void shot(const std::filesystem::path& path, const FrameState& frame) {
    const std::unique_ptr<std::remove_pointer_t<HDC>, decltype(&DeleteDC)> dc(
        CreateCompatibleDC(nullptr), DeleteDC);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = kWidth;
    info.bmiHeader.biHeight = -kHeight;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 24;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    const std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)> bitmap(
        CreateDIBSection(dc.get(), &info, DIB_RGB_COLORS, &pixels, nullptr, 0), DeleteObject);
    if (!dc || !bitmap || !pixels) throw std::runtime_error("Could not create replay canvas");
    const auto previous = SelectObject(dc.get(), bitmap.get());
    if (!previous || previous == HGDI_ERROR) throw std::runtime_error("Could not select replay canvas");
    struct RestoreBitmap {
        HDC dc;
        HGDIOBJ previous;
        ~RestoreBitmap() { SelectObject(dc, previous); }
    } restore{dc.get(), previous};
    const std::unique_ptr<std::remove_pointer_t<HFONT>, decltype(&DeleteObject)> font(
        CreateFontW(-18, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                    OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                    DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI"), DeleteObject);
    render::FramePainter painter;
    painter.paint_frame(dc.get(), RECT{0, 0, kWidth, kHeight}, font.get(), frame, {}, true);
    if (!GdiFlush()) throw std::runtime_error("Could not finish drawing replay canvas");

    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> image;
    ComPtr<IPropertyBag2> properties;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(factory.GetAddressOf())), "Could not start PNG imaging");
    check(factory->CreateStream(stream.GetAddressOf()), "Could not create PNG stream");
    check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "Could not open PNG for writing");
    check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.GetAddressOf()),
          "Could not create PNG encoder");
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "Could not initialize PNG encoder");
    check(encoder->CreateNewFrame(image.GetAddressOf(), properties.GetAddressOf()), "Could not create PNG frame");
    check(image->Initialize(properties.Get()), "Could not initialize PNG frame");
    check(image->SetSize(kWidth, kHeight), "Could not set PNG size");
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    check(image->SetPixelFormat(&format), "Could not set PNG pixel format");
    if (!IsEqualGUID(format, GUID_WICPixelFormat24bppBGR)) throw std::runtime_error("Unexpected PNG pixel format");
    check(image->WritePixels(kHeight, kStride, kHeight * kStride, static_cast<BYTE*>(pixels)),
          "Could not write PNG pixels");
    check(image->Commit(), "Could not finish PNG frame");
    check(encoder->Commit(), "Could not finish PNG file");
}

void json_string(std::ostream& out, std::string_view value) {
    out << '"';
    constexpr std::string_view hex = "0123456789abcdef";
    for (const unsigned char ch : value) {
        if (ch == '"' || ch == '\\') out << '\\' << ch;
        else if (ch < 32) out << "\\u00" << hex[ch >> 4] << hex[ch & 15];
        else out << ch;
    }
    out << '"';
}

std::string_view screen_name(ScreenState screen) {
    switch (screen) {
    case ScreenState::Title: return "title";
    case ScreenState::MainMenu: return "menu";
    case ScreenState::WorldSelect: return "world-select";
    case ScreenState::Shop: return "shop";
    case ScreenState::LevelSelect: return "level-select";
    case ScreenState::LevelPreview: return "level-preview";
    case ScreenState::Game: return "game";
    case ScreenState::LevelOverview: return "level-overview";
    case ScreenState::Pause: return "pause";
    case ScreenState::LevelComplete: return "level-complete";
    case ScreenState::Ending: return "ending";
    case ScreenState::Credits: return "credits";
    case ScreenState::GameOver: return "game-over";
    case ScreenState::Help: return "help";
    case ScreenState::Confirm: return "confirm";
    }
    return "unknown";
}

std::string status_line(const FrameState& frame, std::uint64_t tick, std::string_view label) {
    const auto& menu = frame.menu;
    const auto& story = frame.story;
    const auto& dialogue = story.dialogue;
    std::ostringstream out;
    out << std::boolalpha << "{\"label\":";
    json_string(out, label);
    out << ",\"tick\":" << tick << ",\"screen\":";
    json_string(out, screen_name(menu.screen));
    out << ",\"selection\":" << menu.selected_item
        << ",\"world\":" << menu.world_index << ",\"level\":" << menu.archive_level_index
        << ",\"prologue\":" << menu.story_prologue
        << ",\"x\":" << menu.player_x << ",\"y\":" << menu.player_y
        << ",\"animation\":" << +menu.player_animation << ",\"facing\":" << +menu.player_facing
        << ",\"motion\":" << +menu.player_motion_ticks << ",\"turn\":" << +menu.player_turn_ticks
        << ",\"blocked\":" << menu.last_move_blocked << ",\"checkpoint\":" << menu.next_checkpoint_order
        << ",\"checkpoint_notice\":" << menu.checkpoint_notice_active
        << ",\"lives\":" << +menu.player_lives << ",\"health\":" << +menu.player_health
        << ",\"diamonds\":" << menu.collected
        << ",\"actioning\":" << menu.player_actioning
        << ",\"combat_gate\":" << menu.combat_gate_cutscene_active
        << ",\"moving_objects\":" << std::count_if(
            frame.object_motions.begin(), frame.object_motions.end(), [](const auto& object) {
                return object.phase != ObjectMotionPhase::Idle;
            })
        << ",\"chest_opening\":" << menu.player_opening_chest
        << ",\"chest_reward\":" << menu.player_displaying_chest_reward
        << ",\"reward_amount\":" << menu.chest_reward_amount
        << ",\"has_compass\":" << menu.has_compass
        << ",\"compass_dx\":" << +menu.compass_dx << ",\"compass_dy\":" << +menu.compass_dy
        << ",\"story\":" << story.active << ",\"letterbox\":" << story.has_black_bars()
        << ",\"portrait\":" << story.portrait_visible << ",\"hint\":" << dialogue.hint
        << ",\"dialogue\":" << dialogue.visible << ",\"text_index\":";
    if (dialogue.text_index) out << *dialogue.text_index;
    else out << "null";
    out << ",\"text_token\":";
    json_string(out, dialogue.text_token);
    out << ",\"text_lines\":" << dialogue.reveal_lines << ",\"text_total\":" << dialogue.total_lines
        << ",\"crossing\":" << menu.prologue_crossing_active
        << ",\"hero_hidden\":" << menu.prologue_player_hidden
        << ",\"effects\":" << frame.gameplay_effects.size();
    const auto& boss = menu.angkor_boss;
    if (menu.screen == ScreenState::Game && (boss.active || boss.defeated) && frame.active_level) {
        out << ",\"boss_phase\":" << +boss.phase << ",\"boss_ticks\":" << boss.phase_ticks
            << ",\"boss_hp\":" << +boss.health << ",\"boss_anim\":" << +boss.animation
            << ",\"boss_frame\":" << +boss.animation_frame
            << ",\"boss_x\":" << boss.anchor_x << ",\"boss_y\":" << boss.anchor_y
            << ",\"rocks\":[";
        const auto& level = *frame.active_level;
        bool first = true;
        for (std::size_t tile = 0; tile < level.base_tiles.size(); ++tile) {
            if (level.base_tiles[tile] != 0) continue;
            if (!first) out << ',';
            first = false;
            out << '[' << tile % level.width << ',' << tile / level.width << ','
                << ((level.state_tiles[tile] & 0x38) >> 3) << ']';
        }
        out << ']';
    }
    out << "}\n";
    return out.str();
}

int key_code(std::string_view key) {
    if (key.size() == 1 && key.find_first_of("24568") == 0) return key.front();
    if (key == "left") return VK_LEFT;
    if (key == "right") return VK_RIGHT;
    if (key == "up") return VK_UP;
    if (key == "down") return VK_DOWN;
    if (key == "enter") return VK_RETURN;
    if (key == "space" || key == "fire") return VK_SPACE;
    if (key == "escape" || key == "esc") return VK_ESCAPE;
    if (key == "backspace") return VK_BACK;
    if (key == "star") return VK_MULTIPLY;
    throw std::runtime_error("Unknown replay key: " + std::string(key));
}

int frame_count(const std::string& token) {
    int count = 0;
    const auto last = token.data() + token.size();
    const auto result = std::from_chars(token.data(), last, count);
    if (result.ec != std::errc{} || result.ptr != last || count < 1 || count > 10000) {
        throw std::runtime_error("Frame count must be between 1 and 10000");
    }
    return count;
}

std::filesystem::path shot_filename(const std::string& name) {
    if (!std::string_view(name).ends_with(".png") || name.size() <= 4 ||
        name.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._-") != std::string::npos) {
        throw std::runtime_error("Expected a simple PNG filename (letters, digits, dots, underscores or dashes)");
    }
    return name;
}

}  // namespace

void report_replay_error(const char* message) noexcept {
    if (!std_handle(STD_ERROR_HANDLE)) AttachConsole(ATTACH_PARENT_PROCESS);
    const auto err = std_handle(STD_ERROR_HANDLE);
    write_handle(err, "Replay error: ");
    write_handle(err, message);
    write_handle(err, "\r\n");
}

int run_replay(const std::filesystem::path& resources,
               const std::filesystem::path& script,
               std::filesystem::path output) {
    if (!std_handle(STD_OUTPUT_HANDLE)) AttachConsole(ATTACH_PARENT_PROCESS);
    const auto stdout_handle = std_handle(STD_OUTPUT_HANDLE);
    const bool from_stdin = script == L"-";
    const auto stdin_handle = std_handle(STD_INPUT_HANDLE);
    std::ifstream commands;
    if (from_stdin) {
        if (!stdin_handle) throw std::runtime_error("Replay requires standard input with --replay -");
    } else {
        commands.open(script);
        if (!commands) throw std::runtime_error("Could not open the replay script");
    }
    if (resources.empty()) throw std::runtime_error("Could not locate the game resources");

    if (output.empty()) output = L"replay-" + std::to_wstring(GetCurrentProcessId());
    if (!std::filesystem::create_directories(output)) {
        throw std::runtime_error("Replay output directory must be new");
    }
    std::ofstream log(output / L"status.jsonl", std::ios::binary);
    if (!log) throw std::runtime_error("Could not create replay status log");
    Runtime game(resources, output / L"save");
    if (!game.frame().first_level) throw std::runtime_error("Game level resources did not load");

    std::uint64_t tick = 0;
    const auto step = [&](int count) {
        for (int index = 0; index < count; ++index) {
            if (game.frame().menu.exit_requested) break;
            game.tick(kFrameSeconds);
            ++tick;
        }
    };
    ConsoleInput input(stdin_handle);
    std::string line;
    std::size_t line_number = 0;
    while (from_stdin ? input.read_line(line) : static_cast<bool>(std::getline(commands, line))) {
        ++line_number;
        if (line_number == 1 && line.starts_with("\xef\xbb\xbf")) line.erase(0, 3);
        std::istringstream tokens(line);
        std::string command, arg, count, extra;
        tokens >> command;
        if (command.empty() || command.front() == '#') continue;
        tokens >> arg >> count >> extra;
        try {
            if (command == "step" && count.empty()) {
                step(frame_count(arg));
            } else if (command == "press" && extra.empty()) {
                const auto key = key_code(arg);
                const auto frames = frame_count(count);
                game.on_key_down(key);
                step(frames);
                game.on_key_up(key);
            } else if (command == "language" && count.empty()) {
                const auto& languages = game.frame().available_languages;
                const auto it = std::find_if(languages.begin(), languages.end(),
                    [&](const auto& language) { return language.locale == arg; });
                if (it == languages.end() || !game.set_host_language(it - languages.begin()))
                    throw std::runtime_error("Unknown replay language: " + arg);
#ifdef _DEBUG
            } else if (command == "teleport" && extra.empty()) {
                int x = -1, y = -1;
                std::istringstream coords(arg + " " + count);
                if (!(coords >> x >> y) || !coords.eof()) throw std::runtime_error("Expected two tile coordinates");
                game.debug_set_teleport_enabled(true);
                const bool moved = game.debug_teleport_player(x, y);
                game.debug_set_teleport_enabled(false);
                if (!moved) throw std::runtime_error("Cannot teleport to tile " + arg + "," + count);
#endif
            } else if (command == "status" && count.empty()) {
                if (arg.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz._-") !=
                    std::string::npos) {
                    throw std::runtime_error("Expected a simple status label");
                }
                const auto status = status_line(game.frame(), tick, arg);
                log << status << std::flush;
                if (!log) throw std::runtime_error("Could not write replay status log");
                write_handle(stdout_handle, status);
            } else if (command == "shot" && count.empty()) {
                shot(output / shot_filename(arg), game.frame());
            } else if (command == "quit" && arg.empty()) {
                return 0;
            } else {
                throw std::runtime_error("Invalid replay command: " + command);
            }
        } catch (const std::exception& ex) {
            throw std::runtime_error("Line " + std::to_string(line_number) + ": " + ex.what());
        }
    }
    if (!from_stdin && commands.bad()) throw std::runtime_error("Could not read the replay script");
    return 0;
}

}  // namespace dr::win
