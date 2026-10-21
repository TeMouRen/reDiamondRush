#include "skel/win/win_shell.hpp"

#include "core/chest_rules.hpp"
#include "core/player_animation_rules.hpp"
#include "render/animation_timing.hpp"
#include "render/gameplay_layers.hpp"
#include "skel/win/win_midi_backend.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>
#include <wincodec.h>
#include <wrl/client.h>

namespace dr::win {

namespace {

constexpr COLORREF kTextColor = RGB(237, 241, 238);
constexpr COLORREF kMutedTextColor = RGB(160, 176, 185);
constexpr COLORREF kAccentColor = RGB(238, 173, 74);
constexpr COLORREF kPanelColor = RGB(19, 31, 43);
constexpr COLORREF kPanelEdgeColor = RGB(54, 72, 87);

COLORREF to_colorref(std::uint32_t rgb) {
    const BYTE red = static_cast<BYTE>((rgb >> 16) & 0xFF);
    const BYTE green = static_cast<BYTE>((rgb >> 8) & 0xFF);
    const BYTE blue = static_cast<BYTE>(rgb & 0xFF);
    return RGB(red, green, blue);
}

std::string format_last_error(const char* prefix) {
    const DWORD error = GetLastError();
    LPWSTR raw = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
                        FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;

    const DWORD size = FormatMessageW(
        flags,
        nullptr,
        error,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&raw),
        0,
        nullptr);

    std::string message = prefix;
    message += " (error ";
    message += std::to_string(error);
    message += ")";

    if (size != 0 && raw != nullptr) {
        const int utf8_size =
            WideCharToMultiByte(CP_UTF8, 0, raw, -1, nullptr, 0, nullptr, nullptr);
        if (utf8_size > 1) {
            std::string utf8(static_cast<std::size_t>(utf8_size - 1), '\0');
            WideCharToMultiByte(
                CP_UTF8, 0, raw, -1, utf8.data(), utf8_size, nullptr, nullptr);
            message += ": ";
            message += utf8;
        }
        LocalFree(raw);
    }

    return message;
}

void fill_rect(HDC hdc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(hdc, &rect, brush);
    DeleteObject(brush);
}

void stroke_rect(HDC hdc, const RECT& rect, COLORREF color) {
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HBRUSH brush = static_cast<HBRUSH>(GetStockObject(NULL_BRUSH));
    const auto old_pen = SelectObject(hdc, pen);
    const auto old_brush = SelectObject(hdc, brush);
    Rectangle(hdc, rect.left, rect.top, rect.right, rect.bottom);
    SelectObject(hdc, old_brush);
    SelectObject(hdc, old_pen);
    DeleteObject(pen);
}

void text_at(HDC hdc, int x, int y, const std::wstring& text, COLORREF color = kTextColor) {
    SetTextColor(hdc, color);
    TextOutW(hdc, x, y, text.c_str(), static_cast<int>(text.size()));
}

void text_centered(HDC hdc, const RECT& rect, const std::wstring& text, COLORREF color = kTextColor) {
    SetTextColor(hdc, color);
    RECT copy = rect;
    DrawTextW(hdc, text.c_str(), -1, &copy, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void draw_sprite_image(
    HDC hdc,
    int left,
    int top,
    const dr::DecodedImage& image,
    int scale = 1) {
    if (image.width == 0 || image.height == 0 || image.argb.empty()) {
        return;
    }
    std::vector<std::uint32_t> opaque(image.argb.size());
    constexpr std::uint32_t background = 0xFF131F2Bu;
    for (std::size_t pixel = 0; pixel < image.argb.size(); ++pixel) {
        const auto source = image.argb[pixel];
        const auto alpha = (source >> 24) & 0xffu;
        const auto inverse = 255u - alpha;
        const auto blend = [&](int shift) {
            return ((((source >> shift) & 0xffu) * alpha) +
                    (((background >> shift) & 0xffu) * inverse)) / 255u;
        };
        opaque[pixel] = 0xff000000u |
            (blend(16) << 16) | (blend(8) << 8) | blend(0);
    }
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = image.width;
    bitmap.bmiHeader.biHeight = -static_cast<LONG>(image.height);
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(
        hdc, left, top, image.width * scale, image.height * scale,
        0, 0, image.width, image.height,
        opaque.data(), &bitmap, DIB_RGB_COLORS, SRCCOPY);
}

std::wstring widen_ascii(const std::string& value) {
    return std::wstring(value.begin(), value.end());
}

std::wstring widen_utf8(std::string_view value) {
    if (value.empty()) {
        return {};
    }
    const auto size = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) {
        return L"\uFFFD";
    }
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        result.data(), size);
    return result;
}

std::wstring localized(
    const dr::FrameState& frame,
    std::size_t index,
    std::wstring_view fallback) {
    if (index < frame.localized_text.size() && !frame.localized_text[index].empty()) {
        return widen_utf8(frame.localized_text[index]);
    }
    return std::wstring(fallback);
}

void draw_combat_gate_message(
    HDC hdc,
    const RECT& viewport,
    const std::wstring& message) {
    if (message.empty()) {
        return;
    }

    const int viewport_width = std::max(1L, viewport.right - viewport.left);
    const int max_text_width = std::max(1, std::min(220, viewport_width - 20));
    HFONT message_font = CreateFontW(
        -12,
        0,
        0,
        0,
        FW_BOLD,
        FALSE,
        FALSE,
        FALSE,
        DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS,
        CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE,
        L"Microsoft YaHei UI");
    HGDIOBJ old_font = nullptr;
    if (message_font != nullptr) {
        old_font = SelectObject(hdc, message_font);
    }
    RECT measured{0, 0, max_text_width, 0};
    DrawTextW(
        hdc,
        message.c_str(),
        -1,
        &measured,
        DT_CALCRECT | DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    const int text_width = std::max(1L, measured.right - measured.left);
    const int text_height = std::max(1L, measured.bottom - measured.top);
    const int box_width = std::min(viewport_width - 4, text_width + 10);
    const int box_height = text_height + 10;
    const int box_left = viewport.left + (viewport_width - box_width) / 2;
    const int preferred_top = viewport.bottom - 62;
    const int box_top = std::clamp(
        preferred_top,
        static_cast<int>(viewport.top + 4),
        std::max(static_cast<int>(viewport.top + 4),
                 static_cast<int>(viewport.bottom - box_height - 4)));
    const RECT box{
        box_left,
        box_top,
        box_left + box_width,
        box_top + box_height};

    HBRUSH fill = CreateSolidBrush(RGB(0x0c, 0x2f, 0x39));
    HPEN border = CreatePen(PS_SOLID, 1, RGB(0xce, 0x9b, 0x00));
    const auto old_brush = SelectObject(hdc, fill);
    const auto old_pen = SelectObject(hdc, border);
    RoundRect(hdc, box.left, box.top, box.right, box.bottom, 10, 10);
    SelectObject(hdc, old_pen);
    SelectObject(hdc, old_brush);
    DeleteObject(border);
    DeleteObject(fill);

    const auto old_background = SetBkMode(hdc, TRANSPARENT);
    const auto old_color = SetTextColor(hdc, RGB(0xff, 0xff, 0xff));
    RECT text_rect{box.left + 5, box.top + 5, box.right - 5, box.bottom - 5};
    DrawTextW(
        hdc,
        message.c_str(),
        -1,
        &text_rect,
        DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    SetTextColor(hdc, old_color);
    SetBkMode(hdc, old_background);
    if (old_font != nullptr) {
        SelectObject(hdc, old_font);
    }
    if (message_font != nullptr) {
        DeleteObject(message_font);
    }
}

void draw_decoded_image(
    HDC hdc,
    const RECT& viewport,
    const dr::DecodedImage& image) {
    if (image.width == 0 || image.height == 0 || image.argb.empty()) {
        return;
    }
    const int available_width = std::max(1L, viewport.right - viewport.left - 40L);
    const int available_height = std::max(1L, viewport.bottom - viewport.top - 40L);
    const int scale = std::max(1, std::min({
        16,
        available_width / static_cast<int>(image.width),
        available_height / static_cast<int>(image.height)}));
    const int output_width = static_cast<int>(image.width) * scale;
    const int output_height = static_cast<int>(image.height) * scale;
    const int output_left = viewport.left + (viewport.right - viewport.left - output_width) / 2;
    const int output_top = viewport.top + (viewport.bottom - viewport.top - output_height) / 2;

    std::vector<std::uint32_t> bgra(
        static_cast<std::size_t>(output_width) * static_cast<std::size_t>(output_height));
    for (int y = 0; y < output_height; ++y) {
        const auto source_y = static_cast<std::size_t>(y / scale);
        for (int x = 0; x < output_width; ++x) {
            const auto source_x = static_cast<std::size_t>(x / scale);
            const auto source = image.argb[source_x + source_y * image.width];
            const auto alpha = (source >> 24) & 0xFFu;
            const auto checker = (((x / 12) + (y / 12)) & 1) == 0 ? 0xFF2A3036u : 0xFF3B434Au;
            const auto inverse = 255u - alpha;
            const auto blend = [&](int shift) {
                return ((((source >> shift) & 0xFFu) * alpha) +
                        (((checker >> shift) & 0xFFu) * inverse)) / 255u;
            };
            bgra[static_cast<std::size_t>(x) + static_cast<std::size_t>(y) * output_width] =
                (blend(16) << 16) | (blend(8) << 8) | blend(0);
        }
    }

    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = output_width;
    bitmap.bmiHeader.biHeight = -output_height;
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(
        hdc,
        output_left,
        output_top,
        output_width,
        output_height,
        0,
        0,
        output_width,
        output_height,
        bgra.data(),
        &bitmap,
        DIB_RGB_COLORS,
        SRCCOPY);
    stroke_rect(
        hdc,
        RECT{output_left - 1, output_top - 1,
             output_left + output_width + 1, output_top + output_height + 1},
        RGB(91, 105, 113));
}

class SoftwareSurface final {
public:
    SoftwareSurface(int width, int height, std::uint32_t color)
        : width_(width),
          height_(height),
          pixels_(static_cast<std::size_t>(width) * height, color | 0xFF000000u) {}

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

const dr::SpriteBlob* find_sprite_blob(
    const dr::FrameState& frame,
    const std::string& file_name,
    std::size_t entry_index) {
    const auto pack = std::find_if(
        frame.sprite_packs.begin(),
        frame.sprite_packs.end(),
        [&](const dr::SpritePack& candidate) {
            return candidate.file_name == file_name;
        });
    if (pack == frame.sprite_packs.end() || entry_index >= pack->entries.size()) {
        return nullptr;
    }
    const auto& entry = pack->entries[entry_index];
    return entry.blob ? &*entry.blob : nullptr;
}

const dr::RenderedSprite* cached_composition(
    const dr::SpriteBlob* blob,
    std::size_t composition_index,
    std::size_t palette_index,
    std::uint8_t transform = 0) {
    if (blob == nullptr) {
        return nullptr;
    }
    using Key = std::tuple<const dr::SpriteBlob*, std::size_t, std::size_t, std::uint8_t>;
    static std::map<Key, dr::RenderedSprite> cache;
    const Key key{blob, composition_index, palette_index, transform};
    if (const auto found = cache.find(key); found != cache.end()) {
        return &found->second;
    }
    std::string error;
    auto rendered = dr::render_sprite_composition_anchored(
        *blob, composition_index, palette_index, transform, error);
    if (!rendered) {
        return nullptr;
    }
    return &cache.emplace(key, std::move(*rendered)).first->second;
}

const dr::RenderedSprite* cached_animation_frame(
    const dr::SpriteBlob* blob,
    std::size_t animation_index,
    std::size_t frame_index,
    std::size_t palette_index,
    std::uint8_t transform = 0) {
    if (blob == nullptr) {
        return nullptr;
    }
    using Key = std::tuple<const dr::SpriteBlob*, std::size_t, std::size_t, std::size_t, std::uint8_t>;
    static std::map<Key, dr::RenderedSprite> cache;
    const Key key{blob, animation_index, frame_index, palette_index, transform};
    if (const auto found = cache.find(key); found != cache.end()) {
        return &found->second;
    }
    std::string error;
    auto rendered = dr::render_sprite_animation_frame(
        *blob, animation_index, frame_index, palette_index, transform, error);
    if (!rendered) {
        return nullptr;
    }
    return &cache.emplace(key, std::move(*rendered)).first->second;
}

void blit_anchored(
    SoftwareSurface& surface,
    const dr::RenderedSprite* sprite,
    int anchor_x,
    int anchor_y) {
    if (sprite == nullptr) {
        return;
    }
    surface.blit(
        sprite->image,
        anchor_x - sprite->origin_x,
        anchor_y - sprite->origin_y);
}

void blit_ui_number_right(
    SoftwareSurface& surface,
    int right,
    int top,
    std::size_t value,
    const std::vector<dr::DecodedImage>& modules) {
    if (modules.size() < 10) {
        return;
    }
    if (value == 0) {
        surface.blit(modules[0], right - modules[0].width, top);
        return;
    }
    while (value > 0) {
        const auto digit = value % 10;
        value /= 10;
        right -= modules[digit].width;
        surface.blit(modules[digit], right, top);
    }
}

constexpr int kOriginalMenuWidth = 240;
constexpr int kOriginalMenuHeight = 320;

struct OriginalMenuViewport final {
    int left = 0;
    int top = 0;
    int scale = 1;
};

OriginalMenuViewport original_menu_viewport(const RECT& client) {
    const int width = std::max(1L, client.right - client.left);
    const int height = std::max(1L, client.bottom - client.top);
    const int scale = std::max(1, std::min(width / kOriginalMenuWidth, height / kOriginalMenuHeight));
    return {
        client.left + (width - kOriginalMenuWidth * scale) / 2,
        client.top + (height - kOriginalMenuHeight * scale) / 2,
        scale};
}

void present_original_menu(
    HDC hdc,
    const RECT& client,
    const SoftwareSurface& surface,
    const OriginalMenuViewport& viewport) {
    fill_rect(hdc, client, RGB(7, 9, 10));
    surface.draw(
        hdc,
        viewport.left,
        viewport.top,
        kOriginalMenuWidth * viewport.scale,
        kOriginalMenuHeight * viewport.scale);
}

void original_text(
    HDC hdc,
    const OriginalMenuViewport& viewport,
    const RECT& logical_rect,
    const std::wstring& value,
    COLORREF color,
    int logical_height,
    UINT format = DT_CENTER | DT_VCENTER | DT_SINGLELINE) {
    const RECT physical{
        viewport.left + logical_rect.left * viewport.scale,
        viewport.top + logical_rect.top * viewport.scale,
        viewport.left + logical_rect.right * viewport.scale,
        viewport.top + logical_rect.bottom * viewport.scale};
    HFONT font = CreateFontW(
        -std::max(8, logical_height * viewport.scale),
        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    const auto old_font = SelectObject(hdc, font);
    SetTextColor(hdc, color);
    RECT text_rect = physical;
    DrawTextW(hdc, value.c_str(), -1, &text_rect, format);
    SelectObject(hdc, old_font);
    DeleteObject(font);
}

std::optional<dr::DecodedImage> decode_original_png(std::span<const std::uint8_t> bytes) {
    if (bytes.empty() || bytes.size() > std::numeric_limits<DWORD>::max()) {
        return std::nullopt;
    }
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&factory)))) {
        return std::nullopt;
    }
    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(
            const_cast<BYTE*>(reinterpret_cast<const BYTE*>(bytes.data())),
            static_cast<DWORD>(bytes.size())))) {
        return std::nullopt;
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(
            stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
        return std::nullopt;
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) {
        return std::nullopt;
    }
    UINT width = 0;
    UINT height = 0;
    if (FAILED(frame->GetSize(&width, &height)) || width == 0 || height == 0) {
        return std::nullopt;
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(
            frame.Get(), GUID_WICPixelFormat32bppRGBA,
            WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        return std::nullopt;
    }
    const UINT stride = width * 4;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(stride) * height);
    if (FAILED(converter->CopyPixels(nullptr, stride, static_cast<UINT>(rgba.size()), rgba.data()))) {
        return std::nullopt;
    }
    dr::DecodedImage image;
    image.width = static_cast<std::uint16_t>(width);
    image.height = static_cast<std::uint16_t>(height);
    image.argb.resize(static_cast<std::size_t>(width) * height);
    for (std::size_t pixel = 0; pixel < image.argb.size(); ++pixel) {
        const auto offset = pixel * 4;
        image.argb[pixel] =
            (static_cast<std::uint32_t>(rgba[offset + 3]) << 24) |
            (static_cast<std::uint32_t>(rgba[offset]) << 16) |
            (static_cast<std::uint32_t>(rgba[offset + 1]) << 8) |
            rgba[offset + 2];
    }
    return image;
}

const dr::DecodedImage* cached_original_png(const std::vector<std::uint8_t>& bytes) {
    using Key = std::pair<const std::uint8_t*, std::size_t>;
    static std::map<Key, dr::DecodedImage> cache;
    const Key key{bytes.data(), bytes.size()};
    if (const auto found = cache.find(key); found != cache.end()) {
        return &found->second;
    }
    auto decoded = decode_original_png(bytes);
    if (!decoded) {
        return nullptr;
    }
    return &cache.emplace(key, std::move(*decoded)).first->second;
}

