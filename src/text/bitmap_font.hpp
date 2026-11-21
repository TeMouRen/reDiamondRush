#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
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
    GameTextLayout() = default;
    GameTextLayout(HDC hdc, const FrameState& frame, std::wstring_view text,
                   int max_width, COLORREF color, int scale, UINT format,
                   GameTextStyle style);
    [[nodiscard]] SIZE size() const { return {width_ * scale_, height_ * scale_}; }
    void draw(HDC hdc, const RECT& rect) const;

private:
    struct Glyph {
        const DecodedImage* image = nullptr;
        std::wstring fallback;
        int offset_x = 0;
        int offset_y = 0;
        int advance = 0;
        std::uint8_t transform = 0;
        bool space = false;
        bool newline = false;
    };

    struct Line {
        std::vector<Glyph> glyphs;
        int width = 0;
    };

    static bool assign_bitmap_glyph(Glyph& glyph, const SpriteBlob& blob, std::size_t index,
                                    std::size_t palette, int spacing, int baseline);
    static void draw_glyph(HDC hdc, const Glyph& glyph, int left, int top, int scale);
    void layout_text(HDC hdc, const FrameState& frame, std::wstring_view text,
                     const SpriteBlob* blob, int max_width, int fallback_line_height,
                     std::size_t palette);

    std::vector<Line> lines_;
    std::unique_ptr<std::remove_pointer_t<HFONT>, decltype(&DeleteObject)> font_{nullptr, DeleteObject};
    int line_height_ = 14;
    int line_spacing_ = 2;
    int width_ = 0;
    int height_ = 0;
    int font_height_ = 0;
    int font_weight_ = 0;
    int glyph_height_ = 0;
    int scale_ = 1;
    UINT format_ = 0;
    COLORREF color_ = 0;
    bool chinese_ = false;
    POINT offset_{};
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
