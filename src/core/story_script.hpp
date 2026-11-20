#pragma once

#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dr {

struct StoryContext final {
    std::uint64_t now_ms = 0;
    int player_x = 0;
    int player_y = 0;
    int player_motion_ticks = 0;
    int camera_x = 0;
    int camera_y = 0;
    int stage_width = 0;
    int stage_height = 0;
};

struct StoryAction final {
    enum class Kind : std::uint8_t {
        SetPlayerLayer,
        SetForeground,
        SetState,
        HeroDirection,
    };

    Kind kind = Kind::SetPlayerLayer;
    int x = 0;
    int y = 0;
    int value = 0;
    int aux = 0;
};

struct StoryDialogue final {
    bool visible = false;
    bool hint = false;
    bool closing = false;
    // Numeric tokens address demoTextMapping[39] in the selected language.
    std::string text_token;
    std::optional<std::size_t> text_index;
    int x = 7;
    int y = 197;
    int reveal_lines = 0;
    int total_lines = 0;
};

struct StoryVisual final {
    enum class Kind : std::uint8_t {
        SpriteFrame,
        Flash,
        WhiteReveal,
    };

    Kind kind = Kind::SpriteFrame;
    int sprite = 0;
    int frame = 0;
    // Screen pixel coordinates, unlike StoryFrame::camera_x/y.
    int x = 0;
    int y = 0;
    int color = 0;
    int width = 0;
    int height = 0;
};

struct StoryFrame final {
    // The script remains active while Skip runs its remaining gameplay commands.
    bool active = false;
    bool letterbox = false;
    bool skip_label = false;
    bool skipping = false;
    // While Skip finishes the script, the 240x240 playfield has bare margins.
    [[nodiscard]] bool has_black_bars() const noexcept { return letterbox || skipping; }
    // World pixel camera position. The game viewport may clamp it further.
    std::optional<int> camera_x;
    std::optional<int> camera_y;
    StoryDialogue dialogue;
    bool portrait_visible = false;
    int portrait_x = 0;
    int portrait_y = 0;
    int portrait_sprite = 0;
    int portrait_frame = 0;
    int portrait_badge = -1;
    int portrait_tick = 0;
    std::vector<StoryVisual> visuals;
};

class StoryPlayer final {
public:
    explicit StoryPlayer(const std::filesystem::path& resource_root);

    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] const std::string& error() const noexcept;
    [[nodiscard]] bool start(int script_id, std::uint64_t now_ms, std::string& error);
    [[nodiscard]] std::vector<StoryAction> tick(const StoryContext& context);
    void advance(std::uint64_t now_ms);
    void skip();
    void stop();
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] const StoryFrame& frame() const noexcept;
    [[nodiscard]] int script_id() const noexcept;

private:
    struct Command final {
        std::uint8_t opcode = 0;
        int a = 0;
        int b = 0;
        int c = 0;
        int d = 0;
        int e = 0;
        int f = 0;
        int g = 0;
        std::string text;
        bool done = false;
        bool initialized = false;
        int phase = 0;
        int remaining = 0;
        int reveal_lines = 0;
        bool closing = false;
    };
    using Step = std::vector<Command>;

    [[nodiscard]] bool load_script(int script_id, std::string& error);
    void enter_step(std::size_t index);
    void update_command(Command& command, const StoryContext& context,
                        std::vector<StoryAction>& actions);
    void draw_command(Command& command, const StoryContext& context);
    [[nodiscard]] bool step_done() const noexcept;

    std::vector<std::uint8_t> library_;
    std::string load_error_;
    std::vector<Step> steps_;
    StoryFrame frame_;
    std::size_t step_index_ = 0;
    int step_ticks_ = 0;
    int script_id_ = -1;
    std::uint64_t started_at_ms_ = 0;
    bool skipping_ = false;
    bool follow_hero_when_skipping_ = false;
    bool portrait_visible_ = false;
    int portrait_x_ = 0;
    int portrait_y_ = 0;
    int portrait_sprite_ = 0;
    int portrait_frame_ = 0;
    int portrait_badge_ = -1;
    int effective_camera_x_ = 0;
    int effective_camera_y_ = 0;
    bool camera_initialized_ = false;
};

}  // namespace dr