void draw_original_splash(
    SoftwareSurface& surface,
    const dr::FrameState& frame,
    bool include_copyright) {
    if (const auto* background = cached_original_png(frame.splash_images[1])) {
        surface.blit(*background, 0, 0);
    }
    if (const auto* logo = cached_original_png(frame.splash_images[0])) {
        surface.blit(*logo, 0, 0);
    }
    if (include_copyright) {
        if (const auto* copyright = cached_original_png(frame.splash_images[2])) {
            surface.blit(*copyright, (kOriginalMenuWidth - copyright->width) / 2, 303);
        }
    }
}

void blit_centered(SoftwareSurface& surface, const dr::RenderedSprite* sprite, int center_x, int center_y) {
    if (sprite == nullptr) {
        return;
    }
    surface.blit(
        sprite->image,
        center_x - static_cast<int>(sprite->image.width) / 2,
        center_y - static_cast<int>(sprite->image.height) / 2);
}

void draw_brand(HDC hdc, const RECT& client, const std::wstring& section) {
    text_at(hdc, 36, 28, L"DIAMOND RUSH", kTextColor);
    text_at(hdc, 38, 55, section, kAccentColor);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(70, 89, 101));
    const auto old_pen = SelectObject(hdc, pen);
    MoveToEx(hdc, 36, 78, nullptr);
    LineTo(hdc, client.right - 36, 78);
    SelectObject(hdc, old_pen);
    DeleteObject(pen);
}

void draw_footer(HDC hdc, const RECT& client, const std::wstring& text) {
    RECT footer{36, client.bottom - 48, client.right - 36, client.bottom - 20};
    text_centered(hdc, footer, text, kMutedTextColor);
}

void draw_menu_item(HDC hdc, int x, int y, int width, const std::wstring& label, bool selected) {
    RECT item{x, y, x + width, y + 44};
    if (selected) {
        fill_rect(hdc, item, RGB(53, 67, 76));
        stroke_rect(hdc, item, kAccentColor);
        text_at(hdc, x + 16, y + 13, L">", kAccentColor);
        text_at(hdc, x + 40, y + 13, label, kTextColor);
    } else {
        text_at(hdc, x + 40, y + 13, label, kMutedTextColor);
    }
}

void draw_title_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFFCB7D12u);
    draw_original_splash(surface, frame, true);
    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    if ((frame.menu.visual_tick / 10) % 2 == 0) {
        original_text(
            hdc, viewport, RECT{0, 245, 240, 268},
            localized(frame, 46, L"Press any key"), RGB(255, 247, 205), 8);
    }
}

void draw_main_menu(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    const auto& menu = frame.menu;
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFFCB7D12u);
    draw_original_splash(surface, frame, false);
    struct MenuLine final {
        std::size_t id;
        std::wstring label;
    };
    std::vector<MenuLine> lines;
    if (menu.save_ready) {
        lines.push_back({0, localized(frame, 16, L"Continue")});
    }
    lines.push_back({1, localized(frame, 40, L"New game")});
    lines.push_back({3, L"Options"});
    lines.push_back({2, localized(frame, 18, L"Help")});
    lines.push_back({4, localized(frame, 22, L"Exit")});
    const int first_y = kOriginalMenuHeight - static_cast<int>(lines.size()) * 15 - 3;
    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    surface.fill(0, first_y - 3, kOriginalMenuWidth, 1, 0xFF000000u);
    surface.fill(0, first_y - 2, kOriginalMenuWidth, 1, 0xFFFFFFFFu);
    surface.fill(0, 318, kOriginalMenuWidth, 1, 0xFF000000u);
    surface.fill(0, 319, kOriginalMenuWidth, 1, 0xFFFFFFFFu);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const int y = first_y + static_cast<int>(index) * 15;
        if (menu.selected_item == lines[index].id) {
            surface.fill(0, y, kOriginalMenuWidth, 15, 0xFFCE9B00u);
            blit_centered(surface, cached_composition(controls, 2, 0), 48, y + 8);
            blit_centered(surface, cached_composition(controls, 2, 0, 1), 192, y + 8);
        }
    }
    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const int y = first_y + static_cast<int>(index) * 15;
        original_text(
            hdc, viewport, RECT{20, y, 220, y + 15}, lines[index].label,
            menu.selected_item == lines[index].id ? RGB(255, 255, 255) : RGB(242, 242, 230), 7);
    }
}

void draw_world_select(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    const auto& menu = frame.menu;
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFF0B392Bu);
    const auto* floor = find_sprite_blob(frame, "0.f", 3);
    if (floor != nullptr && !floor->modules_by_palette.empty() &&
        !floor->modules_by_palette[0].empty()) {
        const auto& tile = floor->modules_by_palette[0][0];
        for (int y = 0; y < kOriginalMenuHeight; y += tile.height) {
            for (int x = 0; x < kOriginalMenuWidth; x += tile.width) {
                surface.blit(tile, x, y);
            }
        }
    }
    const auto* wheel = find_sprite_blob(frame, "mmv.f", 0);
    if (const auto* wheel_sprite = cached_composition(wheel, 0, 0)) {
        surface.blit(wheel_sprite->image, 60, 76);
    }
    constexpr std::array<std::pair<int, int>, 3> item_positions{{
        {96, 113}, {144, 113}, {120, 159}}};
    constexpr std::array<std::size_t, 3> world_icon_entries{3, 2, 1};
    for (std::size_t index = 0; index < item_positions.size(); ++index) {
        const auto* icon = find_sprite_blob(frame, "mmv.f", world_icon_entries[index]);
        blit_centered(
            surface,
            cached_composition(icon, 0, 0),
            item_positions[index].first,
            item_positions[index].second);
    }
    const auto selected = std::min<std::size_t>(menu.selected_item, 3);
    const auto* pointer = find_sprite_blob(frame, "mmv.f", 4);
    constexpr std::array<std::pair<int, int>, 4> pointer_offsets{{
        {-33, -54}, {14, -54}, {-8, -8}, {22, 2}}};
    const dr::RenderedSprite* pointer_sprite = cached_composition(pointer, 0, 0);
    if (pointer != nullptr && !pointer->animations.empty() &&
        !pointer->animations[0].frames.empty()) {
        pointer_sprite = cached_animation_frame(
            pointer,
            0,
            timed_animation_frame(pointer->animations[0], menu.visual_tick),
            0);
    }
    blit_anchored(
        surface,
        pointer_sprite,
        120 + pointer_offsets[selected].first,
        136 + pointer_offsets[selected].second);
    const std::array<std::wstring, 4> names{
        localized(frame, 1, L"Angkor Wat"),
        localized(frame, 4, L"Bavaria"),
        localized(frame, 64, L"Siberia"),
        localized(frame, 63, L"Shop")};
    surface.fill(20, 231, 200, 38, 0xFF6C490Bu);
    surface.fill(20, 231, 200, 1, 0xFFE7B24Cu);
    surface.fill(20, 268, 200, 1, 0xFF2A1804u);
    surface.fill(20, 231, 1, 38, 0xFFE7B24Cu);
    surface.fill(219, 231, 1, 38, 0xFF2A1804u);
    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    blit_anchored(surface, cached_composition(controls, 0, 0), 2, 303);
    blit_anchored(surface, cached_composition(controls, 3, 0), 222, 303);
    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    constexpr std::array<int, 3> prices{0, 10, 25};
    const bool shop_selected = selected == 3;
    const bool unlocked = shop_selected || selected == 0 || menu.total_special_collected >=
        static_cast<std::size_t>(prices[selected]);
    const auto prompt = shop_selected
        ? localized(frame, 63, L"Shop")
        : unlocked
        ? localized(frame, 28, L"Go to map")
        : std::to_wstring(prices[selected]) + L" " + localized(frame, 27, L"diamonds");
    original_text(hdc, viewport, RECT{24, 234, 216, 250}, prompt, RGB(255, 240, 190), 7);
    original_text(hdc, viewport, RECT{24, 250, 216, 266}, names[selected], RGB(255, 255, 255), 8);
}

