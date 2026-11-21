#include "render/bitmap_font.hpp"

#include "render/win_render_private.hpp"

#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace dr::win {
bool uses_chinese_font(const FrameState& frame) {
    return frame.menu.language_index < frame.available_languages.size() &&
        frame.available_languages[frame.menu.language_index].locale.rfind("zh", 0) == 0;
}

namespace {

constexpr wchar_t kSystemFallbackFont[] = L"Microsoft YaHei UI";
std::vector<std::wstring> font_families;
std::size_t selected_font = 0;
#ifdef _DEBUG
std::wstring last_resolved_debug_font_face;
DebugFontTuning selected_debug_font_tuning;
#else
constexpr DebugFontTuning selected_debug_font_tuning{};
#endif


struct FallbackGlyphBitmap {
    int width = 0;
    int height = 0;
    std::unique_ptr<std::remove_pointer_t<HBITMAP>, decltype(&DeleteObject)> bitmap{nullptr, DeleteObject};
};

// TextOut can select a limited embedded strike at small sizes. Use the outline's
// native coverage when the selected face contains the glyph, retaining TextOut's
// font linking for characters only available through a Windows fallback face.
bool rasterize_outline(HDC dc, const std::wstring& text, std::uint32_t* pixels,
                       int width, int height) {
    WORD index{};
    if (text.size() != 1 ||
        GetGlyphIndicesW(dc, text.data(), 1, &index, GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR ||
        index == 0xffff) return false;
    const MAT2 identity{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    GLYPHMETRICS glyph{};
    constexpr UINT format = GGO_GLYPH_INDEX | GGO_GRAY8_BITMAP;
    const DWORD bytes = GetGlyphOutlineW(dc, index, format, &glyph, 0, nullptr, &identity);
    TEXTMETRICW metrics{};
    if (bytes == GDI_ERROR || !GetTextMetricsW(dc, &metrics)) return false;
    if (bytes == 0) return true;
    std::vector<std::uint8_t> mask(bytes);
    if (GetGlyphOutlineW(dc, index, format, &glyph, bytes, mask.data(), &identity) == GDI_ERROR) {
        return false;
    }
    const int stride = (static_cast<int>(glyph.gmBlackBoxX) + 3) & ~3;
    const int top = metrics.tmAscent - glyph.gmptGlyphOrigin.y;
    for (int y = 0; y < static_cast<int>(glyph.gmBlackBoxY); ++y) {
        if (top + y < 0 || top + y >= height) continue;
        for (int x = 0; x < static_cast<int>(glyph.gmBlackBoxX); ++x) {
            const int dst_x = glyph.gmptGlyphOrigin.x + x;
            if (dst_x < 0 || dst_x >= width) continue;
            const auto gray = (mask[y * stride + x] * 255u + 32u) / 64u;
            pixels[(top + y) * width + dst_x] = gray * 0x010101u;
        }
    }
    return true;
}

const FallbackGlyphBitmap* cached_fallback_glyph(
    HDC hdc, HFONT font, int font_height, int requested_height, int weight,
    bool chinese, COLORREF color,
    const std::wstring& text, int width) {
    using Key = std::tuple<int, int, int, std::size_t, bool, COLORREF, std::wstring>;
    static std::map<Key, FallbackGlyphBitmap> cache;
    const Key key{font_height, requested_height, weight, selected_font, chinese, color, text};
    if (const auto found = cache.find(key); found != cache.end()) {
        return &found->second;
    }

    FallbackGlyphBitmap glyph;
    glyph.width = std::max(1, width);
    glyph.height = std::max(1, font_height);
    const auto pixel_count = static_cast<std::size_t>(glyph.width) * glyph.height;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = glyph.width;
    info.bmiHeader.biHeight = -glyph.height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* dib_bits = nullptr;
    glyph.bitmap.reset(CreateDIBSection(hdc, &info, DIB_RGB_COLORS, &dib_bits, nullptr, 0));
    if (!glyph.bitmap || !dib_bits) {
        return nullptr;
    }

    auto* pixels = static_cast<std::uint32_t*>(dib_bits);
    std::fill_n(pixels, pixel_count, 0u);
    const auto old_bitmap = SelectObject(hdc, glyph.bitmap.get());
    const auto old_font = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(255, 255, 255));
    SetTextAlign(hdc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    if (!chinese || !rasterize_outline(hdc, text, pixels, glyph.width, glyph.height)) {
        TextOutW(hdc, 0, 0, text.data(), static_cast<int>(text.size()));
        GdiFlush();
    }
    SelectObject(hdc, old_font);
    SelectObject(hdc, old_bitmap);
    for (std::size_t index = 0; index < pixel_count; ++index) {
        const auto pixel = pixels[index];
        const auto brightness = (((pixel >> 16) & 0xFFu) +
            ((pixel >> 8) & 0xFFu) + (pixel & 0xFFu)) / 3;
        // The X3 screen captures contain 16 coverage levels including the background.
        const auto alpha = ((brightness + 8) / 17) * 17;
        pixels[index] = (alpha << 24) | ((GetRValue(color) * alpha / 255) << 16)
            | ((GetGValue(color) * alpha / 255) << 8) | (GetBValue(color) * alpha / 255);
    }
    // Cached DIBs own GDI handles; bound their number as debug settings change.
    if (cache.size() >= 512) cache.clear();
    return &cache.emplace(key, std::move(glyph)).first->second;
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

std::size_t palette_for(COLORREF color) {
    if (GetRValue(color) > GetBValue(color) + 24 &&
        GetGValue(color) > GetBValue(color)) {
        return 1;
    }
    return GetRValue(color) < 200 && GetBValue(color) >= GetRValue(color) ? 2 : 0;
}

}  // namespace

bool GameTextLayout::assign_bitmap_glyph(
    Glyph& glyph, const SpriteBlob& blob, std::size_t index,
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

void GameTextLayout::layout_text(
    HDC hdc, const FrameState& frame, std::wstring_view text, const SpriteBlob* blob,
    int max_width, int fallback_line_height, std::size_t palette) {
    const int spacing = blob != nullptr ? blob->compositions[0].parts[0].x : 0;
    const int baseline = blob != nullptr ? blob->compositions[0].parts[0].y : 0;
    line_spacing_ = blob == nullptr ? 0 : line_spacing_;
    if (blob != nullptr) {
        line_height_ = std::max(1, static_cast<int>(blob->modules_by_palette[0][0].height));
    } else {
        line_height_ = std::max(1, fallback_line_height);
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
    std::vector<Glyph> glyphs;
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
        Glyph glyph;
        if (character == '\n' && (format_ & DT_SINGLELINE) == 0) {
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

    Line line;
    const auto finish_line = [&] {
        while (!line.glyphs.empty() && line.glyphs.back().space) {
            line.width -= line.glyphs.back().advance;
            line.glyphs.pop_back();
        }
        if (!line.glyphs.empty()) {
            line.width = std::max(0, line.width - spacing);
        }
        width_ = std::max(width_, line.width);
        lines_.push_back(std::move(line));
        line = {};
    };
    const bool wrap = (format_ & DT_WORDBREAK) != 0 && (format_ & DT_SINGLELINE) == 0;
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
                [](const Glyph& item) { return item.space; });
            if (last_space != line.glyphs.rend()) {
                const auto break_at = static_cast<std::size_t>(
                    std::distance(line.glyphs.begin(), last_space.base()) - 1);
                Line remainder;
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
    height_ = static_cast<int>(lines_.size()) *
        (line_height_ + line_spacing_) - line_spacing_;
}

void GameTextLayout::draw_glyph(HDC hdc, const Glyph& glyph, int left, int top, int scale) {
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

const std::vector<std::wstring>& external_font_families() noexcept {
    return font_families;
}

std::size_t fallback_font_index() noexcept {
    return selected_font;
}

void select_fallback_font(std::size_t index) noexcept {
    if (index > font_families.size()) return;
    selected_font = index;
#ifdef _DEBUG
    last_resolved_debug_font_face.clear();
#endif
}

#ifdef _DEBUG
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
    const std::filesystem::path& font_directory) {
    if (font_directory.empty()) return;
    std::error_code error;
    std::vector<std::filesystem::path> paths;
    for (std::filesystem::directory_iterator it(font_directory, error), end;
         !error && it != end; it.increment(error)) {
        const auto& entry = *it;
        std::error_code entry_error;
        if (!entry.is_regular_file(entry_error)) continue;
        const auto ext = entry.path().extension().wstring();
        if (_wcsicmp(ext.c_str(), L".ttf") == 0 || _wcsicmp(ext.c_str(), L".otf") == 0 ||
            _wcsicmp(ext.c_str(), L".ttc") == 0) {
            paths.push_back(entry.path());
        }
    }
    if (paths.empty()) return;
    std::sort(paths.begin(), paths.end());

    using Microsoft::WRL::ComPtr;
    ComPtr<IDWriteFactory> factory;
    ComPtr<IDWriteGdiInterop> interop;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown**>(factory.GetAddressOf()))) ||
        FAILED(factory->GetGdiInterop(&interop))) return;

    for (const auto& path : paths) {
        ComPtr<IDWriteFontFile> file;
        BOOL supported = FALSE;
        DWRITE_FONT_FILE_TYPE file_type{};
        DWRITE_FONT_FACE_TYPE face_type{};
        UINT32 face_count = 0;
        if (FAILED(factory->CreateFontFileReference(path.c_str(), nullptr, &file)) ||
            FAILED(file->Analyze(&supported, &file_type, &face_type, &face_count)) ||
            !supported) continue;
        std::vector<std::wstring> families;
        for (UINT32 i = 0; i < face_count; ++i) {
            ComPtr<IDWriteFontFace> face;
            LOGFONTW description{};
            if (SUCCEEDED(factory->CreateFontFace(face_type, 1, file.GetAddressOf(), i,
                    DWRITE_FONT_SIMULATIONS_NONE, &face)) &&
                SUCCEEDED(interop->ConvertFontFaceToLOGFONT(face.Get(), &description)) &&
                description.lfFaceName[0] != L'\0') {
                families.emplace_back(description.lfFaceName);
            }
        }
        if (families.empty() || AddFontResourceExW(path.c_str(), FR_PRIVATE, nullptr) == 0) continue;
        registered_files_.push_back(path);
        font_families.insert(font_families.end(), families.begin(), families.end());
    }
    const auto compare = [](const std::wstring& a, const std::wstring& b) {
        return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE);
    };
    std::sort(font_families.begin(), font_families.end(),
        [&](const auto& a, const auto& b) { return compare(a, b) == CSTR_LESS_THAN; });
    font_families.erase(std::unique(font_families.begin(), font_families.end(),
        [&](const auto& a, const auto& b) { return compare(a, b) == CSTR_EQUAL; }), font_families.end());
}

PrivateFallbackFontRegistration::~PrivateFallbackFontRegistration() {
    for (const auto& path : registered_files_) {
        RemoveFontResourceExW(path.c_str(), FR_PRIVATE, nullptr);
    }
    font_families.clear();
    selected_font = 0;
}

GameTextLayout::GameTextLayout(HDC hdc, const FrameState& frame, std::wstring_view text,
                               int max_width, COLORREF color, int scale, UINT format,
                               GameTextStyle style)
    : scale_(std::max(1, scale)), format_(format), color_(color),
      chinese_(uses_chinese_font(frame)) {
    if (text.empty()) {
        return;
    }
    const auto* blob = font_blob(frame);
    const int bitmap_height = blob != nullptr ? blob->modules_by_palette[0][0].height : 12;
    if (!chinese_) {
        style = GameTextStyle::Normal;
    }
    font_height_ = selected_debug_font_tuning.size;
    font_weight_ = selected_debug_font_tuning.weight;
#ifndef _DEBUG
    if (!chinese_) {
        font_height_ = bitmap_height;
        font_weight_ = FW_BOLD;
    }
#endif
    if (style != GameTextStyle::Normal) {
        font_height_ += style == GameTextStyle::MenuMedium ? 2 : -2;
    }
    font_.reset(CreateFontW(-font_height_, 0, 0, 0, font_weight_, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        chinese_ ? ANTIALIASED_QUALITY : NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        selected_font ? font_families[selected_font - 1].c_str() : kSystemFallbackFont));
    const struct RestoreFont {
        HDC dc;
        HGDIOBJ previous;
        ~RestoreFont() {
            if (previous != nullptr) {
                SelectObject(dc, previous);
            }
        }
    } restore{hdc, font_ ? SelectObject(hdc, font_.get()) : nullptr};
    int font_line_height = std::max(1, bitmap_height);
    if (font_) {
#ifdef _DEBUG
        std::array<wchar_t, LF_FACESIZE> face{};
        if (GetTextFaceW(hdc, static_cast<int>(face.size()), face.data()) > 0) {
            last_resolved_debug_font_face = face.data();
        }
#endif
        TEXTMETRICW metrics{};
        if (GetTextMetricsW(hdc, &metrics)) {
            font_line_height = std::max(1, static_cast<int>(metrics.tmHeight));
        }
    }
    // The original medium and small Han styles advance independently of GDI padding.
    const int advance = style == GameTextStyle::Normal ? font_line_height : font_height_ + 2;
    layout_text(hdc, frame, text, blob, std::max(1, max_width / scale_), advance, palette_for(color_));
    glyph_height_ = blob != nullptr ? line_height_ : font_line_height;

    if (blob == nullptr
#ifndef _DEBUG
        && chinese_
#endif
    ) {
        offset_ = {selected_debug_font_tuning.offset_x * scale_,
                   selected_debug_font_tuning.offset_y * scale_};
    }
}

void GameTextLayout::draw(HDC hdc, const RECT& rect) const {
    if (lines_.empty() || rect.right <= rect.left || rect.bottom <= rect.top) {
        return;
    }
    const int saved = SaveDC(hdc);
    if (saved == 0) {
        return;
    }
    if (font_.get() != nullptr) {
        SelectObject(hdc, font_.get());
    }
    RECT draw_rect = rect;
    OffsetRect(&draw_rect, offset_.x, offset_.y);
    std::unique_ptr<std::remove_pointer_t<HDC>, decltype(&DeleteDC)> glyph_dc(nullptr, DeleteDC);
    IntersectClipRect(hdc, rect.left, rect.top, rect.right, rect.bottom);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color_);
    SetTextAlign(hdc, TA_LEFT | TA_TOP | TA_NOUPDATECP);
    int top = draw_rect.top;
    if ((format_ & DT_VCENTER) != 0) {
        top += (draw_rect.bottom - draw_rect.top - height_ * scale_) / 2;
    } else if ((format_ & DT_BOTTOM) != 0) {
        top = draw_rect.bottom - height_ * scale_;
    }
    for (const auto& line : lines_) {
        int left = draw_rect.left;
        if ((format_ & DT_CENTER) != 0) {
            left += (draw_rect.right - draw_rect.left - line.width * scale_) / 2;
        } else if ((format_ & DT_RIGHT) != 0) {
            left = draw_rect.right - line.width * scale_;
        }
        for (const auto& glyph : line.glyphs) {
            if (glyph.image != nullptr) {
                draw_glyph(hdc, glyph, left + glyph.offset_x * scale_,
                    top + glyph.offset_y * scale_, scale_);
            } else if (!glyph.fallback.empty()) {
                if (!glyph_dc) glyph_dc.reset(CreateCompatibleDC(hdc));
                const auto* fallback_glyph = glyph_dc ? cached_fallback_glyph(
                    glyph_dc.get(), font_.get(), glyph_height_,
                    font_height_, font_weight_,
                    chinese_, color_, glyph.fallback, glyph.advance) : nullptr;
                if (fallback_glyph != nullptr) {
                    const auto previous_bitmap = SelectObject(glyph_dc.get(), fallback_glyph->bitmap.get());
                    const int w = fallback_glyph->width, h = fallback_glyph->height;
                    AlphaBlend(hdc, left, top, w * scale_, h * scale_, glyph_dc.get(), 0, 0, w, h,
                        BLENDFUNCTION{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
                    SelectObject(glyph_dc.get(), previous_bitmap);
                } else {
                    TextOutW(hdc, left, top, glyph.fallback.data(),
                        static_cast<int>(glyph.fallback.size()));
                }
            }
            left += glyph.advance * scale_;
        }
        top += (line_height_ + line_spacing_) * scale_;
    }
    RestoreDC(hdc, saved);
}

SIZE measure_game_text(
    HDC hdc, const FrameState& frame, std::wstring_view text,
    int max_width, int scale, UINT format, GameTextStyle style) {
    return GameTextLayout(hdc, frame, text, max_width, RGB(255, 255, 255), scale, format, style).size();
}

void draw_game_text(
    HDC hdc, const FrameState& frame, const RECT& rect, std::wstring_view text,
    COLORREF color, int scale, UINT format, GameTextStyle style) {
    if (!text.empty() && rect.right > rect.left && rect.bottom > rect.top) {
        GameTextLayout(hdc, frame, text, rect.right - rect.left, color, scale, format, style).draw(hdc, rect);
    }
}

}  // namespace dr::win
