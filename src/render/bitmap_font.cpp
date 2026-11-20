#include "render/bitmap_font.hpp"

#include "render/win_render_private.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

namespace dr::win {
namespace {

constexpr wchar_t kSystemFallbackFont[] = L"Microsoft YaHei UI";
constexpr wchar_t kNokiaSimplifiedChineseFont[] = L"Nokia Pure S40 HANS";
bool private_cjk_font_registered = false;
#ifdef _DEBUG
DebugFallbackFont selected_debug_fallback_font = DebugFallbackFont::MicrosoftYaHeiUi;
std::wstring last_resolved_debug_font_face;
DebugFontTuning selected_debug_font_tuning;
#endif

struct FontGlyph {
    const DecodedImage* image = nullptr;
    std::wstring fallback;
    int offset_x = 0;
    int offset_y = 0;
    int advance = 0;
    std::uint8_t transform = 0;
    bool space = false;
    bool newline = false;
};

struct FontLine {
    std::vector<FontGlyph> glyphs;
    int width = 0;
};

struct FontLayout {
    std::vector<FontLine> lines;
    int line_height = 14;
    int line_spacing = 2;
    int width = 0;
    int height = 0;
};

class FallbackFont final {
public:
    FallbackFont(HDC hdc, int height, bool use_nokia_font, bool small_hint)
        : hdc_(hdc), line_height_(std::max(1, height)), use_nokia_font_(use_nokia_font) {
        // Rasterize system-font text at the game's logical pixel size.
        int requested_height = small_hint ? 16 : height;
        int requested_weight = FW_BOLD;
#ifdef _DEBUG
        requested_height = small_hint ? std::max(1, selected_debug_font_tuning.size - 2)
                                      : selected_debug_font_tuning.size;
        requested_weight = selected_debug_font_tuning.weight;
#endif
        requested_height_ = requested_height;
        weight_ = requested_weight;
        font_ = CreateFontW(-requested_height, 0, 0, 0, requested_weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            use_nokia_font ? kNokiaSimplifiedChineseFont : kSystemFallbackFont);
        if (font_ != nullptr) {
            previous_ = SelectObject(hdc_, font_);
#ifdef _DEBUG
            std::array<wchar_t, LF_FACESIZE> face{};
            if (GetTextFaceW(hdc_, static_cast<int>(face.size()), face.data()) > 0) {
                last_resolved_debug_font_face = face.data();
            }
#endif
            TEXTMETRICW metrics{};
            if (GetTextMetricsW(hdc_, &metrics)) {
                line_height_ = std::max(1, static_cast<int>(metrics.tmHeight));
            }
        }
        // The X3 hint uses 16-pixel CJK cells on a compact MIDP line grid.
        // GDI's larger character cell is still needed to rasterize the full glyph.
        line_advance_ = small_hint ? requested_height + 1 : line_height_;
    }
    ~FallbackFont() {
        if (previous_ != nullptr) {
            SelectObject(hdc_, previous_);
        }
        if (font_ != nullptr) {
            DeleteObject(font_);
        }
    }
    FallbackFont(const FallbackFont&) = delete;
    FallbackFont& operator=(const FallbackFont&) = delete;