void draw_shop_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    const auto& menu = frame.menu;
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFF2A1608u);
    const auto* floor = find_sprite_blob(frame, "0.f", 3);
    if (floor != nullptr && !floor->modules_by_palette.empty() &&
        !floor->modules_by_palette[0].empty()) {
        const auto& tile = floor->modules_by_palette[0][0];
        for (int y = 0; y < kOriginalMenuHeight; y += tile.height) {
            for (int x = 0; x < kOriginalMenuWidth; x += tile.width) {
                surface.blit(tile, x, y);
            }
        }
        surface.blend_fill(0, 0, kOriginalMenuWidth, kOriginalMenuHeight, 0xFF180C04u, 150);
    }

    surface.fill(0, 0, 240, 16, 0xFF000000u);
    surface.fill(0, 15, 240, 1, 0xFFFFFFFFu);
    surface.fill(10, 35, 220, 90, 0xFF41340Du);
    surface.fill(10, 155, 220, 70, 0xFF41340Du);
    surface.fill(10, 35, 220, 1, 0xFF9B8241u);
    surface.fill(10, 224, 220, 1, 0xFF1C1005u);

    const auto selected = std::min<std::size_t>(menu.selected_item, 3);
    const auto* selector = find_sprite_blob(frame, "ms.f", 0);
    blit_anchored(
        surface,
        cached_composition(selector, 14, 0),
        20,
        60 + static_cast<int>(selected) * 20);

    const auto* shop_items = find_sprite_blob(frame, "mmv.f", 5);
    for (std::size_t item = 0; item < 4; ++item) {
        blit_anchored(
            surface,
            cached_composition(shop_items, item, 0),
            27,
            58 + static_cast<int>(item) * 20);
    }

    const auto* gameplay_ui = find_sprite_blob(frame, "ui.f", 2);
    if (gameplay_ui != nullptr && !gameplay_ui->modules_by_palette.empty() &&
        gameplay_ui->modules_by_palette[0].size() > 17) {
        const auto& modules = gameplay_ui->modules_by_palette[0];
        int x = 100;
        surface.blit(modules[11], x, 175);
        x += modules[11].width;
        for (int segment = 0; segment < 8; ++segment) {
            const bool filled = segment < 4 ||
                segment < static_cast<int>(menu.shop_preview_max_health);
            const auto module = filled ? 15u : 13u;
            surface.blit(modules[module], x, 175);
            x += modules[module].width;
        }
        surface.blit(modules[17], x, 175);
    }

    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    blit_anchored(surface, cached_composition(controls, 0, 0), 2, 303);
    blit_anchored(surface, cached_composition(controls, 3, 0), 222, 303);

    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    original_text(
        hdc, viewport, RECT{0, 1, 240, 15}, localized(frame, 63, L"Shop"),
        RGB(255, 255, 255), 8);
    for (std::size_t item = 0; item < 4; ++item) {
        original_text(
            hdc,
            viewport,
            RECT{53, 58 + static_cast<int>(item) * 20, 220, 76 + static_cast<int>(item) * 20},
            localized(frame, 120 + item, L"Armor " + std::to_wstring(item + 1)),
            item == selected ? RGB(255, 238, 176) : RGB(255, 255, 255),
            7,
            DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }

    const auto message = localized(
        frame,
        menu.shop_message_text,
        menu.shop_message_text == 0 ? L"Purchased" :
            menu.shop_message_text == 41 ? L"Not enough diamonds" : L"Press Enter to buy");
    const auto purchase_text = menu.shop_price >= 0
        ? localized(frame, 47, L"Cost:") + L" " + std::to_wstring(menu.shop_price) +
            L" " + localized(frame, 19, L"diamonds")
        : message;
    original_text(
        hdc, viewport, RECT{16, 194, 224, 219}, purchase_text,
        RGB(255, 244, 201), 7, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    original_text(
        hdc, viewport, RECT{16, 232, 224, 250}, message,
        RGB(255, 255, 255), 7, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    original_text(
        hdc, viewport, RECT{16, 254, 224, 272},
        localized(frame, 125, L"You have") + L" " + std::to_wstring(menu.shop_balance) +
            L" " + localized(frame, 19, L"diamonds"),
        RGB(255, 244, 201), 7, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void draw_global_notice(
    HDC hdc,
    const RECT& client,
    const dr::FrameState& frame) {
    if (!frame.menu.shop_purchase_notice) {
        return;
    }
    const auto viewport = original_menu_viewport(client);
    const RECT logical_box{30, 138, 210, 182};
    const RECT physical_box{
        viewport.left + logical_box.left * viewport.scale,
        viewport.top + logical_box.top * viewport.scale,
        viewport.left + logical_box.right * viewport.scale,
        viewport.top + logical_box.bottom * viewport.scale};
    fill_rect(hdc, physical_box, RGB(65, 52, 13));
    stroke_rect(hdc, physical_box, RGB(155, 130, 65));
    original_text(
        hdc,
        viewport,
        RECT{36, 144, 204, 176},
        localized(frame, 32, L"Item purchased"),
        RGB(255, 255, 255),
        8,
        DT_CENTER | DT_VCENTER | DT_WORDBREAK);
}

void draw_level_select(HDC hdc, const RECT& client, const dr::FrameState& frame, const dr::WorldMap& map) {
    const auto& menu = frame.menu;
    constexpr std::array<std::uint32_t, 3> backgrounds{0xFF0E5512u, 0xFF0D4351u, 0xFF4F818Eu};
    constexpr std::array<std::uint32_t, 3> status_bars{0xFF2F7B46u, 0xFF3D618Au, 0xFF38A1BDu};
    const auto world = std::min<std::size_t>(menu.world_index, backgrounds.size() - 1);
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, backgrounds[world]);
    const auto* banner_blob = find_sprite_blob(frame, "ms.f", world + 2);
    const auto* map_panel_blob = find_sprite_blob(frame, "ms.f", 1);
    const auto* map_icons = find_sprite_blob(frame, "ms.f", 0);
    blit_anchored(surface, cached_composition(banner_blob, 0, 0), 120, 0);
    blit_anchored(surface, cached_composition(map_panel_blob, 0, 0), 120, 169);
    const auto point_for = [](std::uint8_t x, std::uint8_t y) {
        return std::pair<int, int>{37 + static_cast<int>(x) * 13, 73 + static_cast<int>(y) * 13};
    };
    for (const auto& node : map.nodes) {
        const auto [from_x, from_y] = point_for(node.x, node.y);
        for (const auto& link : node.links) {
            if (link.x < node.x || (link.x == node.x && link.y < node.y)) {
                continue;
            }
            const auto [to_x, to_y] = point_for(link.x, link.y);
            const int distance = std::max(std::abs(to_x - from_x), std::abs(to_y - from_y));
            const int steps = std::max(1, distance / 5);
            for (int step = 1; step < steps; ++step) {
                const int x = from_x + (to_x - from_x) * step / steps;
                const int y = from_y + (to_y - from_y) * step / steps;
                blit_anchored(surface, cached_composition(map_icons, 2, 0), x, y);
            }
        }
    }
    for (std::size_t index = 0; index < map.nodes.size(); ++index) {
        const auto& node = map.nodes[index];
        const auto [center_x, center_y] = point_for(node.x, node.y);
        const bool selected = index == menu.level_index;
        const auto base_composition = node.kind == 1 ? 13u : 0u;
        blit_anchored(surface, cached_composition(map_icons, base_composition, 0), center_x, center_y);
        const bool completed = node.value < frame.world_level_flags.size() &&
            (frame.world_level_flags[node.value] & 2u) != 0;
        if (completed) {
            blit_anchored(surface, cached_composition(map_icons, 17, 0), center_x, center_y);
        }
        if (selected) {
            blit_anchored(
                surface,
                cached_composition(map_icons, (menu.visual_tick / 8) % 2 == 0 ? 6 : 7, 0),
                center_x,
                center_y);
        }
    }
    surface.fill(0, 282, 240, 23, status_bars[world]);
    surface.fill(0, 282, 240, 2, 0xFF1C251Eu);
    blit_anchored(surface, cached_composition(map_icons, 12, 0), 11, 284);
    blit_anchored(surface, cached_composition(map_icons, 11, 0), 80, 285);
    blit_anchored(surface, cached_composition(map_icons, 10, 0), 155, 285);
    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    original_text(hdc, viewport, RECT{38, 285, 75, 304}, std::to_wstring(menu.player_lives), RGB(255, 251, 211), 7, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    original_text(hdc, viewport, RECT{99, 285, 151, 304}, std::to_wstring(menu.total_collected), RGB(255, 251, 211), 7, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    original_text(hdc, viewport, RECT{174, 285, 225, 304}, std::to_wstring(menu.total_special_collected), RGB(255, 251, 211), 7, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    const auto level_label = menu.level_index < map.nodes.size() && map.nodes[menu.level_index].kind == 1
        ? L"Gate"
        : L"Level " + std::to_wstring(menu.archive_level_index + 1);
    original_text(hdc, viewport, RECT{12, 304, 228, 319}, level_label, RGB(255, 245, 204), 7);
}

void draw_level_preview(HDC hdc, const RECT& client, const dr::MenuFrame& menu, const dr::WorldLevel& level) {
    draw_brand(hdc, client, L"LEVEL PREVIEW");
    const auto summary = dr::summarize_world_level(level);
    RECT info{64, 126, 512, 468};
    fill_rect(hdc, info, kPanelColor);
    stroke_rect(hdc, info, kPanelEdgeColor);
    text_at(hdc, 94, 164, L"LEVEL " + std::to_wstring(menu.archive_level_index + 1), kAccentColor);
    text_at(hdc, 94, 214, std::to_wstring(level.width) + L" x " + std::to_wstring(level.height) + L" tiles", kTextColor);
    text_at(hdc, 94, 258, L"Collectibles  " + std::to_wstring(summary.collectible_tiles), kMutedTextColor);
    text_at(hdc, 94, 292, L"World markers  " + std::to_wstring(summary.marker_tiles), kMutedTextColor);
    text_at(hdc, 94, 350, L"Start with the original tile data", kMutedTextColor);
    draw_menu_item(hdc, 86, 386, 350, L"Start level", menu.selected_item == 0);
    draw_menu_item(hdc, 86, 435, 350, L"Back", menu.selected_item == 1);

    RECT preview{570, 126, client.right - 64, 468};
    fill_rect(hdc, preview, RGB(12, 20, 28));
    stroke_rect(hdc, preview, kPanelEdgeColor);
    text_centered(hdc, RECT{preview.left, preview.top + 18, preview.right, preview.top + 46}, L"ORIGINAL TILE LAYOUT", kMutedTextColor);
    const int cell_width = (preview.right - preview.left - 40) / static_cast<int>(level.width);
    const int cell_height = (preview.bottom - preview.top - 100) / static_cast<int>(level.height);
    const int cell = std::max(1, std::min({12, cell_width, cell_height}));
    const int board_width = cell * level.width;
    const int board_height = cell * level.height;
    const int left = preview.left + (preview.right - preview.left - board_width) / 2;
    const int top = preview.top + 70 + (preview.bottom - preview.top - 90 - board_height) / 2;
    for (std::uint16_t y = 0; y < level.height; ++y) {
        for (std::uint16_t x = 0; x < level.width; ++x) {
            const auto tile = level.base_tiles[static_cast<std::size_t>(x) + static_cast<std::size_t>(y) * level.width];
            const COLORREF color = tile == 255 ? RGB(16, 23, 31) : tile == 2 ? RGB(230, 180, 68) : tile == 10 ? RGB(88, 127, 128) : tile < 3 ? RGB(72, 113, 116) : RGB(47, 72, 83);
            RECT tile_rect{left + x * cell, top + y * cell, left + (x + 1) * cell, top + (y + 1) * cell};
            fill_rect(hdc, tile_rect, color);
        }
    }
    draw_footer(hdc, client, L"Enter starts the level    Esc returns");
}

void draw_game_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    draw_brand(hdc, client, L"GAMEPLAY");
    if (!frame.active_level) {
        return;
    }
    const auto& level = *frame.active_level;
    constexpr int tile_size = 24;
    const int board_area_width = std::max(1, static_cast<int>(client.right - 360));
    const int board_area_height = std::max(1, static_cast<int>(client.bottom - 170));
    const int visible_columns = std::max(1, std::min(
        static_cast<int>(level.width), board_area_width / tile_size));
    const int visible_rows = std::max(1, std::min(
        static_cast<int>(level.height), board_area_height / tile_size));
    const int board_width = visible_columns * tile_size;
    const int board_height = visible_rows * tile_size;
    const int left = 36 + std::max(0, (board_area_width - board_width) / 2);
    const int top = 96 + std::max(0, (board_area_height - board_height) / 2);
    // Turning changes facing only. A turn is not a one-tile movement, so its
    // input lock must never be reused as a world-pixel interpolation offset.
    const auto player_offset = static_cast<int>(frame.menu.player_motion_ticks);
    int player_offset_x = 0;
    int player_offset_y = 0;
    switch (frame.menu.player_motion_direction) {
    case dr::MoveDirection::Left: player_offset_x = player_offset; break;
    case dr::MoveDirection::Right: player_offset_x = -player_offset; break;
    case dr::MoveDirection::Up: player_offset_y = player_offset; break;
    case dr::MoveDirection::Down: player_offset_y = -player_offset; break;
    }

    const int player_world_x = static_cast<int>(frame.menu.player_x) * tile_size + player_offset_x;
    const int player_world_y = static_cast<int>(frame.menu.player_y) * tile_size + player_offset_y;
    int player_water_bob_y = 0;
    const auto player_below_y = static_cast<std::size_t>(frame.menu.player_y) + 1u;
    if (frame.menu.player_x < level.width && player_below_y < level.height &&
        level.environment_tiles.size() == level.tile_count()) {
        const auto below = static_cast<std::size_t>(frame.menu.player_x) +
            player_below_y * level.width;
        const bool moving_vertically = frame.menu.player_motion_ticks > 0 &&
            (frame.menu.player_motion_direction == dr::MoveDirection::Up ||
             frame.menu.player_motion_direction == dr::MoveDirection::Down);
        player_water_bob_y = dr::player_water_bob_offset(
            frame.menu.player_x,
            frame.menu.visual_tick,
            moving_vertically,
            level.environment_tiles[below] != 0,
            level.base_tiles[below]);
    }
    const int maximum_camera_x = std::max(
        0,
        static_cast<int>(level.width) * tile_size - board_width);
    const int maximum_camera_y = std::max(
        0,
        static_cast<int>(level.height) * tile_size - board_height);
    const int camera_pixel_x = std::clamp(
        frame.menu.combat_gate_cutscene_active
            ? static_cast<int>(frame.menu.combat_camera_focus_x) -
                (visible_columns / 2) * tile_size
            : player_world_x - (visible_columns / 2) * tile_size,
        0,
        maximum_camera_x);
    const int camera_pixel_y = std::clamp(
        frame.menu.combat_gate_cutscene_active
            ? static_cast<int>(frame.menu.combat_camera_focus_y) -
                (visible_rows / 2) * tile_size
            : player_world_y - (visible_rows / 2) * tile_size,
        0,
        maximum_camera_y);
    const int camera_x = camera_pixel_x / tile_size;
    const int camera_y = camera_pixel_y / tile_size;
    const int camera_shift_x = -(camera_pixel_x % tile_size);
    const int camera_shift_y = -(camera_pixel_y % tile_size);

    SoftwareSurface surface(board_width, board_height, 0xFF101820u);
    const auto world_pack = std::to_string(frame.menu.world_index) + ".f";
    const auto* world_objects = find_sprite_blob(frame, world_pack, 0);
    const auto* diggable_terrain = find_sprite_blob(frame, world_pack, 1);
    const auto* static_terrain = find_sprite_blob(frame, world_pack, 2);
    const auto* climb_floor_modules = find_sprite_blob(frame, world_pack, 3);
    const auto* common_diamonds = find_sprite_blob(frame, "cm.f", 2);
    const auto* enemy_death_effect = find_sprite_blob(frame, "cm.f", 3);
    const auto* common_effects = find_sprite_blob(frame, "cm.f", 7);
    const auto* checkpoint_marker = find_sprite_blob(frame, "cm.f", 6);
    const auto* exit_arrows = find_sprite_blob(frame, "cm.f", 0);
    const auto* door_segments = find_sprite_blob(frame, "cm.f", 1);
    const auto* red_chest = find_sprite_blob(frame, "gen2.f", 2);
    const auto* blue_chest = find_sprite_blob(frame, "gen3.f", 3);
    const auto* key_locks = find_sprite_blob(frame, "gen2.f", 8);
    const auto* tibet_ice_trap = find_sprite_blob(frame, "gen0.f", 8);
    const auto* angkor_boss_auxiliary = find_sprite_blob(frame, "gen1.f", 0);
    const auto* gen3_objects = find_sprite_blob(frame, "gen3.f", 0);
    const auto* ice_spikes = find_sprite_blob(frame, "gen3.f", 4);
    const auto* ice_web = find_sprite_blob(frame, "gen2.f", 3);
    const auto* flame_device = find_sprite_blob(frame, "gen0.f", 9);
    const auto* flame_jet = find_sprite_blob(frame, "gen1.f", 0);
    const auto* base14_object = find_sprite_blob(frame, "gen1.f", 2);
    const auto* retractable_spikes = find_sprite_blob(frame, "gen1.f", 1);
    const auto* big_sword_knight = find_sprite_blob(frame, "gen1.f", 3);
    const auto* wall_crawler = find_sprite_blob(frame, "gen1.f", 4);
    const auto* pressure_switch = find_sprite_blob(frame, "gen2.f", 9);
    const auto* color_barrier = find_sprite_blob(frame, "gen2.f", 4);
    const auto* color_switch = find_sprite_blob(frame, "gen3.f", 9);
    const auto* breakable_object = find_sprite_blob(frame, "gen0.f", 7);
    const auto* mine = find_sprite_blob(frame, "gen0.f", 3);
    // cGame.loadGenSprite(5) stores gen0.f entry 5 in field_320[58].
    // method_192() selects its two static compositions for base 8.
    const auto* static_bomb = find_sprite_blob(frame, "gen0.f", 5);
    const auto* water_marker = find_sprite_blob(frame, "gen0.f", 6);
    const auto* water_blob = find_sprite_blob(frame, "gen2.f", 6);
    // base 37 is a composite: gen2.f entry 5 is the state overlay loaded as
    // field_318[17] by loadGenSprite(25).
    const auto* base37_overlay = find_sprite_blob(frame, "gen2.f", 5);
    const auto* monkey = find_sprite_blob(frame, "gen3.f", 5);
    const auto* wasp = find_sprite_blob(frame, "gen3.f", 7);
    const auto* turtle = find_sprite_blob(frame, "gen4.f", 1);
    const auto* ice_laser_body = find_sprite_blob(frame, "gen3.f", 2);
    const auto* ice_beam_effect = find_sprite_blob(frame, "gen4.f", 0);
    const auto* frozen_player = find_sprite_blob(frame, "gen0.f", 0);
    const auto* frozen_diamond = find_sprite_blob(frame, "gen0.f", 1);
    const auto* frozen_monkey = find_sprite_blob(frame, "gen3.f", 6);
    const auto* frozen_wasp = find_sprite_blob(frame, "gen3.f", 8);
    const auto* frozen_creature = find_sprite_blob(
        frame,
        "gen1.f",
        frame.menu.world_index == 1 ? 8 : 6);
    const auto* frozen_turtle = find_sprite_blob(frame, "gen4.f", 2);
    const auto* creature = find_sprite_blob(
        frame,
        "gen1.f",
        frame.menu.world_index == 1 ? 7 : 5);
    const auto creature_palette = frame.menu.world_index == 2 ? 2u : 0u;
    const auto* gameplay_ui = find_sprite_blob(frame, "ui.f", 2);
    const auto* key_items = find_sprite_blob(frame, "gen0.f", 2);
    const auto* common_items = find_sprite_blob(frame, "cm.f", 4);
    const auto* tool_items = find_sprite_blob(frame, "gen1.f", 9);
    const auto* water_potion = find_sprite_blob(frame, "gen2.f", 7);
    const auto* compass_item = find_sprite_blob(frame, "gen3.f", 1);
    const auto* angkor_level5_flame = find_sprite_blob(frame, "mm0.f", 0);
    const auto* angkor_level5_pillar = find_sprite_blob(frame, "mm0.f", 1);
    const auto* angkor_level5_flash = find_sprite_blob(frame, "mm0.f", 2);
    const auto* angkor_boss = find_sprite_blob(frame, "b0.f", 0);
    const auto* angkor_boss_background = find_sprite_blob(frame, "b0.f", 1);
    const auto* secret_item_51 = find_sprite_blob(frame, "mmv.f", 2);
    const auto* secret_item_52 = find_sprite_blob(frame, "mmv.f", 1);
    const auto* secret_item_53 = find_sprite_blob(frame, "mmv.f", 3);
    const auto* player_blob = find_sprite_blob(frame, "o.f", 0);
    const auto* burnt_player_blob = find_sprite_blob(frame, "o.f", 1);
    const auto player_palette_for_blob = [&frame](
        const dr::SpriteBlob* blob) noexcept {
        if (blob == nullptr || blob->modules_by_palette.empty()) {
            return std::size_t{0};
        }
        const auto requested = static_cast<std::size_t>(
            dr::player_palette_for_max_health(frame.menu.player_max_health));
        return std::min(requested, blob->modules_by_palette.size() - 1);
    };
    const auto player_palette = player_palette_for_blob(player_blob);

    const dr::DecodedImage* floor = nullptr;
    if (climb_floor_modules != nullptr &&
        !climb_floor_modules->modules_by_palette.empty() &&
        !climb_floor_modules->modules_by_palette.front().empty()) {
        floor = &climb_floor_modules->modules_by_palette.front().front();
    }

    const auto animation_frame = [&frame](
        const dr::SpriteBlob* blob,
        std::size_t animation,
        std::size_t palette = 0u) {
        if (blob == nullptr || animation >= blob->animations.size() ||
            blob->animations[animation].frames.empty()) {
            return static_cast<const dr::RenderedSprite*>(nullptr);
        }
        const auto frame_index = timed_animation_frame(
            blob->animations[animation], frame.menu.visual_tick);
        return cached_animation_frame(blob, animation, frame_index, palette);
    };

    const auto draw_trigger_at = [&](dr::GameplayTriggerLayer wanted_layer,
                                     std::size_t index,
                                     int map_x,
                                     int map_y,
                                     int tile_x,
                                     int tile_y) {
        if (index >= level.trigger_tiles.size()) {
            return;
        }
        const auto trigger = level.trigger_tiles[index];
        const auto trigger_code = static_cast<std::uint8_t>(trigger & 0xff);
        if (dr::gameplay_trigger_layer(trigger) != wanted_layer) {
            return;
        }
                if (trigger_code == 4 && checkpoint_marker != nullptr &&
                    checkpoint_marker->compositions.size() >= 8) {
                    const auto checkpoint_order = static_cast<std::uint16_t>(
                        std::max(0, trigger >> 8));
                    if (checkpoint_order >= frame.menu.next_checkpoint_order) {
                        blit_anchored(
                            surface,
                            cached_composition(
                                checkpoint_marker,
                                static_cast<std::size_t>((frame.menu.visual_tick >> 1u) % 7u),
                                0),
                            tile_x,
                            tile_y);
                    }
                } else if (trigger_code == 6 && pressure_switch != nullptr &&
                           !pressure_switch->modules_by_palette.empty() &&
                           !pressure_switch->modules_by_palette.front().empty()) {
                    const auto& switch_image =
                        pressure_switch->modules_by_palette.front().front();
                    const auto object_progress = static_cast<std::uint8_t>(
                        index < frame.object_motions.size()
                            ? frame.object_motions[index].progress
                            : 0);
                    const auto base = level.base_tiles[index];
                    const bool supported_object =
                        base == 0 || base == 1 || base == 8 || base == 9 ||
                        base == 47 || base == 48;
                    int switch_bottom = tile_size;
                    if (supported_object) {
                        switch_bottom += dr::pressure_switch_press_offset(
                            object_progress);
                    } else if (frame.menu.player_x == map_x &&
                               frame.menu.player_y == map_y) {
                        switch_bottom += dr::pressure_switch_press_offset(
                            frame.menu.player_motion_ticks);
                    } else if (frame.menu.player_y == map_y &&
                               frame.menu.player_motion_ticks > 12 &&
                               ((frame.menu.player_x + 1 == map_x &&
                                 frame.menu.player_motion_direction == dr::MoveDirection::Left) ||
                                (frame.menu.player_x == map_x + 1 &&
                                 frame.menu.player_motion_direction == dr::MoveDirection::Right))) {
                        switch_bottom += dr::pressure_switch_release_offset(
                            frame.menu.player_motion_ticks);
                    }
                    surface.blit_clipped(
                        switch_image,
                        tile_x,
                        tile_y + switch_bottom - switch_image.height,
                        tile_x,
                        tile_y,
                        tile_size,
                        tile_size);
                } else if ((trigger_code == 8 || trigger_code == 9) &&
                    key_locks != nullptr && key_locks->compositions.size() >= 7) {
                    const auto state = trigger >> 8;
                    const auto composition = (state & 0x200) != 0
                        ? 1u + static_cast<std::size_t>((frame.menu.visual_tick >> 2u) % 6u)
                        : (state & 0x100) != 0 ? 1u : 0u;
                    const auto palette = trigger_code == 9 ? 0u : 1u;
                    blit_anchored(
                        surface,
                        cached_composition(key_locks, composition, palette),
                        tile_x,
                        tile_y);
                } else if (trigger_code == 7 && door_segments != nullptr) {
                    auto door_frame = static_cast<int>((trigger >> 8) & 0xf0) / 16 - 1;
                    door_frame = std::clamp(door_frame, 0, 2);
                    const auto palette = static_cast<std::size_t>(frame.menu.world_index);
                    if (door_frame < static_cast<int>(door_segments->compositions.size())) {
                        const auto above = index >= level.width
                            ? static_cast<std::uint8_t>(
                                level.trigger_tiles[index - level.width] & 0xff)
                            : 0xffu;
                        if (above != 8 && above != 9) {
                            blit_anchored(
                                surface,
                                cached_composition(
                                    door_segments,
                                    static_cast<std::size_t>(door_frame),
                                    palette),
                                tile_x,
                                tile_y);
                        }
                    }
                    const auto body_frame = door_frame + 3;
                    if (body_frame < static_cast<int>(door_segments->compositions.size())) {
                        blit_anchored(
                            surface,
                            cached_composition(
                                door_segments,
                                static_cast<std::size_t>(body_frame),
                                palette),
                            tile_x,
                            tile_y);
                    }
                } else if ((trigger_code == 15 || trigger_code == 16) &&
                           color_barrier != nullptr &&
                           color_barrier->compositions.size() >= 5) {
                    const auto barrier = dr::color_barrier_dynamic_frame(
                        0xffu,
                        trigger,
                        frame.menu.color_switch_progress);
                    if (barrier.composition >= 0) {
                        blit_anchored(
                            surface,
                            cached_composition(
                                color_barrier,
                                static_cast<std::size_t>(barrier.composition),
                                barrier.palette),
                            tile_x,
                            tile_y);
                    }
                } else if (trigger_code == 14 || trigger_code == 33) {
                    const auto* chest = trigger_code == 14 ? red_chest : blue_chest;
                    if (chest == nullptr || chest->animations.empty() ||
                        chest->animations.front().frames.empty()) {
                        return;
                    }
                    const auto& animation = chest->animations.front();
                    const auto encoded_frame = dr::chest_is_locked(trigger)
                        ? std::size_t{0}
                        : static_cast<std::size_t>(std::max(0, trigger >> 8));
                    const auto frame_index = std::min(
                        encoded_frame,
                        animation.frames.size() - 1);
                    blit_anchored(
                        surface,
                        cached_animation_frame(chest, 0, frame_index, 0),
                        tile_x,
                        tile_y);
                } else if ((trigger_code == 5 || trigger_code == 28) &&
                           exit_arrows != nullptr &&
                           !exit_arrows->modules_by_palette.empty() &&
                           exit_arrows->modules_by_palette.front().size() >= 2) {
                    surface.blit(
                        exit_arrows->modules_by_palette.front()[0],
                        tile_x,
                        tile_y);
                } else if (trigger_code == 34 || trigger_code == 37) {
                    blit_anchored(
                        surface,
                        animation_frame(ice_spikes, 2),
                        tile_x,
                        tile_y);
                    if (trigger_code == 37) {
                        blit_anchored(
                            surface,
                            animation_frame(ice_web, 1),
                            tile_x,
                            tile_y);
                    }
                } else if (trigger_code == 35) {
                    blit_anchored(
                        surface,
                        animation_frame(ice_web, 1),
                        tile_x,
                        tile_y);
                } else if (trigger_code >= 20 && trigger_code <= 25) {
                    const auto* trigger_animations = frame.menu.world_index == 0
                        ? find_sprite_blob(frame, "gen0.f", 4)
                        : frame.menu.world_index == 1
                            ? find_sprite_blob(frame, "gen2.f", 1)
                            : nullptr;
                    const auto animation_index = static_cast<std::size_t>(
                        trigger_code - 20u);
                    if (trigger_animations == nullptr ||
                        animation_index >= trigger_animations->animations.size() ||
                        trigger_animations->animations[animation_index].frames.empty()) {
                        return;
                    }
                    const auto& animation = trigger_animations->animations[animation_index];
                    const auto frame_index = static_cast<std::size_t>(
                        frame.menu.visual_tick / 4u) % animation.frames.size();
                    blit_anchored(
                        surface,
                        cached_animation_frame(
                            trigger_animations,
                            animation_index,
                            frame_index,
                            0),
                        tile_x,
                        tile_y);
                } else if (trigger_code == 31 && gen3_objects != nullptr) {
                    const auto animation_index = static_cast<std::size_t>(
                        std::max(0, trigger >> 8));
                    const auto* foreground = animation_frame(gen3_objects, animation_index);
                    blit_anchored(surface, foreground, tile_x, tile_y);
                } else if (trigger_code == 32 && diggable_terrain != nullptr &&
                           !diggable_terrain->animations.empty() &&
                           !diggable_terrain->animations.front().frames.empty()) {
                    const auto& animation = diggable_terrain->animations.front();
                    const auto frame_index = std::min<std::size_t>(
                        static_cast<std::size_t>(std::max(0, trigger >> 8) & 0xff),
                        animation.frames.size() - 1);
                    blit_anchored(
                        surface,
                        cached_animation_frame(diggable_terrain, 0, frame_index, 0),
                        tile_x,
                        tile_y);
                } else if (trigger_code == 36 && breakable_object != nullptr &&
                           !breakable_object->animations.empty() &&
                           !breakable_object->animations.front().frames.empty()) {
                    const auto& animation = breakable_object->animations.front();
                    const auto break_state = std::max(1, trigger >> 8);
                    const auto frame_index = std::min<std::size_t>(
                        static_cast<std::size_t>((break_state - 1) * 7 / 16),
                        animation.frames.size() - 1);
                    blit_anchored(
                        surface,
                        cached_animation_frame(breakable_object, 0, frame_index, 0),
                        tile_x,
                        tile_y);
                } else if (trigger_code >= 80) {
                    blit_anchored(
                        surface,
                        cached_composition(static_terrain, trigger_code - 80u, 0),
                        tile_x,
                        tile_y);
                }
    };

    const auto draw_trigger_layer = [&](dr::GameplayTriggerLayer wanted_layer) {
        for (int view_y = 0; view_y <= visible_rows; ++view_y) {
            for (int view_x = 0; view_x <= visible_columns; ++view_x) {
                const int map_x = camera_x + view_x;
                const int map_y = camera_y + view_y;
                if (map_x >= static_cast<int>(level.width) ||
                    map_y >= static_cast<int>(level.height)) {
                    continue;
                }
                const auto index = static_cast<std::size_t>(map_x) +
                    static_cast<std::size_t>(map_y) * level.width;
                draw_trigger_at(
                    wanted_layer,
                    index,
                    map_x,
                    map_y,
                    view_x * tile_size + camera_shift_x,
                    view_y * tile_size + camera_shift_y);
            }
        }
    };

    const auto draw_angkor_boss_openings = [&] {
        if (frame.menu.world_index != 0 ||
            frame.menu.archive_level_index != 8 ||
            angkor_boss_background == nullptr ||
            angkor_boss_background->compositions.size() <= 1) {
            return;
        }
        for (int lane = 0; lane < 3; ++lane) {
            const auto background_x =
                (10 + lane * (lane > 0 ? 3 : 2)) * tile_size - camera_pixel_x;
            if (background_x < board_width && background_x > -48 && camera_y > -80) {
                blit_anchored(
                    surface,
                    cached_composition(angkor_boss_background, 1, 0),
                    background_x,
                    216 - camera_pixel_y);
            }
        }
    };

    const auto draw_angkor_boss = [&] {
        if (!frame.menu.angkor_boss.active &&
            !frame.menu.angkor_boss.auxiliary_active) {
            return;
        }
        if (frame.menu.angkor_boss.active &&
            !frame.menu.angkor_boss.defeated &&
            angkor_boss != nullptr &&
            frame.menu.angkor_boss.animation < angkor_boss->animations.size()) {
            const auto animation_index = static_cast<std::size_t>(
                frame.menu.angkor_boss.animation);
            const auto& animation = angkor_boss->animations[animation_index];
            if (!animation.frames.empty()) {
                const auto frame_index = source_timed_animation_frame(
                    animation,
                    frame.menu.angkor_boss.animation_tick);
                const auto anchor_x = static_cast<int>(
                    frame.menu.angkor_boss.anchor_x) - camera_pixel_x;
                const auto anchor_y = static_cast<int>(
                    frame.menu.angkor_boss.anchor_y) - camera_pixel_y;
                // cGame.method_186() paints b0.f before the map tile pass.
                // PaintAFrame(..., flags=0) does not consume the animation
                // frame's x/y metadata. Those values are used by the Boss
                // state machine, not as a renderer offset.
                blit_anchored(
                    surface,
                    cached_animation_frame(
                        angkor_boss,
                        animation_index,
                        frame_index,
                        0),
                    anchor_x,
                    anchor_y);
            }
        }

        // cGame.field_323[4] is gen1.f entry 0. It is loaded by the same
        // special-resource bit as b0.f and is only painted during field_141.
        if (frame.menu.angkor_boss.auxiliary_active &&
            angkor_boss_auxiliary != nullptr &&
            frame.menu.angkor_boss.auxiliary_animation <
                angkor_boss_auxiliary->animations.size()) {
            const auto auxiliary_animation = static_cast<std::size_t>(
                frame.menu.angkor_boss.auxiliary_animation);
            const auto& auxiliary_anim =
                angkor_boss_auxiliary->animations[auxiliary_animation];
            if (!auxiliary_anim.frames.empty()) {
                const auto auxiliary_frame = source_timed_animation_frame(
                    auxiliary_anim,
                    frame.menu.angkor_boss.auxiliary_animation_tick);
                const auto lane_x = 10 + static_cast<int>(
                    frame.menu.angkor_boss.lane) *
                    (frame.menu.angkor_boss.lane > 0 ? 3 : 2);
                // The original PaintSprite path also passes flags=0, so the
                // animation frame metadata is not an extra screen offset.
                blit_anchored(
                    surface,
                    cached_animation_frame(
                        angkor_boss_auxiliary,
                        auxiliary_animation,
                        auxiliary_frame,
                        0),
                    (lane_x + 1) * tile_size - camera_pixel_x,
                    96 - camera_pixel_y);
            }
        }
    };
    const auto draw_water_marker = [&](std::size_t tile, int tile_x, int tile_y) {
        if (tile >= level.trigger_tiles.size() || water_marker == nullptr ||
            water_marker->modules_by_palette.empty() ||
            water_marker->modules_by_palette.front().empty()) {
            return;
        }
        if ((level.trigger_tiles[tile] & 0xff) == 27) {
            // cGame.method_150() draws field_318[21][0] directly. The
            // composition has origin (0,6), so anchored composition rendering
            // would move the source marker six pixels above the tile anchor.
            surface.blit(
                water_marker->modules_by_palette.front().front(),
                tile_x,
                tile_y);
        }
    };
    const auto draw_color_barrier_base = [&](std::size_t tile, int tile_x, int tile_y) {
        if (tile >= level.base_tiles.size() || tile >= level.trigger_tiles.size() ||
            color_barrier == nullptr || color_barrier->compositions.size() < 5) {
            return;
        }
        const auto barrier = dr::color_barrier_cached_frame(
            level.base_tiles[tile],
            level.trigger_tiles[tile],
            frame.menu.color_switch_progress);
        if (barrier.composition >= 0) {
            blit_anchored(
                surface,
                cached_composition(
                    color_barrier,
                    static_cast<std::size_t>(barrier.composition),
                    barrier.palette),
                tile_x,
                tile_y);
        }
    };
    const auto draw_checkpoint_base = [&](std::size_t tile, int tile_x, int tile_y) {
        if (tile >= level.trigger_tiles.size() || checkpoint_marker == nullptr ||
            checkpoint_marker->compositions.size() < 8 ||
            !dr::checkpoint_base_drawn_before_objects(level.trigger_tiles[tile])) {
            return;
        }
        blit_anchored(
            surface,
            cached_composition(checkpoint_marker, 7, 0),
            tile_x,
            tile_y);
    };
    for (int view_y = 0; view_y <= visible_rows; ++view_y) {
        for (int view_x = 0; view_x <= visible_columns; ++view_x) {
            const int map_x = camera_x + view_x;
            const int map_y = camera_y + view_y;
            if (map_x >= static_cast<int>(level.width) ||
                map_y >= static_cast<int>(level.height)) {
                continue;
            }
            const auto tile = static_cast<std::size_t>(map_x) +
                static_cast<std::size_t>(map_y) * level.width;
            const auto base = level.base_tiles[tile];
            const int tile_x = view_x * tile_size + camera_shift_x;
            const int tile_y = view_y * tile_size + camera_shift_y;
            const auto static_composition =
                dr::background_static_terrain_composition(base);
            if (static_composition >= 0) {
                blit_anchored(
                    surface,
                    cached_composition(
                        static_terrain,
                        static_cast<std::size_t>(static_composition),
                        0),
                    tile_x,
                    tile_y);
                draw_checkpoint_base(tile, tile_x, tile_y);
                draw_color_barrier_base(tile, tile_x, tile_y);
                draw_water_marker(tile, tile_x, tile_y);
                continue;
            }
            if (floor != nullptr) {
                surface.blit(*floor, tile_x, tile_y);
            } else {
                surface.fill(tile_x, tile_y, tile_size, tile_size, 0xFF16212Au);
            }
            draw_checkpoint_base(tile, tile_x, tile_y);
            draw_color_barrier_base(tile, tile_x, tile_y);
            draw_water_marker(tile, tile_x, tile_y);
        }
    }

    // The port's fallback floor is opaque, so composite method_186() after
    // that floor. Preserve the method's internal order: Boss body first,
    // then b0.f entry 1 openings. The gen3 foreground is selected later by
    // the third map layer's trigger code, not by the base tile value.
    draw_angkor_boss();
    draw_angkor_boss_openings();

    const auto draw_ice_beams = [&]() {
        const auto beam_endpoint_frame = [&]() -> std::size_t {
        if (ice_beam_effect == nullptr || ice_beam_effect->animations.size() <= 1 ||
            ice_beam_effect->animations[1].frames.empty()) {
            return 0;
        }
        return static_cast<std::size_t>((frame.menu.visual_tick >> 1u) %
            ice_beam_effect->animations[1].frames.size());
        }();
        for (const auto& beam : frame.ice_beams) {
        if (!beam.active() || beam.row_y >= static_cast<std::int16_t>(level.height)) {
            continue;
        }
        int start_x = static_cast<int>(beam.left_x) * tile_size - camera_pixel_x;
        int end_x = (static_cast<int>(beam.right_x) + 1) * tile_size - camera_pixel_x;
        int beam_offset_y = 0;
        bool left_has_emitter = false;
        bool right_has_emitter = false;
        const auto inspect_emitter = [&](int emitter_x, bool left_side) {
            if (emitter_x < 0 || emitter_x >= static_cast<int>(level.width)) {
                return;
            }
            const auto upper = static_cast<std::size_t>(emitter_x) +
                static_cast<std::size_t>(beam.row_y) * level.width;
            if (level.base_tiles[upper] != 48 ||
                (level.state_tiles[upper] & 8) == 0) {
                return;
            }
            if (left_side) {
                left_has_emitter = true;
                start_x -= tile_size / 2;
            } else {
                right_has_emitter = true;
                end_x += tile_size / 2;
            }
            if (beam.row_y + 1 >= static_cast<std::int16_t>(level.height)) {
                return;
            }
            const auto lower = upper + level.width;
            if ((level.state_tiles[lower] & 7) == 3 &&
                lower < frame.object_motions.size()) {
                beam_offset_y = -static_cast<int>(frame.object_motions[lower].progress);
            }
        };
        inspect_emitter(static_cast<int>(beam.left_x) - 1, true);
        inspect_emitter(static_cast<int>(beam.right_x) + 1, false);

        const int beam_y = static_cast<int>(beam.row_y) * tile_size -
            camera_pixel_y + 10 + beam_offset_y;
        surface.fill(start_x, beam_y, end_x - start_x + 1, 1, 0xFF1BC5FFu);
        surface.fill(start_x, beam_y + 2, end_x - start_x + 1, 1, 0xFF1BC5FFu);
        surface.fill(start_x, beam_y + 1, end_x - start_x + 1, 1, 0xFFD7F5FFu);
        if (!left_has_emitter) {
            blit_anchored(
                surface,
                cached_animation_frame(
                    ice_beam_effect, 1, beam_endpoint_frame, 0, 1),
                start_x,
                beam_y + 1);
        } else if (!right_has_emitter) {
            blit_anchored(
                surface,
                cached_animation_frame(
                    ice_beam_effect, 1, beam_endpoint_frame, 0),
                end_x,
                beam_y + 1);
        }
        }
    };

    for (int view_y = 0; view_y <= visible_rows; ++view_y) {
        for (int view_x = 0; view_x <= visible_columns; ++view_x) {
            const int map_x = camera_x + view_x;
            const int map_y = camera_y + view_y;
            if (map_x >= static_cast<int>(level.width) ||
                map_y >= static_cast<int>(level.height)) {
                continue;
            }
            const auto index = static_cast<std::size_t>(map_x) +
                static_cast<std::size_t>(map_y) * level.width;
            const auto base = level.base_tiles[index];
            const int tile_x = view_x * tile_size + camera_shift_x;
            const int tile_y = view_y * tile_size + camera_shift_y;
            draw_trigger_at(
                dr::GameplayTriggerLayer::BeforeObjects,
                index,
                map_x,
                map_y,
                tile_x,
                tile_y);
            int object_offset_x = 0;
            int object_offset_y = 0;
            int sprite_anchor_offset_x = 0;
            int sprite_anchor_offset_y = 0;
            if (index < frame.object_motions.size()) {
                const auto& motion = frame.object_motions[index];
                const auto offset = dr::falling_object_motion_offset(
                    base,
                    index < level.state_tiles.size()
                        ? level.state_tiles[index]
                        : 0,
                    motion.phase,
                    motion.progress,
                    frame.menu.visual_tick);
                object_offset_x = offset.x;
                object_offset_y = offset.y;
                // cGame selects the boulder animation from the movement
                // state; it does not rotate the static composition every
                // frame. Keep the tile angle stable during vertical falls.
            }
            if (level.environment_tiles.size() == level.tile_count()) {
                const bool has_below = map_y + 1 < static_cast<int>(level.height);
                const auto below = has_below
                    ? index + level.width
                    : index;
                object_offset_y += dr::object_water_bob_offset(
                    base,
                    static_cast<std::uint16_t>(map_x),
                    frame.menu.visual_tick,
                    level.environment_tiles[index] != 0,
                    has_below && level.environment_tiles[below] != 0,
                    has_below ? level.base_tiles[below] : 0xffu);
            }

            const dr::RenderedSprite* sprite = nullptr;
            const auto trigger = index < level.trigger_tiles.size()
                ? level.trigger_tiles[index]
                : -1;
            if (dr::chest_hides_special_reward(base, trigger)) {
                // cGame.method_196() hides only base 2 while this chest is
                // still opening. Other chest contents remain on the object pass.
            } else if (base == 0) {
                // Static f120a terrain was already drawn by the cached
                // background pass, before dynamic objects reach this pass.
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto composition = static_cast<std::size_t>((state & 0x38) >> 3);
                sprite = cached_composition(world_objects, composition, 0);
            } else if (base == 1 || base == 2) {
                const auto frame_index = static_cast<std::size_t>((frame.menu.visual_tick & 63u) >> 1);
                const auto composition = frame_index < 4 ? frame_index : 0;
                sprite = cached_composition(common_diamonds, composition, base == 1 ? 0 : 1);
            } else if (base == 8 && static_bomb != nullptr &&
                       static_bomb->compositions.size() >= 2) {
                // cGame.method_192(): field_217=(frameCounter >> 1) & 1;
                // gen0.f[5] has no AFrame table, only the two PaintFrame
                // compositions selected by that counter.
                sprite = cached_composition(
                    static_bomb,
                    static_cast<std::size_t>((frame.menu.visual_tick >> 1u) & 1u),
                    0);
            } else if (base == 14 && base14_object != nullptr &&
                       !base14_object->modules_by_palette.empty()) {
                const auto& modules = base14_object->modules_by_palette.front();
                if (modules.size() >= 13 && index < frame.object_motions.size()) {
                    const auto state = index < level.state_tiles.size()
                        ? level.state_tiles[index]
                        : 0;
                    const auto direction = static_cast<std::uint8_t>(state & 7);
                    const auto progress = std::min<int>(
                        24,
                        static_cast<int>(frame.object_motions[index].progress));
                    constexpr int direction_x[5]{0, 0, -1, 0, 1};
                    constexpr int direction_y[5]{0, 1, 0, -1, 0};
                    const auto safe_direction = direction <= 4 ? direction : 0u;
                    const auto offset_x = progress * direction_x[safe_direction];
                    const auto offset_y = progress * direction_y[safe_direction];
                    const auto animation_tick = frame.menu.visual_tick >> 1u;

                    // i.ah()/cGame.method_201() draws the selected 24x24
                    // module at the tile origin, then adds the centered
                    // trailing blade module for the non-vertical poses.
                    const auto primary = (state & 8) == 0
                        ? static_cast<std::size_t>(animation_tick % 3u)
                        : static_cast<std::size_t>(2u - animation_tick % 3u);
                    surface.blit(
                        modules[primary],
                        tile_x + offset_x,
                        tile_y + offset_y);
                    if (safe_direction != 3) {
                        const auto blade_tick = static_cast<int>(animation_tick % 5u);
                        const auto blade = (state & 8) == 0
                            ? static_cast<std::size_t>(blade_tick + 3)
                            : static_cast<std::size_t>(blade_tick + 8);
                        const auto blade_x = (state & 8) == 0
                            ? tile_x + offset_x - (blade_tick << 2)
                            : tile_x + 12 + offset_x + blade_tick * 3;
                        const auto blade_y = tile_y + offset_y + 24;
                        const auto& image = modules[blade];
                        surface.blit(
                            image,
                            blade_x - image.width / 2,
                            blade_y - image.height / 2);
                    }
                }
            } else if (base == 10) {
                sprite = cached_composition(diggable_terrain, 0, 0);
            } else if (base == 11 && wall_crawler != nullptr &&
                       !wall_crawler->modules_by_palette.empty() &&
                       index < level.state_tiles.size() &&
                       index < frame.object_motions.size()) {
                const auto state = level.state_tiles[index];
                const auto destruction_frame = static_cast<std::size_t>(
                    (state & 0xf00) >> 8);
                const auto module_index = destruction_frame == 0
                    ? static_cast<std::size_t>((frame.menu.visual_tick >> 1u) % 3u)
                    : destruction_frame + 2u;
                const auto& modules = wall_crawler->modules_by_palette.front();
                if (destruction_frame < 4 && module_index < modules.size()) {
                    const auto direction = static_cast<std::uint8_t>(state & 7);
                    const auto progress = static_cast<int>(
                        frame.object_motions[index].progress);
                    switch (direction) {
                    case 1: object_offset_y += progress; break;
                    case 2: object_offset_x -= progress; break;
                    case 3: object_offset_y -= progress; break;
                    case 4: object_offset_x += progress; break;
                    default: break;
                    }
                    object_offset_x += 2;
                    object_offset_y += 2;
                    const bool reversed = (state & 16) != 0;
                    switch (direction) {
                    case 1: object_offset_x += reversed ? -4 : 4; break;
                    case 2: object_offset_y += reversed ? -4 : 4; break;
                    case 3: object_offset_x += reversed ? 4 : -4; break;
                    case 4: object_offset_y += reversed ? 4 : -4; break;
                    default: break;
                    }
                    surface.blit(
                        modules[module_index],
                        tile_x + object_offset_x,
                        tile_y + object_offset_y);
                }
            } else if (base == 16) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto below_is_knight_part = map_y + 1 < static_cast<int>(level.height) &&
                    level.base_tiles[
                        static_cast<std::size_t>(map_x) +
                        static_cast<std::size_t>(map_y + 1) * level.width] == 16;
                if (!below_is_knight_part && big_sword_knight != nullptr &&
                    !big_sword_knight->animations.empty()) {
                    auto animation_index = (state & 7) == 4 ? 1u : 0u;
                    if (animation_index >= big_sword_knight->animations.size()) {
                        animation_index = 0;
                    }
                    const auto& animation = big_sword_knight->animations[animation_index];
                    if (animation.frames.empty()) {
                        continue;
                    }
                    const auto progress = index < frame.object_motions.size()
                        ? frame.object_motions[index].progress
                        : 0u;
                    const auto animation_tick = static_cast<std::uint64_t>(
                        progress == 0
                            ? 0u
                            : std::min<unsigned int>(36u, 36u - progress));
                    const auto frame_index = source_timed_animation_frame(
                        animation, animation_tick);
                    const auto& mapping = animation.frames[frame_index];
                    sprite_anchor_offset_x = mapping.x;
                    sprite_anchor_offset_y = mapping.y;
                    sprite = cached_animation_frame(
                        big_sword_knight, animation_index, frame_index, 0);
                }
            } else if (base == 18 && color_switch != nullptr &&
                       !color_switch->animations.empty() &&
                       color_switch->animations.front().frames.size() >= 4) {
                const auto switch_frame = frame.menu.color_switch_progress == 0 ? 0u :
                    frame.menu.color_switch_progress == 9 ? 2u :
                    frame.menu.color_switch_direction < 0 ? 1u : 3u;
                sprite = cached_animation_frame(color_switch, 0, switch_frame, 0);
            } else if (base == 37) {
                // cGame.method_151(): base 37 paints field_320[27] animation
                // 2 frame 0, then method_157() paints field_320[30]
                // animation 1, and finally the state-dependent field_318[17]
                // module. Keep each layer explicit because one tile owns all
                // three images.
                if (ice_spikes != nullptr && ice_spikes->animations.size() > 2 &&
                    !ice_spikes->animations[2].frames.empty()) {
                    blit_anchored(
                        surface,
                        cached_animation_frame(ice_spikes, 2, 0, 0),
                        tile_x,
                        tile_y);
                }
                if (ice_web != nullptr && ice_web->animations.size() > 1 &&
                    !ice_web->animations[1].frames.empty()) {
                    const auto& animation = ice_web->animations[1];
                    const auto frame_index = source_timed_animation_frame(
                        animation,
                        frame.menu.visual_tick);
                    blit_anchored(
                        surface,
                        cached_animation_frame(ice_web, 1, frame_index, 0),
                        tile_x,
                        tile_y);
                }
                if (base37_overlay != nullptr &&
                    !base37_overlay->modules_by_palette.empty()) {
                    const auto& modules = base37_overlay->modules_by_palette.front();
                    if (!modules.empty()) {
                        const auto state = index < level.state_tiles.size()
                            ? level.state_tiles[index]
                            : 0;
                        const auto encoded_frame = std::max(0, state - 1) * 3 / 8;
                        const auto module_index = std::min<std::size_t>(
                            static_cast<std::size_t>(encoded_frame),
                            modules.size() - 1);
                        surface.blit(modules[module_index], tile_x, tile_y);
                    }
                }
            } else if ((base == 34 || base == 35) && color_barrier != nullptr &&
                       color_barrier->compositions.size() >= 5) {
                const auto barrier = dr::color_barrier_dynamic_frame(
                    base,
                    -1,
                    frame.menu.color_switch_progress);
                if (barrier.composition >= 0) {
                    sprite = cached_composition(
                        color_barrier,
                        static_cast<std::size_t>(barrier.composition),
                        barrier.palette);
                }
            } else if (base == 28 && retractable_spikes != nullptr &&
                       retractable_spikes->compositions.size() >= 4) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto spike = dr::retractable_spike_state(
                    frame.menu.gameplay_tick, state);
                const int extension = spike.extension_pixels;
                const int direction = spike.direction_y;
                const int first_composition = direction > 0 ? 0 : 3;
                const int segment_count = spike.occupied_tiles;
                for (int segment = 0; segment < segment_count; ++segment) {
                    const auto composition = first_composition + segment * direction;
                    if (composition < 0 ||
                        composition >= static_cast<int>(retractable_spikes->compositions.size())) {
                        continue;
                    }
                    blit_anchored(
                        surface,
                        cached_composition(
                            retractable_spikes,
                            static_cast<std::size_t>(composition),
                            0),
                        tile_x + 3,
                        tile_y + direction * (extension - segment * tile_size));
                }
                const int terrain_y = map_y + (direction > 0 ? -1 : 1);
                if (static_terrain != nullptr && terrain_y >= 0 &&
                    terrain_y < static_cast<int>(level.height)) {
                    const auto terrain_tile = static_cast<std::size_t>(map_x) +
                        static_cast<std::size_t>(terrain_y) * level.width;
                    const auto terrain_composition =
                        dr::background_static_terrain_composition(
                            level.base_tiles[terrain_tile]);
                    if (terrain_composition >= 0) {
                        blit_anchored(
                            surface,
                            cached_composition(
                                static_terrain,
                                static_cast<std::size_t>(terrain_composition),
                                0),
                            tile_x,
                            tile_y + (direction > 0 ? -tile_size : tile_size));
                    }
                }
            } else if (base == 21 && wasp != nullptr &&
                       index < level.state_tiles.size() &&
                       index < frame.object_motions.size()) {
                const auto state = level.state_tiles[index];
                const auto direction = static_cast<std::uint8_t>(state & 7);
                const auto progress = frame.object_motions[index].progress;
                if ((state & 8) != 0) {
                    const auto animation_index = direction == 2 ? 13u :
                        direction == 4 ? 12u : 14u;
                    if (animation_index < wasp->animations.size() &&
                        !wasp->animations[animation_index].frames.empty()) {
                        const auto& animation = wasp->animations[animation_index];
                        const auto frame_index = source_timed_animation_frame(
                            animation, progress);
                        const auto& mapping = animation.frames[frame_index];
                        sprite_anchor_offset_x = mapping.x;
                        sprite_anchor_offset_y = mapping.y;
                        sprite = cached_animation_frame(
                            wasp, animation_index, frame_index, 0);
                    }
                } else {
                    const auto composition = direction == 1 ? 2u :
                        direction == 2 ? 1u : 0u;
                    sprite = cached_composition(wasp, composition, 0);
                    switch (direction) {
                    case 1: object_offset_y = progress; break;
                    case 2: object_offset_x = -progress; break;
                    case 3: object_offset_y = -progress; break;
                    case 4: object_offset_x = progress; break;
                    default: break;
                    }
                }
            } else if (base == 30 && breakable_object != nullptr &&
                       !breakable_object->animations.empty() &&
                       index < level.state_tiles.size()) {
                const auto& animation = breakable_object->animations.front();
                const auto break_state = std::max(0, level.state_tiles[index]);
                const auto frame_index = std::min<std::size_t>(
                    static_cast<std::size_t>(std::max(0, break_state - 1) * 7 / 16),
                    animation.frames.size() - 1);
                sprite = cached_animation_frame(breakable_object, 0, frame_index, 0);
            } else if (base == 47 && ice_web != nullptr &&
                       !ice_web->animations.empty() &&
                       !ice_web->animations.front().frames.empty()) {
                // cGame draws field_320[30] animation 0 for the dynamic
                // base-47 object; animation 1 belongs to trigger 35.
                const auto& animation = ice_web->animations.front();
                const auto frame_index = source_timed_animation_frame(
                    animation, frame.menu.visual_tick);
                const auto& mapping = animation.frames[frame_index];
                sprite_anchor_offset_x = mapping.x;
                sprite_anchor_offset_y = mapping.y;
                sprite = cached_animation_frame(ice_web, 0, frame_index, 0);
            } else if (base == 46 && wasp != nullptr &&
                       index < level.state_tiles.size()) {
                const auto state = level.state_tiles[index];
                auto animation_index = static_cast<std::size_t>(state & 0x1f);
                if (animation_index >= wasp->animations.size()) {
                    animation_index = 0;
                }
                if (!wasp->animations[animation_index].frames.empty()) {
                    const auto animation_tick = static_cast<std::uint64_t>(
                        (state & 8160) >> 5);
                    const auto& animation = wasp->animations[animation_index];
                    const auto frame_index = animation_index == 8 || animation_index == 9
                        ? 0u
                        : source_timed_animation_frame(animation, animation_tick);
                    const auto& mapping = animation.frames[frame_index];
                    sprite_anchor_offset_x = mapping.x;
                    sprite_anchor_offset_y = animation_index == 8 || animation_index == 9
                        ? -static_cast<int>(frame.object_motions[index].progress)
                        : mapping.y;
                    sprite = cached_animation_frame(
                        wasp, animation_index, frame_index, 0);
                }
            } else if (base == 48 && ice_laser_body != nullptr &&
                       index < level.state_tiles.size()) {
                const auto state = level.state_tiles[index];
                if ((state & 8) == 0) {
                    const auto direction = state & 7;
                    const bool faces_right = (state & 16) == 0;
                    const auto turning = (faces_right && direction == 4) ||
                        (!faces_right && direction == 2);
                    const auto composition = turning ? 2u : faces_right ? 1u : 0u;
                    sprite = cached_composition(ice_laser_body, composition, 0);
                }
            } else if (base == 9 && index < level.state_tiles.size()) {
                const auto appearance = static_cast<std::uint8_t>(
                    (static_cast<std::uint32_t>(level.state_tiles[index]) >> 22u) &
                    0x3fu);
                const dr::SpriteBlob* frozen_blob = nullptr;
                switch (appearance) {
                case 33: frozen_blob = frozen_player; break;
                case 34: frozen_blob = frozen_diamond; break;
                case 35: frozen_blob = frozen_monkey; break;
                case 36: frozen_blob = frozen_wasp; break;
                case 37: frozen_blob = frozen_creature; break;
                case 39: frozen_blob = frozen_turtle; break;
                default: break;
                }
                sprite = cached_composition(frozen_blob, 0, 0);
                if (appearance == 33) {
                    object_offset_x += frame.menu.freeze_offset_x;
                    object_offset_y += frame.menu.freeze_offset_y;
                }
            } else if (base == 45 && monkey != nullptr &&
                       index < level.state_tiles.size()) {
                const auto state = level.state_tiles[index];
                auto animation_index = static_cast<std::size_t>(state & 0xf);
                if (animation_index >= monkey->animations.size()) {
                    animation_index = 0;
                }
                if (!monkey->animations[animation_index].frames.empty()) {
                    const auto& animation = monkey->animations[animation_index];
                    const auto animation_tick = static_cast<std::uint64_t>(
                        (state & 0x1fe000) >> 13);
                    const auto frame_index = source_timed_animation_frame(
                        animation, animation_tick);
                    const auto& mapping = animation.frames[frame_index];
                    const auto motion_progress = index < frame.object_motions.size()
                        ? static_cast<std::uint8_t>(frame.object_motions[index].progress)
                        : static_cast<std::uint8_t>(0);
                    const auto offset = dr::monkey_sprite_offset(
                        state,
                        trigger,
                        motion_progress,
                        mapping.x,
                        mapping.y);
                    // method_203() owns the complete base-45 offset. Do not
                    // retain the generic WindUp offset calculated above.
                    object_offset_x = 0;
                    object_offset_y = 0;
                    sprite_anchor_offset_x = offset.x;
                    sprite_anchor_offset_y = offset.y;
                    sprite = cached_animation_frame(
                        monkey, animation_index, frame_index, 0);
                }
            } else if (base == 49 && turtle != nullptr &&
                       index < level.state_tiles.size() &&
                       index < frame.object_motions.size()) {
                const auto state = level.state_tiles[index];
                const auto direction = static_cast<std::uint8_t>(state & 7);
                const auto stored_direction = static_cast<std::uint8_t>(
                    (state & 0x7000) >> 12);
                const auto empty_at = [&](int x, int y) {
                    return x >= 0 && y >= 0 && x < level.width && y < level.height &&
                        level.base_tiles[static_cast<std::size_t>(x) +
                            static_cast<std::size_t>(y) * level.width] == 0xff;
                };
                const bool horizontal_clear =
                    (stored_direction != 2 && stored_direction != 4 &&
                     direction != 2 && direction != 4) ||
                    empty_at(map_x - 1, map_y) || empty_at(map_x + 1, map_y);
                const bool vertical_clear =
                    (stored_direction != 1 && stored_direction != 3 &&
                     direction != 1 && direction != 3) ||
                    empty_at(map_x, map_y - 1) || empty_at(map_x, map_y + 1);
                auto animation_index = static_cast<std::size_t>(0);
                auto frame_index = static_cast<std::size_t>(0);
                if (horizontal_clear && vertical_clear) {
                    animation_index = direction == 1 || direction == 3
                        ? static_cast<std::size_t>(direction - 1)
                        : 0u;
                    if (animation_index >= turtle->animations.size()) {
                        animation_index = 0;
                    }
                    if (!turtle->animations[animation_index].frames.empty()) {
                        frame_index = static_cast<std::size_t>(
                            (frame.menu.visual_tick >> 1u) %
                            turtle->animations[animation_index].frames.size());
                    }
                } else {
                    animation_index = turtle->animations.size() > 1 ? 1u : 0u;
                }
                if (animation_index < turtle->animations.size() &&
                    !turtle->animations[animation_index].frames.empty()) {
                    const auto& mapping =
                        turtle->animations[animation_index].frames[frame_index];
                    sprite_anchor_offset_x = mapping.x;
                    sprite_anchor_offset_y = mapping.y;
                    sprite = cached_animation_frame(
                        turtle, animation_index, frame_index, 0);
                    const auto progress = static_cast<int>(
                        frame.object_motions[index].progress);
                    switch (direction) {
                    case 1: object_offset_y += progress; break;
                    case 2: object_offset_x -= progress; break;
                    case 3: object_offset_y -= progress; break;
                    case 4: object_offset_x += progress; break;
                    default: break;
                    }
                }
            } else if ((base == 19 || base == 43) && creature != nullptr) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto direction = static_cast<int>(state & 7);
                int animation_index = 0;
                if (frame.menu.world_index == 1) {
                    // Bavaria's 19/43 creatures only use idle and walking cycles 0/2.
                    animation_index = (state & 0xF8) != 0 ? 2 : 0;
                } else {
                    animation_index = (state & 0xF8) != 0 ? 4 : direction - 1;
                    if (animation_index < 0) {
                        animation_index = static_cast<int>((state & 0x7000) >> 12) - 1;
                    }
                }
                if (animation_index < 0) {
                    animation_index = 0;
                }
                auto animation = static_cast<std::size_t>(animation_index);
                if (animation >= creature->animations.size()) {
                    animation = 0;
                }
                if (!creature->animations[animation].frames.empty()) {
                    const auto frame_divisor = frame.menu.world_index == 1 ? 1u : 2u;
                    const auto frame_index = static_cast<std::size_t>(
                        (frame.menu.visual_tick / frame_divisor) %
                        creature->animations[animation].frames.size());
                    const auto& mapping = creature->animations[animation].frames[frame_index];
                    sprite_anchor_offset_x = mapping.x;
                    sprite_anchor_offset_y = mapping.y;
                    sprite = cached_animation_frame(
                        creature,
                        animation,
                        frame_index,
                        base == 43 ? 1u : creature_palette);
                    if (index < frame.object_motions.size()) {
                        const auto& motion = frame.object_motions[index];
                        // Hook pulls already use the generic motion offset.
                        if (motion.phase != dr::ObjectMotionPhase::PulledLeft &&
                            motion.phase != dr::ObjectMotionPhase::PulledRight) {
                            const auto progress = static_cast<int>(motion.progress);
                            switch (direction) {
                            case 1: object_offset_y += progress; break;
                            case 2: object_offset_x -= progress; break;
                            case 3: object_offset_y -= progress; break;
                            case 4: object_offset_x += progress; break;
                            default: break;
                            }
                        }
                    }
                }
            } else if (base == 22 || base == 23) {
                if (flame_jet != nullptr && !flame_jet->animations.empty() &&
                    !flame_jet->animations.front().frames.empty()) {
                    const auto& animation = flame_jet->animations.front();
                    const auto flame = dr::angkor_flame_state(frame.menu.gameplay_tick);
                    const auto frame_index = std::min<std::size_t>(
                        flame.animation_frame,
                        animation.frames.size() - 1);
                    const auto& mapping = animation.frames[frame_index];
                    const auto transform = static_cast<std::uint8_t>(base == 23 ? 1 : 0);
                    sprite = cached_animation_frame(flame_jet, 0, frame_index, 0, transform);
                    const int mapping_x = (transform & 1u) != 0 ? -mapping.x : mapping.x;
                    const int mapping_y = (transform & 2u) != 0 ? -mapping.y : mapping.y;
                    blit_anchored(
                        surface,
                        sprite,
                        tile_x + (base == 22 ? tile_size : 0) + mapping_x,
                        tile_y + mapping_y);
                    sprite = cached_composition(
                        flame_device,
                        base == 23 ? 0u : 1u,
                        0);
                }
            } else if (frame.menu.world_index == 0 &&
                       frame.menu.archive_level_index == 8 &&
                       base == 50) {
                // base 50 is the port's transient Boss shaft marker. It has
                // no corresponding ordinary cGame tile sprite.
            } else if (base == 32) {
                const auto state = index < level.state_tiles.size()
                    ? level.state_tiles[index]
                    : 0;
                const bool faces_right = (state & 1) != 0;
                const auto progress = index < frame.object_motions.size()
                    ? static_cast<float>(frame.object_motions[index].progress)
                    : 0.0f;
                const int progress_pixels = static_cast<int>(std::lround(progress));
                const int line_start = faces_right ? tile_x : tile_x + tile_size;
                const int line_end = faces_right
                    ? tile_x + tile_size - progress_pixels
                    : tile_x + progress_pixels;
                surface.fill(
                    std::min(line_start, line_end),
                    tile_y + 12,
                    std::abs(line_end - line_start) + 1,
                    1,
                    0xFFD3D7E7u);
                if (progress_pixels > 0 && player_blob != nullptr &&
                    !player_blob->modules_by_palette.empty()) {
                    const auto module = faces_right ? 0u : 1u;
                    const auto& modules =
                        player_blob->modules_by_palette[player_palette];
                    if (module < modules.size()) {
                        surface.blit(modules[module], line_end, tile_y + 10);
                    }
                }
            } else if (base == 36 && tibet_ice_trap != nullptr &&
                       !tibet_ice_trap->animations.empty()) {
                const auto state = index < level.state_tiles.size()
                    ? level.state_tiles[index]
                    : 0;
                const auto animation_index = state == 1 ? 1u : 0u;
                if (animation_index < tibet_ice_trap->animations.size() &&
                    !tibet_ice_trap->animations[animation_index].frames.empty()) {
                    const auto frame_index = static_cast<std::size_t>(
                        (frame.menu.gameplay_tick >> 1u) %
                        tibet_ice_trap->animations[animation_index].frames.size());
                    sprite = cached_animation_frame(
                        tibet_ice_trap, animation_index, frame_index, 0);
                }
            } else if (base == 44 && ice_spikes != nullptr &&
                       index < level.state_tiles.size() &&
                       index < frame.object_motions.size()) {
                const auto phase = static_cast<std::size_t>(
                    (level.state_tiles[index] & 0x38) >> 3);
                if (phase < ice_spikes->animations.size() &&
                    !ice_spikes->animations[phase].frames.empty()) {
                    const auto& animation = ice_spikes->animations[phase];
                    const auto progress = frame.object_motions[index].progress;
                    const auto frame_index = phase == 1
                        ? static_cast<std::size_t>(progress >> 1u) % animation.frames.size()
                        : phase == 3
                            ? 0u
                            : std::min<std::size_t>(progress, animation.frames.size() - 1);
                    sprite = cached_animation_frame(
                        ice_spikes, phase, frame_index, 0);
                }
            }

            if (sprite != nullptr) {
                blit_anchored(
                    surface,
                    sprite,
                    tile_x + object_offset_x + sprite_anchor_offset_x,
                    tile_y + object_offset_y + sprite_anchor_offset_y);
            }

        }
    }

    if (frame.menu.angkor_level5_active && angkor_level5_flame != nullptr &&
        angkor_level5_pillar != nullptr) {
        const auto& level5 = frame.menu;
        const auto draw_pillar = [&](int world_x, std::uint8_t transform) {
            const auto animation = std::min<std::size_t>(
                level5.angkor_level5_pillar_animation, 2u);
            if (animation >= angkor_level5_pillar->animations.size() ||
                angkor_level5_pillar->animations[animation].frames.empty()) {
                return;
            }
            const auto& source_animation = angkor_level5_pillar->animations[animation];
            const auto frame_index = animation == 1
                ? source_timed_animation_frame(
                      source_animation,
                      level5.angkor_level5_pillar_animation_tick)
                : timed_animation_frame(source_animation, frame.menu.visual_tick);
            const auto& mapping = source_animation.frames[frame_index];
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_pillar,
                    animation,
                    frame_index,
                    0,
                    transform),
                world_x - camera_pixel_x + mapping.x,
                42 * tile_size - camera_pixel_y + mapping.y);
        };

        // cGame.method_187() draws the two mirrored pillars at world x=10 and
        // x=14, anchored to y=42, only while the camera is in their corridor.
        if (camera_pixel_y + 0 < 1008 && camera_pixel_y + 0 > 592) {
            draw_pillar(10 * tile_size, 0);
            draw_pillar(14 * tile_size, 1);
        }

        if (level5.angkor_level5_flash_ticks > 10 &&
            angkor_level5_flash != nullptr &&
            !angkor_level5_flash->modules_by_palette.empty() &&
            angkor_level5_flash->modules_by_palette.front().size() >= 2) {
            const auto& flash_modules = angkor_level5_flash->modules_by_palette.front();
            for (int source_index = 3; source_index < 13; source_index += 2) {
                const auto divisor = 10 * (2 * source_index / 5 + 1);
                const auto particle_x =
                    ((divisor + static_cast<int>(frame.menu.visual_tick / divisor)) *
                     source_index) % std::max(1, board_width);
                const auto particle_y =
                    (board_height / divisor * static_cast<int>(frame.menu.visual_tick)) %
                    std::max(1, board_height);
                surface.blit(
                    flash_modules[static_cast<std::size_t>(source_index & 1)],
                    particle_x,
                    particle_y);
            }
        }

        const auto line_world_y = static_cast<int>(level.height) * tile_size -
            static_cast<int>(level5.angkor_level5_fire_line);
        if (level5.angkor_level5_fire_animation == 0 &&
            level5.angkor_level5_fire_line > 816 &&
            angkor_level5_flame->animations.size() > 1 &&
            !angkor_level5_flame->animations[1].frames.empty()) {
            const auto wall_y = line_world_y - camera_pixel_y + 20;
            for (int y = wall_y; y < board_height; y += tile_size) {
                for (int x = -tile_size; x < board_width; x += tile_size) {
                    const auto frame_index = static_cast<std::size_t>(
                        ((frame.menu.visual_tick >> 1u) +
                         static_cast<std::uint64_t>(x / tile_size) +
                         static_cast<std::uint64_t>(y / tile_size)) & 1u);
                    blit_anchored(
                        surface,
                        cached_animation_frame(
                            angkor_level5_flame, 1, frame_index, 0),
                        x,
                        y);
                }
            }
        }

        if (level5.angkor_level5_pillar_animation == 2 &&
            angkor_level5_flame->animations.size() > 2 &&
            !angkor_level5_flame->animations[2].frames.empty()) {
            const auto& center_animation = angkor_level5_flame->animations[2];
            const auto frame_index = timed_animation_frame(
                center_animation,
                frame.menu.visual_tick);
            const auto& mapping = center_animation.frames[frame_index];
            const auto center_x = 12 * tile_size - camera_pixel_x;
            const auto center_y = line_world_y - camera_pixel_y;
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_flame,
                    2,
                    frame_index,
                    0),
                center_x + mapping.x,
                center_y + mapping.y);
            blit_anchored(
                surface,
                cached_animation_frame(
                    angkor_level5_flame,
                    2,
                    frame_index,
                    0,
                    1),
                center_x + mapping.x,
                center_y + mapping.y);

            const auto pulse = static_cast<int>((frame.menu.visual_tick << 3u) % 160u);
            const auto red_amount = (frame.menu.visual_tick / 160u) % 2u == 0
                ? 160 - pulse
                : pulse;
            surface.blend_fill(
                0,
                0,
                board_width,
                board_height,
                0xFFFF0000u,
                static_cast<std::uint8_t>(std::clamp(red_amount / 3, 0, 80)));
        }
    }

    const auto draw_gameplay_effects = [&]() {
        for (const auto& effect : frame.gameplay_effects) {
        const auto effect_x = static_cast<int>(effect.x) * tile_size - camera_pixel_x;
        const auto effect_y = static_cast<int>(effect.y) * tile_size - camera_pixel_y;
        const dr::SpriteBlob* blob = nullptr;
        std::size_t animation_index = 0;
        switch (effect.kind) {
        case dr::GameplayEffectKind::Common:
            blob = common_effects;
            animation_index = effect.animation;
            break;
        case dr::GameplayEffectKind::TerrainBreak:
            blob = diggable_terrain;
            break;
        case dr::GameplayEffectKind::EnemyDeath:
            blob = enemy_death_effect;
            break;
        case dr::GameplayEffectKind::ToolImpact:
            blob = ice_beam_effect;
            break;
        }
        if (blob == nullptr || animation_index >= blob->animations.size() ||
            blob->animations[animation_index].frames.empty()) {
            continue;
        }
        const auto& animation = blob->animations[animation_index];
        const auto source_tick = effect.kind == dr::GameplayEffectKind::EnemyDeath
            ? static_cast<std::size_t>(effect.age >> 1u)
            : static_cast<std::size_t>(effect.age);
        const auto effect_frame = effect.kind == dr::GameplayEffectKind::ToolImpact
            ? timed_animation_frame(animation, source_tick)
            : std::min<std::size_t>(source_tick, animation.frames.size() - 1);
        const auto& mapping = animation.frames[effect_frame];
        blit_anchored(
            surface,
            cached_animation_frame(blob, animation_index, effect_frame, 0),
            effect_x + mapping.x,
            effect_y + mapping.y);
        }
    };

    const bool player_visible = frame.menu.player_invulnerability_ticks == 0 ||
        ((frame.menu.visual_tick >> 1u) & 1u) == 0;
    const bool player_burning = frame.menu.player_burn_ticks > 0 &&
        burnt_player_blob != nullptr && !burnt_player_blob->animations.empty();
    const auto* active_player_blob = player_burning ? burnt_player_blob : player_blob;
    if (!frame.menu.player_frozen && player_visible && active_player_blob != nullptr &&
        !active_player_blob->animations.empty()) {
        const auto requested_animation = frame.menu.player_animation;
        const auto animation_index = player_burning ? 0u : std::min<std::size_t>(
            requested_animation,
            active_player_blob->animations.size() - 1);
        const auto& animation = active_player_blob->animations[animation_index];
        if (!animation.frames.empty()) {
            const auto elapsed_animation_ticks = frame.menu.visual_tick >=
                    frame.menu.player_animation_started_at
                ? frame.menu.visual_tick - frame.menu.player_animation_started_at
                : 0;
            const auto frame_index = player_animation_frame(
                animation,
                requested_animation,
                elapsed_animation_ticks,
                frame.menu.player_action_ticks,
                frame.menu.chest_action_ticks,
                player_burning);
            const auto& mapping = animation.frames[frame_index];
            const auto palette = player_burning
                ? std::size_t{0}
                : player_palette;
            const auto* player = cached_animation_frame(
                active_player_blob, animation_index, frame_index, palette);
            const int player_tile_x = player_world_x - camera_pixel_x;
            const int player_tile_y = player_world_y - camera_pixel_y;
            blit_anchored(
                surface,
                player,
                player_tile_x + mapping.x,
                player_tile_y + mapping.y + player_water_bob_y);
        }
    }

    const auto draw_water = [&]() {
        if (water_blob == nullptr || water_blob->compositions.size() < 34 ||
            level.environment_tiles.size() != level.tile_count()) {
            return;
        }
        // cGame.field_393 advances only when a state-15 splash is painted;
        // ordinary visual ticks do not change this three-frame cursor.
        static std::uint8_t water_splash_phase = 0;
        auto splash_phase = water_splash_phase;
        for (int view_y = 0; view_y <= visible_rows; ++view_y) {
            for (int view_x = 0; view_x <= visible_columns; ++view_x) {
                const int map_x = camera_x + view_x;
                const int map_y = camera_y + view_y;
                if (map_x >= static_cast<int>(level.width) ||
                    map_y >= static_cast<int>(level.height)) {
                    continue;
                }
                const auto tile = static_cast<std::size_t>(map_x) +
                    static_cast<std::size_t>(map_y) * level.width;
                const int tile_x = view_x * tile_size + camera_shift_x;
                const int tile_y = view_y * tile_size + camera_shift_y;
                for (std::size_t segment = 0; segment < 3; ++segment) {
                    const auto state = dr::water_segment_state(
                        level.environment_tiles[tile],
                        static_cast<std::uint8_t>(segment));
                    if (state.flow_id == 0) {
                        continue;
                    }
                    const bool water_above = segment == 0 && map_y > 0 &&
                        level.environment_tiles[
                            static_cast<std::size_t>(map_x) +
                            static_cast<std::size_t>(map_y - 1) * level.width] > 0;
                    const auto direction = state.flow_id < frame.water_flow_directions.size()
                        ? frame.water_flow_directions[state.flow_id]
                        : std::int8_t{0};
                    const bool flow_slot_matches_segment =
                        state.flow_id < frame.water_flows.size() &&
                        frame.water_flows[state.flow_id].active &&
                        frame.water_flows[state.flow_id].x == map_x &&
                        frame.water_flows[state.flow_id].y == map_y &&
                        frame.water_flows[state.flow_id].segment == segment;
                    const bool current_mode7_cleanup_segment =
                        flow_slot_matches_segment &&
                        frame.water_flows[state.flow_id].mode == 7;
                    const auto plan = dr::water_segment_draw_plan(
                        level.environment_tiles[tile],
                        static_cast<std::uint8_t>(segment),
                        direction,
                        flow_slot_matches_segment,
                        current_mode7_cleanup_segment,
                        frame.menu.visual_tick,
                        water_above,
                        splash_phase);
                    if (plan.composition < 0 ||
                        static_cast<std::size_t>(plan.composition) >=
                            water_blob->compositions.size()) {
                        continue;
                    }
                    const auto* water_sprite = cached_composition(
                        water_blob,
                        static_cast<std::size_t>(plan.composition),
                        0);
                    if (water_sprite == nullptr) {
                        continue;
                    }
                    if (plan.clip_to_segment) {
                        surface.blit_clipped(
                            water_sprite->image,
                            tile_x + plan.x_offset - water_sprite->origin_x,
                            tile_y + plan.y_offset - water_sprite->origin_y,
                            tile_x,
                            tile_y + static_cast<int>(segment) * 8,
                            tile_size,
                            8);
                    } else {
                        blit_anchored(
                            surface,
                            water_sprite,
                            tile_x + plan.x_offset,
                            tile_y + plan.y_offset);
                    }
                    if (plan.advance_splash_phase) {
                        splash_phase = static_cast<std::uint8_t>(
                            (splash_phase + 1u) % 3u);
                        water_splash_phase = splash_phase;
                    }
                    if (plan.skip_remaining_segments) {
                        break;
                    }
                }
            }
        }
    };

    // cGame.method_153(): water/ice beams are painted after method_191()
    // (the player) and before the second foreground pass.
    draw_water();
    draw_ice_beams();
    draw_trigger_layer(dr::GameplayTriggerLayer::AbovePlayer);

    // cGame.method_153() paints base-54 mine explosions in the second object
    // pass, after foreground objects. Keep them out of the ordinary object
    // pass above so they cannot be hidden by the player.
    if (mine != nullptr && !mine->animations.empty() &&
        !mine->animations.front().frames.empty()) {
        for (int view_y = 0; view_y <= visible_rows; ++view_y) {
            for (int view_x = 0; view_x <= visible_columns; ++view_x) {
                const int map_x = camera_x + view_x;
                const int map_y = camera_y + view_y;
                if (map_x >= static_cast<int>(level.width) ||
                    map_y >= static_cast<int>(level.height)) {
                    continue;
                }
                const auto index = static_cast<std::size_t>(map_x) +
                    static_cast<std::size_t>(map_y) * level.width;
                const auto base = level.base_tiles[index];
                if (dr::gameplay_object_layer(base) !=
                        dr::GameplayObjectLayer::AbovePlayer ||
                    index >= level.state_tiles.size()) {
                    continue;
                }
                const auto& animation = mine->animations.front();
                const auto elapsed = static_cast<std::uint64_t>(
                    std::max(0, level.state_tiles[index]));
                const auto frame_index = source_timed_animation_frame(
                    animation, elapsed);
                const auto& mapping = animation.frames[frame_index];
                blit_anchored(
                    surface,
                    cached_animation_frame(mine, 0, frame_index, 0),
                    view_x * tile_size + camera_shift_x + mapping.x,
                    view_y * tile_size + camera_shift_y + mapping.y);
            }
        }
    }

    // cGame.method_184(): the Angkor Boss death uses gen0.f entry 3,
    // animation 1. It advances by AFrame index (not frame duration) and
    // sweeps horizontally by frameCounter * field_181 modulo 48.
    if (frame.menu.angkor_boss.active &&
        frame.menu.angkor_boss.phase == 7 &&
        mine != nullptr && mine->animations.size() > 1 &&
        !mine->animations[1].frames.empty()) {
        const auto& explosion = mine->animations[1];
        const auto explosion_frame = static_cast<std::size_t>(
            frame.menu.visual_tick % explosion.frames.size());
        const auto& mapping = explosion.frames[explosion_frame];
        const auto sweep = static_cast<int>(
            (frame.menu.visual_tick *
             static_cast<std::uint64_t>(std::max<std::int16_t>(
                 0, frame.menu.angkor_boss.phase_ticks))) % 48u);
        const auto strike_offset = frame.menu.angkor_boss.damage_phase == 10
            ? 144
            : 0;
        blit_anchored(
            surface,
            cached_animation_frame(mine, 1, explosion_frame, 0),
            static_cast<int>(frame.menu.angkor_boss.anchor_x) -
                camera_pixel_x + sweep + mapping.x,
            static_cast<int>(frame.menu.angkor_boss.anchor_y) -
                camera_pixel_y - strike_offset + mapping.y);
    }

    // cGame.method_153() emits transient gameplay effects after the second
    // foreground/object pass, so they must also stay above the player.
    draw_gameplay_effects();

    if (dr::chest_reward_visible(
            frame.menu.player_searching_chest,
            frame.menu.player_displaying_chest_reward,
            frame.menu.chest_reward_base.has_value())) {
        const int reward_x = player_world_x - camera_pixel_x;
        const int reward_y = player_world_y - camera_pixel_y - tile_size +
            player_water_bob_y;
        const auto reward = *frame.menu.chest_reward_base;
        const dr::DecodedImage* reward_module = nullptr;
        const dr::RenderedSprite* reward_sprite = nullptr;
        if (reward == 1 || reward == 2 || reward == 41) {
            reward_sprite = cached_composition(
                common_diamonds, 0, reward == 2 ? 1u : 0u);
        } else if ((reward == 4 || reward == 5) && key_items != nullptr) {
            const auto palette = reward == 4 ? 0u : 1u;
            if (palette < key_items->modules_by_palette.size() &&
                !key_items->modules_by_palette[palette].empty()) {
                reward_module = &key_items->modules_by_palette[palette].front();
            }
        } else if ((reward == 6 || reward == 7) && common_items != nullptr &&
                   !common_items->modules_by_palette.empty()) {
            const auto module = reward == 6 ? 0u : 1u;
            if (module < common_items->modules_by_palette.front().size()) {
                reward_module = &common_items->modules_by_palette.front()[module];
            }
        } else if ((reward == 24 || reward == 26 || reward == 27) &&
                   tool_items != nullptr && !tool_items->modules_by_palette.empty()) {
            const auto module = reward == 24 ? 0u : reward == 27 ? 1u : 2u;
            if (module < tool_items->modules_by_palette.front().size()) {
                reward_module = &tool_items->modules_by_palette.front()[module];
            }
        } else if (reward == 40 && water_potion != nullptr &&
                   !water_potion->modules_by_palette.empty() &&
                   !water_potion->modules_by_palette.front().empty()) {
            reward_module = &water_potion->modules_by_palette.front().front();
        } else if (reward == 42 && compass_item != nullptr &&
                   !compass_item->modules_by_palette.empty() &&
                   !compass_item->modules_by_palette.front().empty()) {
            reward_module = &compass_item->modules_by_palette.front().front();
        } else if (reward == 51) {
            reward_sprite = cached_composition(secret_item_51, 0, 0);
        } else if (reward == 52) {
            reward_sprite = cached_composition(secret_item_52, 0, 0);
        } else if (reward == 53) {
            reward_sprite = cached_composition(secret_item_53, 0, 0);
        }
        if (reward_module != nullptr) {
            surface.blit(
                *reward_module,
                reward_x + (tile_size - reward_module->width) / 2,
                reward_y);
        } else if (reward_sprite != nullptr) {
            blit_anchored(surface, reward_sprite, reward_x, reward_y);
        }
        if (reward == 41 && frame.menu.chest_reward_amount > 0 &&
            gameplay_ui != nullptr &&
            !gameplay_ui->modules_by_palette.empty() &&
            gameplay_ui->modules_by_palette.front().size() >= 10) {
            blit_ui_number_right(
                surface,
                reward_x + tile_size,
                player_world_y - camera_pixel_y - 10 + player_water_bob_y,
                frame.menu.chest_reward_amount,
                gameplay_ui->modules_by_palette.front());
        }
    }

    // cGame's boss counter is field_182. Keep the original compact bar shape:
    // two-pixel border, twelve-pixel segments, and one segment per remaining
    // hit. It belongs to the gameplay surface, not the player HUD panel.
    if (frame.menu.angkor_boss.active &&
        frame.menu.angkor_boss.health > 0) {
        const auto boss_health = std::min<std::uint8_t>(
            frame.menu.angkor_boss.health,
            3);
        const auto boss_bar_width = static_cast<int>(boss_health) * 14 + 2;
        const auto boss_bar_left = (board_width - boss_bar_width) / 2;
        surface.fill(
            boss_bar_left,
            5,
            boss_bar_width,
            12,
            0xFF000000u);
        for (std::uint8_t segment = 0; segment < boss_health; ++segment) {
            surface.fill(
                boss_bar_left + 2 + static_cast<int>(segment) * 14,
                7,
                12,
                8,
                0xFF3BB78Fu);
        }
    }

    surface.draw(hdc, left, top);
    stroke_rect(hdc, RECT{left - 1, top - 1, left + board_width + 1, top + board_height + 1},
                kPanelEdgeColor);
    if (frame.menu.combat_gate_message_ticks > 0) {
        draw_combat_gate_message(
            hdc,
            RECT{left, top, left + board_width, top + board_height},
            localized(frame, frame.menu.combat_gate_message_text, L""));
    }
    RECT hud{client.right - 280, 128, client.right - 36,
#ifdef _DEBUG
             408
#else
             348
#endif
    };
    fill_rect(hdc, hud, kPanelColor);
    stroke_rect(hdc, hud, kPanelEdgeColor);
    text_at(hdc, hud.left + 22, hud.top + 24, L"LEVEL STATUS", kAccentColor);
    const double compass_length = std::hypot(
        static_cast<double>(frame.menu.compass_dx),
        static_cast<double>(frame.menu.compass_dy));
    if (gameplay_ui != nullptr && gameplay_ui->compositions.size() > 20 &&
        !gameplay_ui->modules_by_palette.empty() &&
        gameplay_ui->modules_by_palette.front().size() > 18) {
        const auto& modules = gameplay_ui->modules_by_palette.front();
        SoftwareSurface inventory_surface(240, 40, 0xFF131F2Bu);
        blit_anchored(
            inventory_surface,
            cached_composition(gameplay_ui, 20, 0),
            120,
            0);
        blit_ui_number_right(
            inventory_surface, 91, 18, frame.menu.player_lives, modules);
        blit_ui_number_right(
            inventory_surface, 167, 18, frame.menu.gold_keys, modules);
        blit_ui_number_right(
            inventory_surface, 207, 18, frame.menu.silver_keys, modules);
        inventory_surface.draw(hdc, hud.left + 2, hud.top + 62);

        SoftwareSurface status_surface(240, 55, 0xFF131F2Bu);
        blit_anchored(
            status_surface,
            cached_composition(gameplay_ui, 0, 0),
            120,
            49);
        blit_anchored(
            status_surface,
            cached_composition(gameplay_ui, 1, 0),
            120,
            49);
        blit_anchored(
            status_surface,
            cached_composition(gameplay_ui, 2, 0),
            122,
            49);
        if (compass_length > 0.0) {
            constexpr double pi = 3.14159265358979323846;
            auto angle = std::atan2(
                static_cast<double>(frame.menu.compass_dx),
                -static_cast<double>(frame.menu.compass_dy));
            if (angle < 0.0) {
                angle += 2.0 * pi;
            }
            const auto direction = static_cast<std::size_t>(
                std::llround(angle * 16.0 / (2.0 * pi))) % 16u;
            blit_anchored(
                status_surface,
                cached_composition(gameplay_ui, 3u + direction, 0),
                122,
                49);
        }

        const auto health_palette_offset = frame.menu.player_health <= 1 ? 1u : 0u;
        const auto start_module = 11u + health_palette_offset;
        const auto empty_module = 13u + health_palette_offset;
        const auto filled_module = 15u + health_palette_offset;
        const auto end_module = 17u + health_palette_offset;
        int health_x = 87;
        status_surface.blit(modules[start_module], health_x, 20);
        health_x += modules[start_module].width;
        for (std::uint8_t unit = 0; unit < frame.menu.player_max_health; ++unit) {
            status_surface.blit(
                modules[unit < frame.menu.player_health ? filled_module : empty_module],
                health_x,
                20);
            health_x += modules[filled_module].width;
        }
        status_surface.blit(modules[end_module], health_x, 20);
        blit_ui_number_right(
            status_surface, 190, 37, frame.menu.collected, modules);
        blit_ui_number_right(
            status_surface, 227, 37, frame.menu.special_collected, modules);
        status_surface.draw(hdc, hud.left + 2, hud.top + 130);
    } else {
        text_at(hdc, hud.left + 22, hud.top + 72,
                L"Lives " + std::to_wstring(frame.menu.player_lives), kTextColor);
        text_at(hdc, hud.left + 22, hud.top + 108,
                L"Diamonds " + std::to_wstring(frame.menu.collected), kTextColor);
    }
