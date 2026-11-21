#pragma once

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "render/win_renderer.hpp"
#include "text/bitmap_font.hpp"

namespace dr::win {

inline constexpr COLORREF kTextColor = RGB(237, 241, 238);
inline constexpr COLORREF kMutedTextColor = RGB(160, 176, 185);
inline constexpr COLORREF kAccentColor = RGB(238, 173, 74);
inline constexpr COLORREF kPanelColor = RGB(19, 31, 43);
inline constexpr COLORREF kPanelEdgeColor = RGB(54, 72, 87);

class SoftwareSurface final {
public:
    SoftwareSurface(int width, int height, std::uint32_t color)
        : width_(width),
          height_(height),
          pixels_(static_cast<std::size_t>(width) * height, color | 0xFF000000u) {}

    [[nodiscard]] int width() const noexcept { return width_; }
    [[nodiscard]] int height() const noexcept { return height_; }

    void fill(int left, int top, int width, int height, std::uint32_t color) {
        const int clipped_left = std::clamp(left, 0, width_);
        const int clipped_top = std::clamp(top, 0, height_);
        const int clipped_right = std::clamp(left + width, 0, width_);
        const int clipped_bottom = std::clamp(top + height, 0, height_);
        for (int y = clipped_top; y < clipped_bottom; ++y) {
            auto* row = pixels_.data() + static_cast<std::size_t>(y) * width_;
            std::fill(row + clipped_left, row + clipped_right, color | 0xFF000000u);
        }
    }

    void blend_fill(
        int left,
        int top,
        int width,
        int height,
        std::uint32_t color,
        std::uint8_t alpha) {
        const int clipped_left = std::clamp(left, 0, width_);
        const int clipped_top = std::clamp(top, 0, height_);
        const int clipped_right = std::clamp(left + width, 0, width_);
        const int clipped_bottom = std::clamp(top + height, 0, height_);
        const auto inverse = 255u - alpha;
        for (int y = clipped_top; y < clipped_bottom; ++y) {
            auto* row = pixels_.data() + static_cast<std::size_t>(y) * width_;
            for (int x = clipped_left; x < clipped_right; ++x) {
                auto& destination = row[x];
                const auto blend = [&](int shift) {
                    return ((((color >> shift) & 0xFFu) * alpha) +
                            (((destination >> shift) & 0xFFu) * inverse)) / 255u;
                };
                destination = 0xFF000000u |
                    (blend(16) << 16) | (blend(8) << 8) | blend(0);
            }
        }
    }

    void blit(const dr::DecodedImage& image, int left, int top) {
        blit_impl(image, left, top, 0, 0, width_, height_);
    }

    void blit(const SoftwareSurface& source, int left, int top) {
        const int x0 = std::max(0, left);
        const int y0 = std::max(0, top);
        const int x1 = std::min(width_, left + source.width_);
        const int y1 = std::min(height_, top + source.height_);
        if (x1 <= x0 || y1 <= y0) {
            return;
        }
        for (int y = y0; y < y1; ++y) {
            const auto source_offset = static_cast<std::size_t>(y - top) * source.width_ +
                static_cast<std::size_t>(x0 - left);
            const auto target_offset = static_cast<std::size_t>(y) * width_ +
                static_cast<std::size_t>(x0);
            std::copy_n(source.pixels_.begin() + source_offset, x1 - x0,
                pixels_.begin() + target_offset);
        }
    }

