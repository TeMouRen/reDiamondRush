#include "core/story_script.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <limits>
#include <span>
#include <string_view>

#include "core/asset_report.hpp"

namespace dr {
namespace {

class Reader final {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    [[nodiscard]] bool take(std::size_t count) const noexcept {
        return count <= bytes_.size() - position_;
    }

    [[nodiscard]] std::uint8_t u8() noexcept {
        return take(1) ? bytes_[position_++] : (failed_ = true, 0);
    }

    [[nodiscard]] std::uint16_t u16() noexcept {
        if (!take(2)) {
            failed_ = true;
            return 0;
        }
        const auto value = static_cast<std::uint16_t>(bytes_[position_]) |
                           static_cast<std::uint16_t>(bytes_[position_ + 1] << 8);
        position_ += 2;
        return static_cast<std::uint16_t>(value);
    }

    [[nodiscard]] std::uint32_t u32() noexcept {
        if (!take(4)) {
            failed_ = true;
            return 0;
        }
        const auto value = static_cast<std::uint32_t>(bytes_[position_]) |
                           (static_cast<std::uint32_t>(bytes_[position_ + 1]) << 8) |
                           (static_cast<std::uint32_t>(bytes_[position_ + 2]) << 16) |
                           (static_cast<std::uint32_t>(bytes_[position_ + 3]) << 24);
        position_ += 4;
        return value;
    }

    [[nodiscard]] std::string text(std::size_t count) {
        if (!take(count)) {
            failed_ = true;
            return {};
        }
        const auto* first = reinterpret_cast<const char*>(bytes_.data() + position_);
        position_ += count;
        return {first, count};
    }

    [[nodiscard]] std::size_t position() const noexcept { return position_; }
    [[nodiscard]] bool failed() const noexcept { return failed_; }

private:
    std::span<const std::uint8_t> bytes_;
    std::size_t position_ = 0;
    bool failed_ = false;
};

[[nodiscard]] int signed16(std::uint16_t value) noexcept {
    return static_cast<std::int16_t>(value);
}

[[nodiscard]] int interpolate(int from, int to, int tick, int duration) noexcept {
    if (duration <= 0) {
        return to;
    }
    tick = std::clamp(tick, 0, duration);
    return (to * tick + from * (duration - tick)) / duration;
}

[[nodiscard]] std::optional<std::size_t> localized_text_index(const std::string& token) {
    static constexpr std::array<std::size_t, 39> indices{
        79, 80, 91, 102, 112, 113, 114, 115, 116, 117,
        81, 82, 83, 84, 85, 86, 87, 88, 89, 90,
        92, 93, 94, 95, 96, 97, 98, 99, 100, 101,
        103, 104, 105, 106, 107, 108, 109, 110, 111,
    };
    const auto begin = token.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return std::nullopt;
    }
    const auto end = token.find_last_not_of(" \t\r\n") + 1;
    const auto text = std::string_view{token}.substr(begin, end - begin);
    int index = -1;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), index);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
        index < 0 || index >= static_cast<int>(indices.size())) {
        return std::nullopt;
    }
    return indices[static_cast<std::size_t>(index)];
}

}  // namespace

StoryPlayer::StoryPlayer(const std::filesystem::path& resource_root) {
    auto bytes = read_pack_entry(resource_root / "demo.f", 0, load_error_);
    if (bytes) {
        library_ = std::move(*bytes);
        if (library_.size() < 2) {
            load_error_ = "demo.f entry 0 has a truncated header";
            library_.clear();
        }
    }
}

bool StoryPlayer::ready() const noexcept { return !library_.empty(); }

const std::string& StoryPlayer::error() const noexcept { return load_error_; }