#ifdef _DEBUG
    text_at(
        hdc,
        hud.left + 22,
        hud.top + 204,
        L"DEBUG  W=" + std::to_wstring(frame.menu.world_index) +
            L"  L=" + std::to_wstring(frame.menu.archive_level_index),
        RGB(141, 162, 181));
    text_at(
        hdc,
        hud.left + 22,
        hud.top + 236,
        L"X=" + std::to_wstring(frame.menu.player_x) +
            L"  Y=" + std::to_wstring(frame.menu.player_y),
        RGB(141, 162, 181));
#endif
    draw_footer(hdc, client, frame.menu.last_move_blocked
        ? L"Blocked    Arrows turn/move    Space/Z action    Backspace self-destruct    Esc pauses"
        : L"Arrows turn/move    Space/Z action    Backspace self-destruct    Esc pauses");
}

void draw_overlay_menu(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    RECT overlay{client.right / 2 - 190, client.bottom / 2 - 178, client.right / 2 + 190, client.bottom / 2 + 178};
    fill_rect(hdc, overlay, RGB(23, 33, 42));
    stroke_rect(hdc, overlay, kAccentColor);
    text_centered(hdc, RECT{overlay.left, overlay.top + 24, overlay.right, overlay.top + 62}, L"PAUSED", kAccentColor);
    constexpr std::array<std::size_t, 6> indices{50, 49, 18, 28, 36, 22};
    constexpr std::array<std::wstring_view, 6> fallbacks{
        L"Resume", L"Restart", L"Help", L"Go to map", L"Main menu", L"Exit"};
    for (std::size_t index = 0; index < indices.size(); ++index) {
        draw_menu_item(
            hdc,
            overlay.left + 24,
            overlay.top + 70 + static_cast<int>(index) * 44,
            330,
            localized(frame, indices[index], fallbacks[index]),
            frame.menu.selected_item == index);
    }
}