    [[nodiscard]] HFONT handle() const noexcept { return font_; }
    [[nodiscard]] int line_height() const noexcept { return line_height_; }
    [[nodiscard]] int line_advance() const noexcept { return line_advance_; }
    [[nodiscard]] bool uses_nokia_font() const noexcept { return use_nokia_font_; }
    [[nodiscard]] int weight() const noexcept { return weight_; }
    [[nodiscard]] int requested_height() const noexcept { return requested_height_; }
private:
    HDC hdc_;
    int line_height_;
    int line_advance_;
    bool use_nokia_font_;
    int weight_ = FW_BOLD;
    int requested_height_ = 12;
    HFONT font_ = nullptr;
    HGDIOBJ previous_ = nullptr;
};

struct FallbackGlyphBitmap {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> pixels;
};

const FallbackGlyphBitmap* cached_fallback_glyph(
    HDC hdc, HFONT font, int font_height, int requested_height, int weight,
    bool use_nokia_font,
    const std::wstring& text, int width) {
    using Key = std::tuple<int, int, int, bool, std::wstring>;
    static std::map<Key, FallbackGlyphBitmap> cache;
    const Key key{font_height, requested_height, weight, use_nokia_font, text};
    if (const auto found = cache.find(key); found != cache.end()) {
        return &found->second;
    }

    FallbackGlyphBitmap glyph;
    glyph.width = std::max(1, width);
    glyph.height = std::max(1, font_height);
    glyph.pixels.resize(static_cast<std::size_t>(glyph.width) * glyph.height);

    HDC bitmap_dc = CreateCompatibleDC(hdc);
    if (bitmap_dc == nullptr) {
        return nullptr;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = glyph.width;
    info.bmiHeader.biHeight = -glyph.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* dib_bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(
        hdc, &info, DIB_RGB_COLORS, &dib_bits, nullptr, 0);
    if (bitmap == nullptr || dib_bits == nullptr) {
        if (bitmap != nullptr) {
            DeleteObject(bitmap);
        }
        DeleteDC(bitmap_dc);
        return nullptr;
    }

    auto* pixels = static_cast<std::uint32_t*>(dib_bits);
    std::fill(pixels, pixels + glyph.pixels.size(), 0xFF000000u);
    const auto old_bitmap = SelectObject(bitmap_dc, bitmap);
    const auto old_font = SelectObject(bitmap_dc, font);
    SetBkMode(bitmap_dc, TRANSPARENT);
    SetTextColor(bitmap_dc, RGB(255, 255, 255));
    SetTextAlign(bitmap_dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    TextOutW(bitmap_dc, 0, 0, text.data(), static_cast<int>(text.size()));
    for (std::size_t index = 0; index < glyph.pixels.size(); ++index) {
        const auto pixel = pixels[index];
        const auto brightness = (((pixel >> 16) & 0xFFu) +
            ((pixel >> 8) & 0xFFu) + (pixel & 0xFFu)) / 3;
        glyph.pixels[index] = brightness >= 128 ? 1 : 0;
    }
    SelectObject(bitmap_dc, old_font);
    SelectObject(bitmap_dc, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(bitmap_dc);
    return &cache.emplace(key, std::move(glyph)).first->second;
}

bool uses_chinese_font(const FrameState& frame) {
    return frame.menu.language_index < frame.available_languages.size() &&
        frame.available_languages[frame.menu.language_index].locale.rfind("zh", 0) == 0;
}

const SpriteBlob* font_blob(const FrameState& frame) {
    if (uses_chinese_font(frame)) {
        return nullptr;
    }
    if (!frame.font_character_map_ready) {
        return nullptr;
    }
    const auto* blob = find_sprite_blob(frame, "ui.f", 1);
    if (blob == nullptr || blob->compositions.empty() ||
        blob->compositions[0].parts.empty() || blob->modules_by_palette.empty() ||
        blob->modules_by_palette[0].empty()) {
        return nullptr;
    }
    return blob;
}

bool use_nokia_fallback(const FrameState& frame) {
#ifdef _DEBUG
    if (selected_debug_fallback_font == DebugFallbackFont::NokiaPureS40Hans) {
        return private_cjk_font_registered;
    }
    if (selected_debug_fallback_font == DebugFallbackFont::MicrosoftYaHeiUi) {
        return false;
    }
#endif
    return private_cjk_font_registered &&
        frame.menu.language_index < frame.available_languages.size() &&
        frame.available_languages[frame.menu.language_index].locale == "zh-CN";
}

std::size_t palette_for(COLORREF color) {
    if (GetRValue(color) > GetBValue(color) + 24 &&
        GetGValue(color) > GetBValue(color)) {
        return 1;
    }
    return GetRValue(color) < 200 && GetBValue(color) >= GetRValue(color) ? 2 : 0;
}

bool assign_bitmap_glyph(
    FontGlyph& glyph, const SpriteBlob& blob, std::size_t index,
    std::size_t palette, int spacing, int baseline) {
    if (palette >= blob.modules_by_palette.size()) {
        return false;
    }
    const auto& parts = blob.compositions[0].parts;
    if (index < parts.size()) {
        const auto& part = parts[index];
        const auto& modules = blob.modules_by_palette[palette];
        if (part.module_index >= modules.size()) {
            return false;
        }
        glyph.image = &modules[part.module_index];
        glyph.offset_x = part.x;
        glyph.offset_y = part.y - baseline;
        glyph.transform = part.transform;
        glyph.advance = std::max(0, static_cast<int>(glyph.image->width) - part.x + spacing);
    } else {
        const auto composition = index - parts.size();
        if (composition >= blob.compositions.size()) {
            return false;
        }
        const auto* rendered = cached_composition(&blob, composition, palette);
        if (rendered == nullptr) {
            return false;
        }
        glyph.image = &rendered->image;
        glyph.offset_x = -rendered->origin_x;
        glyph.offset_y = -rendered->origin_y - baseline;
        // All 28 combined glyphs in ui.f[1] have image widths identical to
        // their stored frames_rc widths, so this preserves their advance.
        glyph.advance = std::max(0, static_cast<int>(glyph.image->width) + spacing);
    }
    return glyph.image->argb.size() >=
        static_cast<std::size_t>(glyph.image->width) * glyph.image->height;
}

FontLayout layout_text(
    HDC hdc, const FrameState& frame, std::wstring_view text, const SpriteBlob* blob,
    int max_width, int fallback_line_height, UINT format, std::size_t palette) {
    FontLayout layout;
    const int spacing = blob != nullptr ? blob->compositions[0].parts[0].x : 0;
    const int baseline = blob != nullptr ? blob->compositions[0].parts[0].y : 0;
    layout.line_spacing = blob == nullptr ? 0 : layout.line_spacing;
    if (blob != nullptr) {
        layout.line_height = std::max(1, static_cast<int>(blob->modules_by_palette[0][0].height));
    } else {
        layout.line_height = std::max(1, fallback_line_height);
    }
    int space_width = 4;
    if (blob != nullptr) {
        space_width = std::max(1,
            static_cast<int>(blob->modules_by_palette[0][0].width) + spacing);
    } else {
        SIZE extent{};
        if (GetTextExtentPoint32W(hdc, L" ", 1, &extent)) {
            space_width = std::max(1, static_cast<int>(extent.cx));
        }
    }
    std::vector<FontGlyph> glyphs;
    glyphs.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        const auto character = static_cast<std::uint16_t>(text[index]);
        if (character == '\r') {
            continue;
        }
        if (character == 1) {
            if (index + 1 < text.size()) {
                const auto next_palette = static_cast<std::uint16_t>(text[++index]);
                if (blob != nullptr && next_palette < blob->modules_by_palette.size()) {
                    palette = next_palette;
                }
            }
            continue;
        }
        FontGlyph glyph;
        if (character == '\n' && (format & DT_SINGLELINE) == 0) {
            glyph.newline = true;
        } else if (character == ' ' || character == '\t' || character == '\n') {
            glyph.space = true;
            glyph.advance = space_width * (character == '\t' ? 4 : 1);
        } else {
            bool bitmap = false;
            if (character == 2) {
                if (index + 1 >= text.size()) {
                    continue;
                }
                const auto direct_index = static_cast<std::uint16_t>(text[++index]);
                bitmap = blob != nullptr && assign_bitmap_glyph(
                    glyph, *blob, direct_index, palette, spacing, baseline);
                if (!bitmap) {
                    glyph.fallback = L"\uFFFD";
                }
            } else if (character < 32 || (character >= 127 && character < 160)) {
                continue;
            } else {
                // mc has only 256 entries; zero denotes an absent printable
                // glyph, rather than the space module in composition zero.
                if (blob != nullptr && character < frame.font_character_map.size()) {
                    const auto mapped = frame.font_character_map[character];
                    bitmap = mapped != 0 && assign_bitmap_glyph(
                        glyph, *blob, mapped, palette, spacing, baseline);
                }
                if (!bitmap) {
                    glyph.fallback.push_back(text[index]);
                    if (character >= 0xD800 && character <= 0xDBFF && index + 1 < text.size() &&
                        text[index + 1] >= 0xDC00 && text[index + 1] <= 0xDFFF) {
                        glyph.fallback.push_back(text[++index]);
                    }
                }
            }
            if (!bitmap) {
                glyph.image = nullptr;
                SIZE extent{};
                GetTextExtentPoint32W(hdc, glyph.fallback.data(),
                    static_cast<int>(glyph.fallback.size()), &extent);
                glyph.advance = std::max(1, static_cast<int>(extent.cx));
            }
        }
        glyphs.push_back(std::move(glyph));
    }

    FontLine line;
    const auto finish_line = [&] {
        while (!line.glyphs.empty() && line.glyphs.back().space) {
            line.width -= line.glyphs.back().advance;
            line.glyphs.pop_back();
        }
        if (!line.glyphs.empty()) {
            line.width = std::max(0, line.width - spacing);
        }
        layout.width = std::max(layout.width, line.width);
        layout.lines.push_back(std::move(line));
        line = {};
    };
    const bool wrap = (format & DT_WORDBREAK) != 0 && (format & DT_SINGLELINE) == 0;
    bool break_before_next_word = false;
    for (auto& glyph : glyphs) {
        if (glyph.newline) {
            finish_line();
            break_before_next_word = false;
            continue;
        }
        if (break_before_next_word) {
            if (glyph.space) {
                continue;
            }
            finish_line();
            break_before_next_word = false;
        }
        if (wrap && glyph.space && line.width + glyph.advance > max_width &&
            !line.glyphs.empty()) {
            // An overflowing separator ends this line only when another word
            // follows; trailing spaces must neither move a word nor add a line.
            break_before_next_word = true;
            continue;
        }
        if (wrap && line.width + glyph.advance > max_width && !line.glyphs.empty()) {
            const auto last_space = std::find_if(line.glyphs.rbegin(), line.glyphs.rend(),
                [](const FontGlyph& item) { return item.space; });
            if (last_space != line.glyphs.rend()) {
                const auto break_at = static_cast<std::size_t>(
                    std::distance(line.glyphs.begin(), last_space.base()) - 1);
                FontLine remainder;
                for (std::size_t index = break_at + 1; index < line.glyphs.size(); ++index) {
                    remainder.width += line.glyphs[index].advance;
                    remainder.glyphs.push_back(std::move(line.glyphs[index]));
                }
                line.glyphs.resize(break_at + 1);
                line.width -= remainder.width;
                finish_line();
                line = std::move(remainder);
            } else {
                finish_line();
            }
            if (line.width + glyph.advance > max_width && !line.glyphs.empty()) {
                finish_line();
            }
            if (glyph.space && line.glyphs.empty()) {
                continue;
            }
        }
        line.width += glyph.advance;
        line.glyphs.push_back(std::move(glyph));
    }
    finish_line();
    layout.height = static_cast<int>(layout.lines.size()) *
        (layout.line_height + layout.line_spacing) - layout.line_spacing;
    return layout;
}

void draw_glyph(HDC hdc, const FontGlyph& glyph, int left, int top, int scale) {
    const auto& image = *glyph.image;
    for (int y = 0; y < image.height; ++y) {
        const int source_y = (glyph.transform & 2u) != 0 ? image.height - 1 - y : y;
        for (int x = 0; x < image.width;) {
            const auto pixel_at = [&](int column) {
                const int source_x = (glyph.transform & 1u) != 0 ? image.width - 1 - column : column;
                return image.argb[static_cast<std::size_t>(source_y) * image.width + source_x];
            };
            const auto color = pixel_at(x);
            int end = x + 1;
            while (end < image.width && pixel_at(end) == color) {
                ++end;
            }
            // The font's 1555 palettes contain only opaque or transparent pixels.
            if ((color >> 24) != 0) {
                SetDCBrushColor(hdc, RGB((color >> 16) & 255, (color >> 8) & 255, color & 255));
                const RECT pixels{left + x * scale, top + y * scale,
                    left + end * scale, top + (y + 1) * scale};
                FillRect(hdc, &pixels, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            }
            x = end;
        }
    }
}

}  // namespace

#ifdef _DEBUG
void set_debug_fallback_font(DebugFallbackFont font) noexcept {
    selected_debug_fallback_font = font;
}

DebugFallbackFont debug_fallback_font() noexcept {
    return selected_debug_fallback_font;
}

bool debug_nokia_font_available() noexcept {
    return private_cjk_font_registered;
}

std::wstring_view debug_last_resolved_font_face() noexcept {
    return last_resolved_debug_font_face;
}

DebugFontTuning debug_font_tuning() noexcept {
    return selected_debug_font_tuning;
}

void adjust_debug_font_tuning(DebugFontTuningField field, int direction) noexcept {
    const int delta = direction < 0 ? -1 : 1;
    switch (field) {
    case DebugFontTuningField::Size:
        selected_debug_font_tuning.size = std::clamp(selected_debug_font_tuning.size + delta, 6, 32);
        break;
    case DebugFontTuningField::Weight:
        selected_debug_font_tuning.weight = std::clamp(
            selected_debug_font_tuning.weight + delta * 50, 100, 900);
        break;
    case DebugFontTuningField::OffsetX:
        selected_debug_font_tuning.offset_x = std::clamp(
            selected_debug_font_tuning.offset_x + delta, -16, 16);
        break;
    case DebugFontTuningField::OffsetY:
        selected_debug_font_tuning.offset_y = std::clamp(
            selected_debug_font_tuning.offset_y + delta, -16, 16);
        break;
    }
}

void reset_debug_font_tuning() noexcept {
    selected_debug_font_tuning = {};
}
#endif

PrivateFallbackFontRegistration::PrivateFallbackFontRegistration(
    const std::filesystem::path& font_path)
    : font_path_(font_path) {
    std::error_code error;
    if (!font_path_.empty() && std::filesystem::is_regular_file(font_path_, error)) {
        registered_ = AddFontResourceExW(font_path_.c_str(), FR_PRIVATE, nullptr) != 0;
        private_cjk_font_registered = registered_;
    }
}

PrivateFallbackFontRegistration::~PrivateFallbackFontRegistration() {
    if (registered_) {
        RemoveFontResourceExW(font_path_.c_str(), FR_PRIVATE, nullptr);
        private_cjk_font_registered = false;
    }
}

SIZE measure_game_text(
    HDC hdc, const FrameState& frame, std::wstring_view text,
    int max_width, int scale, UINT format, GameTextStyle style) {
    if (text.empty()) {
        return {};
    }
    scale = std::max(1, scale);
    const auto* blob = font_blob(frame);
    const int font_height = blob != nullptr ? blob->modules_by_palette[0][0].height : 12;
    FallbackFont fallback(hdc, std::max(1, font_height), use_nokia_fallback(frame),
        style == GameTextStyle::Hint && uses_chinese_font(frame));
    const auto layout = layout_text(hdc, frame, text, blob,
        std::max(1, max_width / scale), fallback.line_advance(), format, 0);
    return {layout.width * scale, layout.height * scale};
}

void draw_game_text(
    HDC hdc, const FrameState& frame, const RECT& rect, std::wstring_view text,
    COLORREF color, int scale, UINT format, GameTextStyle style) {
    if (text.empty() || rect.right <= rect.left || rect.bottom <= rect.top) {
        return;
    }
    scale = std::max(1, scale);
    const auto* blob = font_blob(frame);
    const int font_height = blob != nullptr ? blob->modules_by_palette[0][0].height : 12;
    FallbackFont fallback(hdc, std::max(1, font_height), use_nokia_fallback(frame),
        style == GameTextStyle::Hint && uses_chinese_font(frame));
    RECT draw_rect = rect;
#ifdef _DEBUG
    if (blob == nullptr) {
        draw_rect.left += selected_debug_font_tuning.offset_x * scale;
        draw_rect.right += selected_debug_font_tuning.offset_x * scale;
        draw_rect.top += selected_debug_font_tuning.offset_y * scale;
        draw_rect.bottom += selected_debug_font_tuning.offset_y * scale;
    }
#endif
    const auto layout = layout_text(hdc, frame, text, blob,
        std::max(1, static_cast<int>(rect.right - rect.left) / scale),
        fallback.line_advance(), format, palette_for(color));
    const int saved = SaveDC(hdc);
    IntersectClipRect(hdc, rect.left, rect.top, rect.right, rect.bottom);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    SetTextAlign(hdc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    int top = draw_rect.top;
    if ((format & DT_VCENTER) != 0) {
        top += (draw_rect.bottom - draw_rect.top - layout.height * scale) / 2;
    } else if ((format & DT_BOTTOM) != 0) {
        top = draw_rect.bottom - layout.height * scale;
    }
    for (const auto& line : layout.lines) {
        int left = draw_rect.left;
        if ((format & DT_CENTER) != 0) {
            left += (draw_rect.right - draw_rect.left - line.width * scale) / 2;
        } else if ((format & DT_RIGHT) != 0) {
            left = draw_rect.right - line.width * scale;
        }
        for (const auto& glyph : line.glyphs) {
            if (glyph.image != nullptr) {
                draw_glyph(hdc, glyph, left + glyph.offset_x * scale,
                    top + glyph.offset_y * scale, scale);
            } else if (!glyph.fallback.empty()) {
                const auto* fallback_glyph = cached_fallback_glyph(
                    hdc, fallback.handle(), blob ? layout.line_height : fallback.line_height(), fallback.requested_height(),
                    fallback.weight(), fallback.uses_nokia_font(),
                    glyph.fallback, glyph.advance);
                if (fallback_glyph != nullptr) {
                    SetDCBrushColor(hdc, color);
                    for (int y = 0; y < fallback_glyph->height; ++y) {
                        for (int x = 0; x < fallback_glyph->width;) {
                            if (fallback_glyph->pixels[
                                    static_cast<std::size_t>(y) * fallback_glyph->width + x] == 0) {
                                ++x;
                                continue;
                            }
                            int end = x + 1;
                            while (end < fallback_glyph->width &&
                                fallback_glyph->pixels[
                                    static_cast<std::size_t>(y) * fallback_glyph->width + end] != 0) {
                                ++end;
                            }
                            const RECT pixels{
                                left + x * scale, top + y * scale,
                                left + end * scale, top + (y + 1) * scale};
                            FillRect(hdc, &pixels, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                            x = end;
                        }
                    }
                } else {
                    TextOutW(hdc, left, top, glyph.fallback.data(),
                        static_cast<int>(glyph.fallback.size()));
                }
            }
            left += glyph.advance * scale;
        }
        top += (layout.line_height + layout.line_spacing) * scale;
    }
    if (saved != 0) {
        RestoreDC(hdc, saved);
    }
}

}  // namespace dr::win