bool StoryPlayer::load_script(int script_id, std::string& error) {
    Reader library{library_};
    const auto script_count = library.u16();
    if (script_count == 0 || script_count > 4096) {
        error = "demo.f has an invalid script count";
        return false;
    }
    std::span<const std::uint8_t> payload;
    int step_count = 0;
    for (unsigned index = 0; index < script_count; ++index) {
        if (!library.take(8)) {
            error = "demo.f has a truncated script index";
            return false;
        }
        const int id = signed16(library.u16());
        const int count = signed16(library.u16());
        const auto length = library.u32();
        if (library.failed() || !library.take(length)) {
            error = "demo.f has a truncated script body";
            return false;
        }
        if (id == script_id) {
            if (count < 0 || count > 8192) {
                error = "demo.f script has an invalid step count";
                return false;
            }
            payload = std::span<const std::uint8_t>{library_}.subspan(library.position(), length);
            step_count = count;
            break;
        }
        // The reader is intentionally forward-only, as the Java loader is.
        for (std::uint32_t byte = 0; byte < length; ++byte) {
            (void)library.u8();
        }
    }
    if (payload.empty()) {
        error = "demo.f has no script " + std::to_string(script_id);
        return false;
    }

    Reader reader{payload};
    const auto sprite_count = reader.u16();
    if (!reader.take(static_cast<std::size_t>(sprite_count) * 2)) {
        error = "demo.f script has a truncated sprite list";
        return false;
    }
    for (unsigned i = 0; i < sprite_count; ++i) {
        (void)reader.u16();
    }

    std::vector<Step> parsed;
    parsed.reserve(static_cast<std::size_t>(step_count));
    for (int step = 0; step < step_count; ++step) {
        const auto first = reader.u8();
        if (reader.failed()) {
            error = "demo.f script has a truncated command";
            return false;
        }
        const int group_count = first == 0 ? reader.u8() : 1;
        if (group_count <= 0 || reader.failed()) {
            error = "demo.f script has an empty command group";
            return false;
        }
        Step commands;
        commands.reserve(static_cast<std::size_t>(group_count));
        for (int group = 0; group < group_count; ++group) {
            Command command;
            command.opcode = (group == 0 && first != 0) ? first : reader.u8();
            switch (command.opcode) {
            case 1:
                command.a = signed16(reader.u16()) * 24;
                command.b = signed16(reader.u16()) * 24;
                command.c = signed16(reader.u16());
                break;
            case 2:
                command.a = reader.u8();  // Lines advanced by one key press.
                command.b = signed16(reader.u16());  // Dialogue y.
                command.c = reader.u16();  // Text length.
                command.text = reader.text(static_cast<std::size_t>(command.c));
                break;
            case 4:
                command.a = signed16(reader.u16());
                command.b = signed16(reader.u16());
                command.c = signed16(reader.u16());
                command.d = signed16(reader.u16());
                command.e = signed16(reader.u16());
                command.f = signed16(reader.u16());
                command.g = signed16(reader.u16());
                break;
            case 5:
                command.a = signed16(reader.u16());
                command.b = signed16(reader.u16());
                command.c = reader.u8();
                break;
            case 6:
                command.a = static_cast<int>(reader.u32());
                break;
            case 7:
            case 14:
            case 15:
                break;
            case 9:
                command.a = signed16(reader.u16());
                command.b = signed16(reader.u16());
                command.c = signed16(reader.u16());
                break;
            case 10:
                command.a = reader.u8();
                break;
            case 11:
            case 12:
                command.a = signed16(reader.u16());
                command.b = signed16(reader.u16());
                break;
            case 13:
                command.a = signed16(reader.u16());
                command.b = signed16(reader.u16());
                command.c = signed16(reader.u16());
                break;
            case 16:
            case 17:
                command.a = signed16(reader.u16());
                command.b = reader.u8();
                break;
            case 18:
                command.a = reader.u8();
                command.b = reader.u8();
                command.c = reader.u8();
                command.d = reader.u8();
                break;
            case 25:
                command.a = signed16(reader.u16());
                command.b = signed16(reader.u16());
                command.c = reader.u8();
                command.d = reader.u8();
                break;
            case 26:
                command.a = signed16(reader.u16());
                command.b = signed16(reader.u16());
                command.c = static_cast<int>(reader.u32());
                break;
            case 27:
                command.a = reader.u16();
                command.text = reader.text(static_cast<std::size_t>(command.a));
                break;
            default:
                error = "demo.f script " + std::to_string(script_id) +
                        " has unknown opcode " + std::to_string(command.opcode);
                return false;
            }
            if (reader.failed()) {
                error = "demo.f script " + std::to_string(script_id) +
                        " has truncated opcode " + std::to_string(command.opcode);
                return false;
            }
            commands.push_back(std::move(command));
        }
        parsed.push_back(std::move(commands));
    }
    steps_ = std::move(parsed);
    return true;
}

bool StoryPlayer::start(int script_id, std::uint64_t now_ms, std::string& error) {
    error.clear();
    stop();
    if (!ready()) {
        error = load_error_;
        return false;
    }
    if (!load_script(script_id, error)) {
        steps_.clear();
        return false;
    }
    script_id_ = script_id;
    step_index_ = 0;
    step_ticks_ = 0;
    started_at_ms_ = now_ms;
    skipping_ = false;
    portrait_visible_ = false;
    portrait_x_ = 0;
    portrait_y_ = 0;
    portrait_sprite_ = 0;
    portrait_frame_ = 0;
    portrait_badge_ = -1;
    camera_initialized_ = false;
    frame_.active = !steps_.empty();
    return true;
}

void StoryPlayer::enter_step(std::size_t index) {
    step_index_ = index;
    step_ticks_ = 0;
}

bool StoryPlayer::step_done() const noexcept {
    if (step_index_ >= steps_.size()) {
        return true;
    }
    const auto& step = steps_[step_index_];
    return std::all_of(step.begin(), step.end(), [](const Command& command) { return command.done; });
}