void draw_help_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    draw_brand(hdc, client, localized(frame, 18, L"Help"));
    RECT panel{client.right / 2 - 330, 116, client.right / 2 + 330, client.bottom - 82};
    fill_rect(hdc, panel, kPanelColor);
    stroke_rect(hdc, panel, kPanelEdgeColor);
    const std::array<std::size_t, 4> help_indices{29, 37, 38, 67};
    int y = panel.top + 36;
    for (const auto index : help_indices) {
        RECT line{panel.left + 34, y, panel.right - 34, y + 64};
        SetTextColor(hdc, kTextColor);
        DrawTextW(hdc, localized(frame, index, L"").c_str(), -1, &line, DT_LEFT | DT_WORDBREAK);
        y += 72;
    }
    draw_footer(hdc, client, localized(frame, 3, L"Back") + L"  Esc / Enter");
}

std::size_t confirmation_prompt_index(dr::ConfirmationAction action) {
    switch (action) {
    case dr::ConfirmationAction::NewGame:
        return 21;
    case dr::ConfirmationAction::ExitGame:
        return 23;
    default:
        return 2;
    }
}

void draw_confirmation(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    RECT overlay{client.right / 2 - 260, client.bottom / 2 - 130,
                 client.right / 2 + 260, client.bottom / 2 + 130};
    fill_rect(hdc, overlay, RGB(23, 33, 42));
    stroke_rect(hdc, overlay, kAccentColor);
    RECT prompt{overlay.left + 32, overlay.top + 24, overlay.right - 32, overlay.top + 100};
    SetTextColor(hdc, kTextColor);
    DrawTextW(
        hdc,
        localized(frame, confirmation_prompt_index(frame.menu.confirmation_action), L"Are you sure?").c_str(),
        -1,
        &prompt,
        DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    draw_menu_item(
        hdc, overlay.left + 36, overlay.top + 132, 210,
        localized(frame, 24, L"No"), frame.menu.selected_item == 0);
    draw_menu_item(
        hdc, overlay.left + 274, overlay.top + 132, 210,
        localized(frame, 25, L"Yes"), frame.menu.selected_item == 1);
}

void draw_result_overlay(HDC hdc, const RECT& client, const wchar_t* title, const wchar_t* prompt) {
    RECT overlay{client.right / 2 - 210, client.bottom / 2 - 100,
                 client.right / 2 + 210, client.bottom / 2 + 100};
    fill_rect(hdc, overlay, RGB(23, 33, 42));
    stroke_rect(hdc, overlay, kAccentColor);
    text_centered(hdc, RECT{overlay.left, overlay.top + 28, overlay.right, overlay.top + 72},
                  title, kAccentColor);
    text_centered(hdc, RECT{overlay.left + 16, overlay.top + 100, overlay.right - 16, overlay.top + 146},
                  prompt, kTextColor);
}

}  // namespace

