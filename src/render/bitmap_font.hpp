#pragma once

#include <filesystem>
#include <string_view>

#include "render/win_renderer.hpp"

namespace dr::win {

#ifdef _DEBUG
enum class DebugFallbackFont {
    Automatic,
    MicrosoftYaHeiUi,
    NokiaPureS40Hans,
};

void set_debug_fallback_font(DebugFallbackFont font) noexcept;
[[nodiscard]] DebugFallbackFont debug_fallback_font() noexcept;
[[nodiscard]] bool debug_nokia_font_available() noexcept;
[[nodiscard]] std::wstring_view debug_last_resolved_font_face() noexcept;
struct DebugFontTuning {
    int size = 18;
    int weight = 100;
    int offset_x = 0;
    int offset_y = -2;
};
enum class DebugFontTuningField { Size, Weight, OffsetX, OffsetY };
[[nodiscard]] DebugFontTuning debug_font_tuning() noexcept;
void adjust_debug_font_tuning(DebugFontTuningField field, int direction) noexcept;
void reset_debug_font_tuning() noexcept;
#endif

class PrivateFallbackFontRegistration final {
public:
    explicit PrivateFallbackFontRegistration(const std::filesystem::path& font_path);
    ~PrivateFallbackFontRegistration();
    PrivateFallbackFontRegistration(const PrivateFallbackFontRegistration&) = delete;
    PrivateFallbackFontRegistration& operator=(const PrivateFallbackFontRegistration&) = delete;

private:
    std::filesystem::path font_path_;
    bool registered_ = false;
};

// ui.f[1] uses its original three palettes. The color chooses the nearest
// UI role (light, gold, green) and is also used for missing-glyph fallback.
enum class GameTextStyle { Normal, MenuMedium, StorySmall };
bool uses_chinese_font(const FrameState& frame);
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