    void blit_clipped(
        const dr::DecodedImage& image,
        int left,
        int top,
        int clip_left,
        int clip_top,
        int clip_width,
        int clip_height) {
        blit_impl(
            image,
            left,
            top,
            std::clamp(clip_left, 0, width_),
            std::clamp(clip_top, 0, height_),
            std::clamp(clip_left + clip_width, 0, width_),
            std::clamp(clip_top + clip_height, 0, height_));
    }

private:
    void blit_impl(
        const dr::DecodedImage& image,
        int left,
        int top,
        int clip_left,
        int clip_top,
        int clip_right,
        int clip_bottom) {
        for (int source_y = 0; source_y < image.height; ++source_y) {
            const int destination_y = top + source_y;
            if (destination_y < clip_top || destination_y >= clip_bottom) {
                continue;
            }
            for (int source_x = 0; source_x < image.width; ++source_x) {
                const int destination_x = left + source_x;
                if (destination_x < clip_left || destination_x >= clip_right) {
                    continue;
                }
                const auto source = image.argb[
                    static_cast<std::size_t>(source_x) +
                    static_cast<std::size_t>(source_y) * image.width];
                const auto alpha = (source >> 24) & 0xFFu;
                if (alpha == 0) {
                    continue;
                }
                auto& destination = pixels_[
                    static_cast<std::size_t>(destination_x) +
                    static_cast<std::size_t>(destination_y) * width_];
                if (alpha == 0xFFu) {
                    destination = source;
                    continue;
                }
                const auto inverse = 255u - alpha;
                const auto blend = [&](int shift) {
                    return ((((source >> shift) & 0xFFu) * alpha) +
                            (((destination >> shift) & 0xFFu) * inverse)) / 255u;
                };
                destination = 0xFF000000u |
                    (blend(16) << 16) | (blend(8) << 8) | blend(0);
            }
        }
    }

public:
    void draw(HDC hdc, int left, int top, int output_width = 0, int output_height = 0) const {
        output_width = output_width == 0 ? width_ : output_width;
        output_height = output_height == 0 ? height_ : output_height;
        BITMAPINFO bitmap{};
        bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bitmap.bmiHeader.biWidth = width_;
        bitmap.bmiHeader.biHeight = -height_;
        bitmap.bmiHeader.biPlanes = 1;
        bitmap.bmiHeader.biBitCount = 32;
        bitmap.bmiHeader.biCompression = BI_RGB;
        StretchDIBits(
            hdc,
            left,
            top,
            output_width,
            output_height,
            0,
            0,
            width_,
            height_,
            pixels_.data(),
            &bitmap,
            DIB_RGB_COLORS,
            SRCCOPY);
    }

private:
    int width_ = 0;
    int height_ = 0;
    std::vector<std::uint32_t> pixels_;
};


void fill_rect(HDC hdc, const RECT& rect, COLORREF color);
void stroke_rect(HDC hdc, const RECT& rect, COLORREF color);
void text_at(HDC hdc, int x, int y, const std::wstring& text, COLORREF color = kTextColor);
void text_centered(
    HDC hdc, const RECT& rect, const std::wstring& text, COLORREF color = kTextColor);
std::wstring localized(
    const FrameState& frame, std::size_t index);
std::wstring level_label(const FrameState& frame);
std::wstring localized_ui(
    const FrameState& frame, std::wstring_view english, std::wstring_view albanian,
    std::wstring_view simplified_chinese, std::wstring_view traditional_chinese);
void draw_combat_gate_message(
    HDC hdc, const FrameState& frame, const RECT& viewport, const std::wstring& message);
void draw_brand(HDC hdc, const RECT& client, const FrameState& frame, const std::wstring& section);
void draw_footer(HDC hdc, const RECT& client, const FrameState& frame, const std::wstring& text);
const SpriteBlob* find_sprite_blob(
    const FrameState& frame, const std::string& file_name, std::size_t entry_index);
const RenderedSprite* cached_composition(
    const SpriteBlob* blob,
    std::size_t composition_index,
    std::size_t palette_index,
    std::uint8_t transform = 0);
const RenderedSprite* cached_animation_frame(
    const SpriteBlob* blob,
    std::size_t animation_index,
    std::size_t frame_index,
    std::size_t palette_index,
    std::uint8_t transform = 0);
void blit_anchored(
    SoftwareSurface& surface, const RenderedSprite* sprite, int anchor_x, int anchor_y);
void draw_seal_backdrop(SoftwareSurface& surface, const FrameState& frame, int offset_y = 0);
void draw_seal_treasure(SoftwareSurface& surface, const FrameState& frame,
                        std::size_t world, int center_x, int center_y);
void blit_ui_number_right(
    SoftwareSurface& surface,
    int right,
    int top,
    std::size_t value,
    const std::vector<DecodedImage>& modules);
void draw_framed_panel(SoftwareSurface& surface, const SpriteBlob* ui, std::size_t palette,
    POINT canvas_origin, int x, int y, int width, int height, std::uint32_t color);
struct StoryTextLayout {
    StoryTextLayout(HDC hdc, const FrameState& frame);

    GameTextLayout body;
    GameTextLayout hint_label;
    GameTextLayout skip_label;
    RECT body_bounds{};
    RECT hint_label_bounds{};
    RECT skip_label_bounds{};
    int content_height = 0;
};
void draw_story_surface(SoftwareSurface& surface, const FrameState& frame,
                        const StoryTextLayout& text);
void draw_story_text(HDC hdc, const StoryTextLayout& text);
void draw_game_screen(HDC hdc, const RECT& client, const FrameState& frame,
                      bool wide_view = false);
#ifdef _DEBUG
void draw_game_debug_panel(HDC hdc, const RECT& client, const FrameState& frame,
                           bool debug_wide_view);
#endif
void draw_ending_screen(HDC hdc, const RECT& client, const FrameState& frame);
void draw_credits_screen(HDC hdc, const RECT& client, const FrameState& frame);

}  // namespace dr::win