WinShell::WinShell(
    HINSTANCE instance,
    int show_command,
    std::filesystem::path resource_root,
    std::string locale)
    : instance_(instance),
      show_command_(show_command),
      runtime_(
          resource_root,
          std::make_unique<WinMidiBackend>(resource_root),
          std::move(locale)),
      last_tick_(std::chrono::steady_clock::now()) {}

WinShell::~WinShell() {
    if (ui_font_ != nullptr) {
        DeleteObject(ui_font_);
    }
}

int WinShell::run() {
    register_class();
    create_window();

    MSG message{};
    while (true) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                return static_cast<int>(message.wParam);
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        if (!update_frame()) {
            continue;
        }
        InvalidateRect(window_, nullptr, FALSE);
        Sleep(16);
    }
}

LRESULT CALLBACK WinShell::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* self = reinterpret_cast<WinShell*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<WinShell*>(create->lpCreateParams);
        self->window_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    if (self != nullptr) {
        return self->handle_message(hwnd, message, wparam, lparam);
    }

    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT WinShell::handle_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_KEYDOWN:
        if ((lparam & (1LL << 30)) == 0) {
            if (!handle_asset_browser_key(wparam)) {
                runtime_.on_key_down(static_cast<int>(wparam));
            }
        }
        return 0;
    case WM_KEYUP:
        if (!asset_browser_active_) {
            runtime_.on_key_up(static_cast<int>(wparam));
        }
        return 0;
    case WM_KILLFOCUS:
        runtime_.on_key_up(VK_LEFT);
        runtime_.on_key_up(VK_RIGHT);
        runtime_.on_key_up(VK_UP);
        runtime_.on_key_up(VK_DOWN);
        runtime_.on_key_up(VK_SPACE);
        runtime_.on_key_up(VK_RETURN);
        runtime_.on_key_up(VK_BACK);
        runtime_.on_key_up('X');
        runtime_.on_key_up('Z');
        runtime_.on_key_up(VK_ESCAPE);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
        const UINT dpi = GetDpiForWindow(hwnd);
        RECT minimum_client{0, 0, 960, 640};
        AdjustWindowRectExForDpi(
            &minimum_client, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
        limits->ptMinTrackSize.x = minimum_client.right - minimum_client.left;
        limits->ptMinTrackSize.y = minimum_client.bottom - minimum_client.top;
        return 0;
    }
    case WM_PAINT:
        paint();
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}