void StoryPlayer::update_command(Command& command, const StoryContext& context,
                                 std::vector<StoryAction>& actions) {
    if (command.done) {
        return;
    }
    if (skipping_ && command.opcode != 5 && command.opcode != 9 &&
        command.opcode != 10 && command.opcode != 25 && command.opcode != 26) {
        command.done = true;
        return;
    }
    switch (command.opcode) {
    case 1: {
        if (!command.initialized) {
            command.d = effective_camera_x_;
            command.e = effective_camera_y_;
            command.initialized = true;
        }
        const int target_x = command.a - 108;
        const int target_y = command.b - 108;
        effective_camera_x_ = std::clamp(interpolate(command.d, target_x, step_ticks_, command.c),
                                         0, std::max(0, context.stage_width * 24 - 240));
        effective_camera_y_ = std::clamp(interpolate(command.e, target_y, step_ticks_, command.c),
                                         0, std::max(0, context.stage_height * 24 - 240));
        if (step_ticks_ > command.c) {
            command.done = true;
        }
        break;
    }
    case 2:
        if (!command.initialized) {
            command.d = -226;
            command.initialized = true;
        }
        command.d = std::min(command.d + 30, command.closing ? 270 : 7);
        if (command.closing && command.d > 240) {
            command.done = true;
        }
        break;
    case 4:
        if (step_ticks_ > command.g) {
            command.done = true;
        }
        break;
    case 5:
        actions.push_back({StoryAction::Kind::SetPlayerLayer,
                           command.a, command.b, static_cast<std::int8_t>(command.c), 0});
        command.done = true;
        break;
    case 6:
        if (step_ticks_ > command.a) {
            command.done = true;
        }
        break;
    case 7:
        command.done = true;
        break;
    case 9:
        actions.push_back({StoryAction::Kind::SetPlayerLayer, command.a, command.b, 0, command.c});
        command.done = true;
        break;
    case 10:
        if (!command.initialized) {
            if (context.player_motion_ticks > 0) {
                break;
            }
            actions.push_back({StoryAction::Kind::HeroDirection, 0, 0, command.a, 0});
            command.initialized = true;
        } else if (context.player_motion_ticks <= 0) {
            // Java opcode 10 clears the direction once the step is complete.
            actions.push_back({StoryAction::Kind::ReleaseHeroDirection});
            command.done = true;
        }
        if (skipping_) {
            follow_hero_when_skipping_ = true;
        }
        break;
    case 11:
        portrait_frame_ = command.a;
        portrait_sprite_ = command.b;
        command.done = true;
        break;
    case 12:
        portrait_x_ = command.a;
        portrait_y_ = command.b;
        if (step_ticks_ > 5) {
            portrait_visible_ = true;
            command.done = true;
        }
        break;
    case 13:
        if (!command.initialized) {
            command.d = portrait_x_;
            command.e = portrait_y_;
            command.initialized = true;
        }
        portrait_x_ = interpolate(command.d, command.a, step_ticks_, command.c);
        portrait_y_ = interpolate(command.e, command.b, step_ticks_, command.c);
        if (step_ticks_ > command.c) {
            command.done = true;
        }
        break;
    case 14:
    case 15:
        portrait_visible_ = command.opcode == 14;
        command.done = true;
        break;
    case 16:
    case 17:
    case 18:
        if (step_ticks_ % 2 != 0) {
            if (!command.initialized) {
                command.remaining = command.opcode == 18 ? command.a : command.b;
                command.initialized = true;
            }
            if (command.phase != 0) {
                command.phase = 0;
                portrait_badge_ = -1;
                if (--command.remaining <= 0) {
                    command.done = true;
                    portrait_badge_ = command.opcode == 16 ? command.a : -1;
                }
            } else if (command.remaining > 0) {
                command.phase = 1;
                if (command.opcode != 18) {
                    portrait_badge_ = command.a;
                }
            } else {
                command.done = true;
            }
        }
        break;
    case 25:
        actions.push_back({StoryAction::Kind::SetForeground, command.a, command.b,
                           signed16(static_cast<std::uint16_t>(command.c | (command.d << 8))), 0});
        command.done = true;
        break;
    case 26:
        actions.push_back({StoryAction::Kind::SetState, command.a, command.b, command.c, 0});
        command.done = true;
        break;
    case 27:
        break;
    default:
        command.done = true;
        break;
    }
}

