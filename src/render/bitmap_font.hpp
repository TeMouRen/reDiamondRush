#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "render/win_renderer.hpp"

namespace dr::win {

[[nodiscard]] const std::vector<std::wstring>& external_font_families() noexcept;
// Index zero uses the system fallback; other indices are one-based in the list.
[[nodiscard]] std::size_t fallback_font_index() noexcept;
void select_fallback_font(std::size_t index) noexcept;

#ifdef _DEBUG
[[nodiscard]] std::wstring_view debug_last_resolved_font_face() noexcept;
#endif
struct DebugFontTuning {
    int size = 18;
    int weight = 100;
    int offset_x = 0;
    int offset_y = -2;
};
#ifdef _DEBUG
enum class DebugFontTuningField { Size, Weight, OffsetX, OffsetY };
[[nodiscard]] DebugFontTuning debug_font_tuning() noexcept;
void adjust_debug_font_tuning(DebugFontTuningField field, int direction) noexcept;
void reset_debug_font_tuning() noexcept;
#endif

class PrivateFallbackFontRegistration final {
public:
    explicit PrivateFallbackFontRegistration(const std::filesystem::path& font_directory);
    ~PrivateFallbackFontRegistration();
    PrivateFallbackFontRegistration(const PrivateFallbackFontRegistration&) = delete;
    PrivateFallbackFontRegistration& operator=(const PrivateFallbackFontRegistration&) = delete;

private:
    std::vector<std::filesystem::path> registered_files_;
};

// ui.f[1] uses its original three palettes. The color chooses the nearest
// UI role (light, gold, green) and is also used for missing-glyph fallback.
enum class GameTextStyle { Normal, MenuMedium, StorySmall };
bool uses_chinese_font(const FrameState& frame);

class GameTextLayout final {
public:
    GameTextLayout();
    GameTextLayout(HDC hdc, const FrameState& frame, std::wstring_view text,
                   int max_width, COLORREF color, int scale, UINT format,
                   GameTextStyle style);
    ~GameTextLayout();
    GameTextLayout(GameTextLayout&&) noexcept;
    GameTextLayout& operator=(GameTextLayout&&) noexcept;

    [[nodiscard]] SIZE size() const;
    void draw(HDC hdc, const RECT& rect) const;

private:
    struct Data;
    std::unique_ptr<Data> data_;
};

SIZE measure_game_text(
    HDC hdc, const FrameState& frame, std::wstring_view text,
    int max_width, int scale = 1, UINT format = DT_SINGLELINE,
    GameTextStyle style = GameTextStyle::Normal);
void draw_game_text(
    HDC hdc, const FrameState& frame, const RECT& rect, std::wstring_view text,
    COLORREF color, int scale = 1,
    UINT format = DT_CENTER | DT_VCENTER | DT_SINGLELINE,
    GameTextStyle style = GameTextStyle::Normal);

}  // namespace dr::win