void WinShell::create_window() {
    constexpr DWORD window_style = WS_OVERLAPPEDWINDOW;
    RECT initial_client{0, 0, 960, 640};
    AdjustWindowRectExForDpi(
        &initial_client, window_style, FALSE, 0, GetDpiForSystem());
    window_ = CreateWindowExW(
        0,
        kClassName,
        runtime_.window_title().c_str(),
        window_style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        initial_client.right - initial_client.left,
        initial_client.bottom - initial_client.top,
        nullptr,
        nullptr,
        instance_,
        this);

    if (window_ == nullptr) {
        throw std::runtime_error(format_last_error("CreateWindowExW failed"));
    }

    ui_font_ = CreateFontW(
        -MulDiv(18, static_cast<int>(GetDpiForWindow(window_)), 96),
        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");

    ShowWindow(window_, show_command_);
    UpdateWindow(window_);
}

void WinShell::register_class() const {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kClassName;

    if (RegisterClassExW(&wc) == 0) {
        throw std::runtime_error(format_last_error("RegisterClassExW failed"));
    }
}

bool WinShell::update_frame() {
    const auto now = std::chrono::steady_clock::now();
    const std::chrono::duration<double> delta = now - last_tick_;
    last_tick_ = now;

    if (!asset_browser_active_) {
        runtime_.tick(delta.count());
    }
    if (runtime_.frame().menu.exit_requested) {
        DestroyWindow(window_);
        return false;
    }
    const auto title = asset_browser_active_ ? asset_browser_title() : runtime_.window_title();
    SetWindowTextW(window_, title.c_str());
    return true;
}

bool WinShell::handle_asset_browser_key(WPARAM key) {
    if (key == VK_F2) {
        asset_browser_active_ = !asset_browser_active_;
        constexpr std::array gameplay_keys{
            static_cast<int>(VK_LEFT), static_cast<int>(VK_RIGHT),
            static_cast<int>(VK_UP), static_cast<int>(VK_DOWN),
            static_cast<int>(VK_SPACE), static_cast<int>(VK_RETURN),
            static_cast<int>(VK_BACK),
            static_cast<int>('X'), static_cast<int>('Z'),
            static_cast<int>(VK_ESCAPE)};
        for (const int gameplay_key : gameplay_keys) {
            runtime_.on_key_up(gameplay_key);
        }
        normalize_asset_browser_selection();
        return true;
    }
    if (!asset_browser_active_) {
        return false;
    }
    if (key == VK_ESCAPE) {
        asset_browser_active_ = false;
        return true;
    }

    const auto& packs = runtime_.frame().sprite_packs;
    if (packs.empty()) {
        return true;
    }
    if (key == VK_PRIOR || key == VK_NEXT) {
        const int direction = key == VK_PRIOR ? -1 : 1;
        asset_pack_index_ = static_cast<std::size_t>(
            (static_cast<int>(asset_pack_index_) + direction + static_cast<int>(packs.size())) %
            static_cast<int>(packs.size()));
        asset_entry_index_ = 0;
        asset_palette_index_ = 0;
        asset_item_index_ = 0;
    } else if (key == VK_OEM_4 || key == VK_OEM_6) {
        const auto entry_count = packs[asset_pack_index_].entries.size();
        if (entry_count != 0) {
            const int direction = key == VK_OEM_4 ? -1 : 1;
            asset_entry_index_ = static_cast<std::size_t>(
                (static_cast<int>(asset_entry_index_) + direction +
                 static_cast<int>(entry_count)) % static_cast<int>(entry_count));
            asset_palette_index_ = 0;
            asset_item_index_ = 0;
        }
    } else if (key == VK_TAB) {
        asset_browser_compositions_ = !asset_browser_compositions_;
        asset_item_index_ = 0;
    } else if (key == VK_UP || key == VK_DOWN) {
        const auto& entry = packs[asset_pack_index_].entries[asset_entry_index_];
        if (entry.blob && entry.blob->palette_count != 0) {
            const int direction = key == VK_UP ? -1 : 1;
            asset_palette_index_ = static_cast<std::size_t>(
                (static_cast<int>(asset_palette_index_) + direction +
                 entry.blob->palette_count) % entry.blob->palette_count);
        }
    } else if (key == VK_LEFT || key == VK_RIGHT) {
        const auto& entry = packs[asset_pack_index_].entries[asset_entry_index_];
        if (entry.blob) {
            const auto item_count = asset_browser_compositions_
                ? entry.blob->compositions.size()
                : entry.blob->modules_by_palette[asset_palette_index_].size();
            if (item_count != 0) {
                const int direction = key == VK_LEFT ? -1 : 1;
                asset_item_index_ = static_cast<std::size_t>(
                    (static_cast<int>(asset_item_index_) + direction +
                     static_cast<int>(item_count)) % static_cast<int>(item_count));
            }
        }
    } else if (key == VK_HOME) {
        asset_item_index_ = 0;
    }
    normalize_asset_browser_selection();
    return true;
}

void WinShell::normalize_asset_browser_selection() {
    const auto& packs = runtime_.frame().sprite_packs;
    if (packs.empty()) {
        asset_pack_index_ = 0;
        asset_entry_index_ = 0;
        asset_palette_index_ = 0;
        asset_item_index_ = 0;
        return;
    }
    asset_pack_index_ %= packs.size();
    const auto& pack = packs[asset_pack_index_];
    if (pack.entries.empty()) {
        asset_entry_index_ = 0;
        return;
    }
    asset_entry_index_ %= pack.entries.size();
    const auto& entry = pack.entries[asset_entry_index_];
    if (!entry.blob || entry.blob->modules_by_palette.empty()) {
        asset_palette_index_ = 0;
        asset_item_index_ = 0;
        return;
    }
    asset_palette_index_ %= entry.blob->modules_by_palette.size();
    const auto item_count = asset_browser_compositions_
        ? entry.blob->compositions.size()
        : entry.blob->modules_by_palette[asset_palette_index_].size();
    asset_item_index_ = item_count == 0 ? 0 : asset_item_index_ % item_count;
}

std::wstring WinShell::asset_browser_title() const {
    const auto& packs = runtime_.frame().sprite_packs;
    if (packs.empty()) {
        return L"Diamond Rush Port | asset browser | no sprite packs";
    }
    const auto& pack = packs[asset_pack_index_];
    return L"Diamond Rush Port | asset browser | " + widen_ascii(pack.file_name) +
        L" entry " + std::to_wstring(asset_entry_index_);
}

void WinShell::paint_asset_browser(HDC hdc, const RECT& client) {
    fill_rect(hdc, client, RGB(15, 19, 22));
    const auto& packs = runtime_.frame().sprite_packs;
    text_at(hdc, 28, 24, L"ORIGINAL SPRITE ASSETS", kTextColor);
    if (packs.empty()) {
        text_at(hdc, 28, 70, L"No sprite packs decoded", RGB(232, 104, 91));
        return;
    }

    const auto& pack = packs[asset_pack_index_];
    const auto& entry = pack.entries[asset_entry_index_];
    RECT metadata{26, 62, 300, client.bottom - 26};
    RECT viewport{326, 26, client.right - 26, client.bottom - 26};
    fill_rect(hdc, metadata, RGB(24, 30, 35));
    stroke_rect(hdc, metadata, RGB(65, 76, 83));
    fill_rect(hdc, viewport, RGB(20, 25, 29));
    stroke_rect(hdc, viewport, RGB(65, 76, 83));

    int y = 86;
    const auto label = [&](const std::wstring& name, const std::wstring& value) {
        text_at(hdc, 48, y, name, kMutedTextColor);
        text_at(hdc, 48, y + 22, value, kTextColor);
        y += 58;
    };
    label(L"Pack", widen_ascii(pack.file_name) + L"  " +
        std::to_wstring(asset_pack_index_ + 1) + L"/" + std::to_wstring(packs.size()));
    label(L"Entry", std::to_wstring(asset_entry_index_) + L"  " +
        std::to_wstring(entry.byte_size) + L" bytes");
    if (!entry.blob) {
        label(L"Decode error", widen_ascii(entry.error));
        return;
    }

    const auto& blob = *entry.blob;
    if (!entry.error.empty()) {
        label(L"Compatibility", widen_ascii(entry.error));
    }
    const auto module_count = blob.modules_by_palette[asset_palette_index_].size();
    label(L"Palette", std::to_wstring(asset_palette_index_) + L" / " +
        std::to_wstring(blob.palette_count));
    label(L"Format / codec", std::to_wstring(blob.palette_format) + L" / " +
        std::to_wstring(blob.pixel_codec));
    label(L"View", asset_browser_compositions_ ? L"Composition" : L"Module");
    label(L"Index", std::to_wstring(asset_item_index_) + L" / " +
        std::to_wstring(asset_browser_compositions_ ? blob.compositions.size() : module_count));

    std::optional<dr::DecodedImage> composition_image;
    const dr::DecodedImage* image = nullptr;
    std::string render_error;
    if (asset_browser_compositions_) {
        composition_image = dr::render_sprite_composition(
            blob, asset_item_index_, asset_palette_index_, render_error);
        if (composition_image) {
            image = &*composition_image;
        }
    } else if (asset_item_index_ < module_count) {
        image = &blob.modules_by_palette[asset_palette_index_][asset_item_index_];
    }
    if (image != nullptr) {
        text_at(
            hdc,
            viewport.left + 18,
            viewport.top + 16,
            std::to_wstring(image->width) + L" x " + std::to_wstring(image->height) +
                L" px  |  nearest-neighbor integer scale",
            kMutedTextColor);
        RECT image_viewport{
            viewport.left + 18,
            viewport.top + 48,
            viewport.right - 18,
            viewport.bottom - 18};
        draw_decoded_image(hdc, image_viewport, *image);
    } else {
        text_at(
            hdc,
            viewport.left + 24,
            viewport.top + 70,
            render_error.empty() ? L"No image in this view" : widen_ascii(render_error),
            RGB(232, 104, 91));
    }
}

void WinShell::paint() {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(window_, &ps);

    RECT rect{};
    GetClientRect(window_, &rect);

    const int width = std::max(1L, rect.right - rect.left);
    const int height = std::max(1L, rect.bottom - rect.top);
    HDC back_buffer = CreateCompatibleDC(hdc);
    HBITMAP back_bitmap = CreateCompatibleBitmap(hdc, width, height);
    HGDIOBJ previous_bitmap = nullptr;
    if (back_buffer != nullptr && back_bitmap != nullptr) {
        previous_bitmap = SelectObject(back_buffer, back_bitmap);
    }
    HDC target = (back_buffer != nullptr && previous_bitmap != nullptr) ? back_buffer : hdc;
    const auto previous_font = SelectObject(
        target,
        ui_font_ != nullptr ? ui_font_ : GetStockObject(DEFAULT_GUI_FONT));

    const COLORREF clear = to_colorref(runtime_.frame().clear_color);
    HBRUSH brush = CreateSolidBrush(clear);
    FillRect(target, &rect, brush);
    DeleteObject(brush);

    const auto& frame = runtime_.frame();
    SetBkMode(target, TRANSPARENT);
    if (asset_browser_active_) {
        paint_asset_browser(target, rect);
    } else {
        switch (frame.menu.screen) {
        case dr::ScreenState::Title:
            draw_title_screen(target, rect, frame);
            break;
        case dr::ScreenState::MainMenu:
            draw_main_menu(target, rect, frame);
            break;
        case dr::ScreenState::WorldSelect:
            draw_world_select(target, rect, frame);
            break;
        case dr::ScreenState::Shop:
            draw_shop_screen(target, rect, frame);
            break;
        case dr::ScreenState::LevelSelect:
            if (frame.active_map) {
                draw_level_select(target, rect, frame, *frame.active_map);
            }
            break;
        case dr::ScreenState::LevelPreview:
            if (frame.active_level || frame.menu.world_index < 3) {
                const auto& level = frame.active_level
                    ? *frame.active_level
                    : runtime_.frame().first_level.value();
                draw_level_preview(target, rect, frame.menu, level);
            }
            break;
        case dr::ScreenState::Game:
            draw_game_screen(target, rect, frame);
            break;
        case dr::ScreenState::Pause:
            draw_game_screen(target, rect, frame);
            draw_overlay_menu(target, rect, frame);
            break;
        case dr::ScreenState::LevelComplete:
            draw_game_screen(target, rect, frame);
            draw_result_overlay(target, rect, L"LEVEL COMPLETE", L"Enter returns to the world map");
            break;
        case dr::ScreenState::GameOver:
            draw_game_screen(target, rect, frame);
            draw_result_overlay(target, rect, L"GAME OVER", L"Enter or Esc restarts the level");
            break;
        case dr::ScreenState::Help:
            draw_help_screen(target, rect, frame);
            break;
        case dr::ScreenState::Confirm:
            if (frame.active_level) {
                draw_game_screen(target, rect, frame);
            } else {
                draw_brand(target, rect, localized(frame, 36, L"Main menu"));
            }
            draw_confirmation(target, rect, frame);
            break;
        case dr::ScreenState::Options:
            draw_brand(target, rect, L"OPTIONS");
            break;
        }
    }

    if (!asset_browser_active_ && frame.menu.screen == dr::ScreenState::Options) {
        RECT options{rect.right / 2 - 180, 124, rect.right / 2 + 180, 388};
        fill_rect(target, options, RGB(23, 33, 42));
        stroke_rect(target, options, kAccentColor);
        text_centered(target, RECT{options.left, options.top + 20, options.right, options.top + 58}, L"OPTIONS", kAccentColor);
        draw_menu_item(target, options.left + 22, options.top + 76, 316, L"Sound", frame.menu.selected_item == 0);
        text_at(target, options.left + 210, options.top + 89, frame.menu.sound_enabled ? L"On" : L"Off", kTextColor);
        draw_menu_item(target, options.left + 22, options.top + 128, 316, L"MIDI voice", frame.menu.selected_item == 1);
        text_at(target, options.left + 164, options.top + 141,
                frame.menu.midi_voice == 0 ? L"3110c Firmware" : L"Lloyd Bank", kTextColor);
        draw_menu_item(target, options.left + 22, options.top + 180, 316, L"Back", frame.menu.selected_item == 2);
    }
    if (!asset_browser_active_) {
        draw_global_notice(target, rect, frame);
    }

    if (previous_font != nullptr) {
        SelectObject(target, previous_font);
    }
    if (target == back_buffer) {
        BitBlt(hdc, 0, 0, width, height, back_buffer, 0, 0, SRCCOPY);
        SelectObject(back_buffer, previous_bitmap);
    }
    if (back_bitmap != nullptr) {
        DeleteObject(back_bitmap);
    }
    if (back_buffer != nullptr) {
        DeleteDC(back_buffer);
    }

    EndPaint(window_, &ps);
}

}  // namespace dr::win