void StoryPlayer::draw_command(Command& command, const StoryContext& context) {
    if (command.done || skipping_) {
        return;
    }
    switch (command.opcode) {
    case 1:
        break;
    case 2:
        frame_.dialogue.visible = true;
        frame_.dialogue.hint = false;
        frame_.dialogue.closing = command.closing;
        frame_.dialogue.text_token = command.text;
        frame_.dialogue.text_index = localized_text_index(command.text);
        frame_.dialogue.x = command.d;
        frame_.dialogue.y = command.b - 11;
        frame_.dialogue.reveal_lines = std::numeric_limits<int>::max();
        break;
    case 4:
        frame_.visuals.push_back({StoryVisual::Kind::SpriteFrame, command.e, command.f,
                                  interpolate(command.a, command.c, step_ticks_, command.g),
                                  interpolate(command.b, command.d, step_ticks_, command.g)});
        break;
    case 12: {
        const int amount = std::clamp(step_ticks_, 0, 5);
        frame_.visuals.push_back({StoryVisual::Kind::WhiteReveal, 0, 0,
                                  interpolate(context.player_x * 24 - context.camera_x,
                                              portrait_x_, amount, 5),
                                  interpolate(context.player_y * 24 - context.camera_y,
                                              portrait_y_, amount, 5),
                                  0, amount * 102 / 5, amount * 38 / 5});
        break;
    }
    case 18:
        if (command.phase != 0) {
            frame_.visuals.push_back({StoryVisual::Kind::Flash, 0, 0, 0, 0,
                                      command.b | (command.c << 8) | (command.d << 16),
                                      240, 320});
        }
        break;
    case 27:
        frame_.dialogue.visible = true;
        frame_.dialogue.hint = true;
        frame_.dialogue.text_token = command.text;
        frame_.dialogue.text_index = localized_text_index(command.text);
        frame_.dialogue.x = 6;
        frame_.dialogue.y = 197;
        frame_.dialogue.reveal_lines = std::numeric_limits<int>::max();
        break;
    default:
        break;
    }
}

std::vector<StoryAction> StoryPlayer::tick(const StoryContext& context) {
    std::vector<StoryAction> actions;
    if (!active()) {
        frame_ = {};
        return actions;
    }
    if (!camera_initialized_) {
        effective_camera_x_ = context.camera_x;
        effective_camera_y_ = context.camera_y;
        camera_initialized_ = true;
    }
    if (step_done()) {
        enter_step(step_index_ + 1);
    }
    if (step_index_ >= steps_.size()) {
        script_id_ = -1;
        frame_ = {};
        return actions;
    }

    frame_ = {};
    frame_.active = true;
    auto& step = steps_[step_index_];
    // A checkpoint script can group several tile writes in one step without
    // presenting a cutscene. Keep the gameplay view for these steps.
    frame_.letterbox = !skipping_ && std::any_of(step.begin(), step.end(), [](const Command& command) {
        return command.opcode != 25 && command.opcode != 26;
    });
    frame_.skip_label = frame_.letterbox;
    for (auto& command : step) {
        update_command(command, context, actions);
        draw_command(command, context);
    }
    frame_.portrait_visible = portrait_visible_ && !skipping_;
    frame_.portrait_x = portrait_x_;
    frame_.portrait_y = portrait_y_;
    frame_.portrait_sprite = portrait_sprite_;
    frame_.portrait_frame = portrait_frame_;
    frame_.portrait_badge = portrait_badge_;
    frame_.portrait_tick = step_ticks_;
    // Skip stops camera commands at the current view. A remaining hero move
    // hands the camera back to gameplay tracking.
    if (!skipping_ || !follow_hero_when_skipping_) {
        frame_.camera_x = effective_camera_x_;
        frame_.camera_y = effective_camera_y_;
    }
    ++step_ticks_;
    return actions;
}

void StoryPlayer::advance(std::uint64_t now_ms) {
    if (!active() || skipping_ || now_ms < started_at_ms_ || now_ms - started_at_ms_ < 1000) {
        return;
    }
    for (auto& command : steps_[step_index_]) {
        if (command.opcode == 27) {
            command.done = true;
        } else if (command.opcode == 2) {
            command.closing = true;
        }
    }
}

void StoryPlayer::skip() {
    if (!active() || skipping_) {
        return;
    }
    skipping_ = true;
    follow_hero_when_skipping_ = false;
    const auto camera_x = frame_.camera_x;
    const auto camera_y = frame_.camera_y;
    frame_ = {};
    frame_.active = true;
    frame_.camera_x = camera_x;
    frame_.camera_y = camera_y;
}

void StoryPlayer::stop() {
    steps_.clear();
    frame_ = {};
    script_id_ = -1;
    step_index_ = 0;
    step_ticks_ = 0;
    skipping_ = false;
    camera_initialized_ = false;
}

bool StoryPlayer::active() const noexcept { return script_id_ >= 0 && step_index_ < steps_.size(); }

const StoryFrame& StoryPlayer::frame() const noexcept { return frame_; }

int StoryPlayer::script_id() const noexcept { return script_id_; }

}  // namespace dr
