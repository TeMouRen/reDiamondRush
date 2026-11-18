#include "render/win_render_private.hpp"

#include "core/chest_rules.hpp"
#include "core/player_animation_rules.hpp"
#include "render/animation_timing.hpp"
#include "render/gameplay_layers.hpp"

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

COLORREF to_colorref(std::uint32_t rgb) {
    const BYTE red = static_cast<BYTE>((rgb >> 16) & 0xFF);
    const BYTE green = static_cast<BYTE>((rgb >> 8) & 0xFF);
    const BYTE blue = static_cast<BYTE>(rgb & 0xFF);
    return RGB(red, green, blue);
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

void text_at(HDC hdc, int x, int y, const std::wstring& text, COLORREF color) {
    SetTextColor(hdc, color);
    TextOutW(hdc, x, y, text.c_str(), static_cast<int>(text.size()));
}

void text_centered(HDC hdc, const RECT& rect, const std::wstring& text, COLORREF color) {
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

std::wstring localized_ui(
    const FrameState& frame, std::wstring_view english, std::wstring_view albanian,
    std::wstring_view simplified_chinese, std::wstring_view traditional_chinese) {
    const auto locale = frame.menu.language_index < frame.available_languages.size()
        ? std::string_view(frame.available_languages[frame.menu.language_index].locale)
        : std::string_view("xx");
    return std::wstring(locale == "sq" ? albanian :
        locale == "zh-CN" ? simplified_chinese :
        locale == "zh-TW" ? traditional_chinese : english);
}

void draw_combat_gate_message(
    HDC hdc,
    const FrameState& frame,
    const RECT& viewport,
    const std::wstring& message) {
    if (message.empty()) {
        return;
    }

    const int viewport_width = std::max(1L, viewport.right - viewport.left);
    const int max_text_width = std::max(1, std::min(220, viewport_width - 20));
    const auto measured = measure_game_text(hdc, frame, message, max_text_width,
        1, DT_CENTER | DT_WORDBREAK);
    const int text_width = std::max(1L, measured.cx);
    const int text_height = std::max(1L, measured.cy);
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

    RECT text_rect{box.left + 5, box.top + 5, box.right - 5, box.bottom - 5};
    draw_game_text(hdc, frame, text_rect, message, RGB(255, 255, 255),
        1, DT_CENTER | DT_WORDBREAK);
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
    std::uint8_t transform) {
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
    std::uint8_t transform) {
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
    const FrameState& frame,
    const OriginalMenuViewport& viewport,
    const RECT& logical_rect,
    const std::wstring& value,
    COLORREF color,
    UINT format = DT_CENTER | DT_VCENTER | DT_SINGLELINE) {
    const RECT physical{
        viewport.left + logical_rect.left * viewport.scale,
        viewport.top + logical_rect.top * viewport.scale,
        viewport.left + logical_rect.right * viewport.scale,
        viewport.top + logical_rect.bottom * viewport.scale};
    draw_game_text(hdc, frame, physical, value, color, viewport.scale, format);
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

void draw_brand(HDC hdc, const RECT& client, const FrameState& frame, const std::wstring& section) {
    draw_game_text(hdc, frame, RECT{12, 10, client.right - 12, 28},
        L"DIAMOND RUSH", kTextColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_game_text(hdc, frame, RECT{12, 32, client.right - 12, 50},
        section, kAccentColor, 1, DT_LEFT | DT_SINGLELINE);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(70, 89, 101));
    const auto old_pen = SelectObject(hdc, pen);
    MoveToEx(hdc, 12, 54, nullptr);
    LineTo(hdc, client.right - 12, 54);
    SelectObject(hdc, old_pen);
    DeleteObject(pen);
}

void draw_footer(HDC hdc, const RECT& client, const FrameState& frame, const std::wstring& text) {
    RECT footer{8, client.bottom - 24, client.right - 8, client.bottom - 4};
    draw_game_text(hdc, frame, footer, text, kMutedTextColor);
}

namespace {

void draw_menu_item(HDC hdc, const FrameState& frame, int x, int y, int width,
                    const std::wstring& label, bool selected) {
    RECT item{x, y, x + width, y + 26};
    if (selected) {
        fill_rect(hdc, item, RGB(53, 67, 76));
        stroke_rect(hdc, item, kAccentColor);
        draw_game_text(hdc, frame, RECT{x + 6, y, x + 20, y + 26},
            L">", kAccentColor, 1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    draw_game_text(hdc, frame, RECT{x + 24, y, x + width - 6, y + 26},
        label, selected ? kTextColor : kMutedTextColor,
        1, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void draw_title_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFFCB7D12u);
    draw_original_splash(surface, frame, true);
    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    if ((frame.menu.visual_tick / 10) % 2 == 0) {
        original_text(hdc, frame, viewport, RECT{0, 245, 240, 268},
            localized(frame, 46, L"Press any key"), RGB(255, 247, 205));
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
    lines.push_back({3, localized_ui(frame, L"Options", L"Cil\u00EBsimet", L"\u8BBE\u7F6E", L"\u8A2D\u5B9A")});
    lines.push_back({2, localized(frame, 18, L"Help")});
    lines.push_back({4, localized(frame, 22, L"Exit")});
    const auto viewport = original_menu_viewport(client);
    const int measured_height = lines.empty() ? 14 : static_cast<int>(
        measure_game_text(hdc, frame, lines.front().label,
            kOriginalMenuWidth * viewport.scale, viewport.scale).cy / viewport.scale);
    const int text_height = lines.empty() ? 14 : std::max(1,
        measured_height);
    const int row_step = text_height + 1;
    const int first_y = kOriginalMenuHeight - static_cast<int>(lines.size()) * row_step - 3;
    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    surface.fill(0, first_y - 3, kOriginalMenuWidth, 1, 0xFF000000u);
    surface.fill(0, first_y - 2, kOriginalMenuWidth, 1, 0xFFFFFFFFu);
    surface.fill(0, 318, kOriginalMenuWidth, 1, 0xFF000000u);
    surface.fill(0, 319, kOriginalMenuWidth, 1, 0xFFFFFFFFu);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const int y = first_y + static_cast<int>(index) * row_step;
        if (menu.selected_item == lines[index].id) {
            surface.fill(0, y, kOriginalMenuWidth, row_step, 0xFFCE9B00u);
            const int center_y = y + (row_step + 1) / 2;
            blit_centered(surface, cached_composition(controls, 2, 0), 48, center_y);
            blit_centered(surface, cached_composition(controls, 2, 0, 1), 192, center_y);
        }
    }
    present_original_menu(hdc, client, surface, viewport);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const int y = first_y + static_cast<int>(index) * row_step;
        original_text(hdc, frame, viewport, RECT{20, y, 220, y + row_step}, lines[index].label,
            menu.selected_item == lines[index].id ? RGB(255, 255, 255) : RGB(242, 242, 230));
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
    const auto* shop_icon = find_sprite_blob(frame, "ms.f", 0);
    blit_anchored(surface, cached_composition(shop_icon, 11, 0), 144, 159);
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
    original_text(hdc, frame, viewport, RECT{24, 234, 216, 250}, prompt, RGB(255, 240, 190));
    original_text(hdc, frame, viewport, RECT{24, 250, 216, 266}, names[selected], RGB(255, 255, 255));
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
    original_text(hdc, frame, viewport, RECT{0, 1, 240, 15}, localized(frame, 63, L"Shop"),
        RGB(255, 255, 255));
    for (std::size_t item = 0; item < 4; ++item) {
        original_text(hdc, frame,
            viewport,
            RECT{53, 58 + static_cast<int>(item) * 20, 220, 76 + static_cast<int>(item) * 20},
            localized(frame, 120 + item, L"Armor " + std::to_wstring(item + 1)),
            item == selected ? RGB(255, 238, 176) : RGB(255, 255, 255),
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
    original_text(hdc, frame, viewport, RECT{16, 194, 224, 219}, purchase_text,
        RGB(255, 244, 201), DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    original_text(hdc, frame, viewport, RECT{16, 232, 224, 250}, message,
        RGB(255, 255, 255), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    original_text(hdc, frame, viewport, RECT{16, 254, 224, 272},
        localized(frame, 125, L"You have") + L" " + std::to_wstring(menu.shop_balance) +
            L" " + localized(frame, 19, L"diamonds"),
        RGB(255, 244, 201), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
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
    original_text(hdc, frame,
        viewport,
        RECT{36, 144, 204, 176},
        localized(frame, 32, L"Item purchased"),
        RGB(255, 255, 255),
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
    // i.paint(): a 200x204 map buffer at (20,69), with the panel anchored
    // at (100,102) inside it. Keep the same clip for its paths and nodes.
    const auto draw_map_frame = [&](const dr::SpriteBlob* blob,
                                    std::size_t composition,
                                    int x,
                                    int y) {
        if (const auto* sprite = cached_composition(blob, composition, 0)) {
            surface.blit_clipped(
                sprite->image,
                x - sprite->origin_x,
                y - sprite->origin_y,
                20, 69, 200, 204);
        }
    };
    draw_map_frame(map_panel_blob, 0, 120, 171);
    const auto point_for = [](std::uint8_t x, std::uint8_t y) {
        return std::pair<int, int>{37 + static_cast<int>(x) * 13, 73 + static_cast<int>(y) * 13};
    };
    const auto draw_path = [&](int x, int y, int target_x, int target_y,
                               std::size_t composition) {
        const int step_x = target_x < x ? -1 : 1;
        const int step_y = target_y < y ? -1 : 1;
        const int dx = std::abs(target_x - x);
        const int dy = std::abs(target_y - y);
        int error = 0;
        int step = 1;
        // i.axVoid(): Bresenham with a strict error comparison, drawing
        // every eighth visited pixel starting from the source node centre.
        for (;;) {
            if (step % 8 == 0) {
                draw_map_frame(map_icons, composition, x, y);
            }
            if (dx >= dy) {
                if (x == target_x) {
                    break;
                }
                x += step_x;
                error += dy * 2;
                if (error > dx) {
                    y += step_y;
                    error -= dx * 2;
                }
            } else {
                if (y == target_y) {
                    break;
                }
                y += step_y;
                error += dx * 2;
                if (error > dy) {
                    x += step_x;
                    error -= dy * 2;
                }
            }
            ++step;
        }
    };
    std::array<std::array<const dr::WorldMapNode*, 12>, 12> nodes_by_position{};
    for (const auto& node : map.nodes) {
        if (node.x < 12 && node.y < 12) {
            nodes_by_position[node.x][node.y] = &node;
        }
    }
    std::array<bool, 256> visited_levels{};
    for (const auto& column : nodes_by_position) {
        for (const auto* node : column) {
            if (node == nullptr) {
                continue;
            }
            const auto [node_x, node_y] = point_for(node->x, node->y);
            visited_levels[node->value] = true;
            // Match Java's x-major/y-minor visitation and original link order;
            // reversing an edge also reverses the dotted path's phase.
            for (const auto& link : node->links) {
                const auto* target = link.x < 12 && link.y < 12
                    ? nodes_by_position[link.x][link.y]
                    : nullptr;
                if (target == nullptr || visited_levels[target->value]) {
                    continue;
                }
                const bool secret_path = node->kind == 1 || target->kind == 1;
                // Windows selection permits every linked level, so render
                // every selectable node and its paths in the open state.
                const std::size_t path_composition = secret_path ? 8u : 2u;
                const auto [target_x, target_y] = point_for(target->x, target->y);
                draw_path(node_x + 6, node_y + 6, target_x + 6, target_y + 6,
                          path_composition);
            }
            if (node->kind > 1) {
                continue;
            }
            const bool secret_level = node->kind == 1;
            const int icon_offset = secret_level ? 2 : 0;
            const auto archive_level = static_cast<std::size_t>(node->value);
            const bool all_collected =
                archive_level < frame.world_level_special_collected_counts.size() &&
                archive_level < frame.world_level_special_collectible_totals.size() &&
                frame.world_level_special_collected_counts[archive_level] ==
                    frame.world_level_special_collectible_totals[archive_level];
            if (all_collected) {
                draw_map_frame(map_icons, secret_level ? 18u : 17u,
                               node_x + icon_offset, node_y + icon_offset);
            }
            const std::size_t node_composition =
                secret_level ? 9u : node->link_count > 2 ? 13u : 0u;
            draw_map_frame(map_icons, node_composition,
                           node_x + icon_offset, node_y + icon_offset);
            constexpr std::array<std::uint8_t, 3> treasure_levels{8, 9, 10};
            constexpr std::array<std::size_t, 3> treasure_entries{3, 2, 1};
            if (node->value == treasure_levels[world]) {
                draw_map_frame(find_sprite_blob(frame, "mmv.f", treasure_entries[world]),
                               0, node_x - 8, node_y - 8);
            }
        }
    }
    if (menu.level_index < map.nodes.size()) {
        const auto& selected = map.nodes[menu.level_index];
        const auto [node_x, node_y] = point_for(selected.x, selected.y);
        blit_anchored(surface, cached_composition(
                          map_icons, menu.world_map_facing_left ? 7u : 6u, 0),
                      node_x + 6, node_y + 6);
    }
    surface.fill(0, 282, 240, 23, status_bars[world]);
    surface.fill(0, 282, 240, 2, 0xFF1C251Eu);
    blit_anchored(surface, cached_composition(map_icons, 12, 0), 11, 284);
    blit_anchored(surface, cached_composition(map_icons, 11, 0), 80, 285);
    blit_anchored(surface, cached_composition(map_icons, 10, 0), 155, 285);
    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    original_text(hdc, frame, viewport, RECT{38, 285, 75, 304}, std::to_wstring(menu.player_lives), RGB(255, 251, 211), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    original_text(hdc, frame, viewport, RECT{99, 285, 151, 304}, std::to_wstring(menu.total_collected), RGB(255, 251, 211), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    original_text(hdc, frame, viewport, RECT{174, 285, 225, 304}, std::to_wstring(menu.total_special_collected), RGB(255, 251, 211), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    const bool secret_level = menu.level_index < map.nodes.size() && map.nodes[menu.level_index].kind == 1;
    std::size_t display_level = menu.archive_level_index + 1;
    if (secret_level) {
        display_level = 0;
        for (const auto& node : map.nodes) {
            if (node.kind == 1 && node.value <= menu.archive_level_index) {
                ++display_level;
            }
        }
    }
    auto level_label = localized(frame, secret_level ? 62 : 66,
        secret_level ? L"Secret stage %U" : L"Stage %U");
    if (const auto number = level_label.find(L"%U"); number != std::wstring::npos) {
        level_label.replace(number, 2, std::to_wstring(display_level));
    }
    original_text(hdc, frame, viewport, RECT{12, 304, 228, 319}, level_label, RGB(255, 245, 204));
}

void draw_level_preview(HDC hdc, const RECT& client, const dr::FrameState& frame, const dr::WorldLevel& level) {
    const auto& menu = frame.menu;
    draw_brand(hdc, client, frame,
        localized_ui(frame, L"Level preview", L"Pamja e etap\u00EBs", L"\u5173\u5361\u9884\u89C8", L"\u95DC\u5361\u9810\u89BD"));
    const auto summary = dr::summarize_world_level(level);
    RECT info{8, 64, 232, 140};
    fill_rect(hdc, info, kPanelColor);
    stroke_rect(hdc, info, kPanelEdgeColor);
    auto stage = localized(frame, 66, L"Stage %U");
    if (const auto number = stage.find(L"%U"); number != std::wstring::npos) {
        stage.replace(number, 2, std::to_wstring(menu.archive_level_index + 1));
    }
    draw_game_text(hdc, frame, RECT{16, 68, 224, 86}, stage,
        kAccentColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_game_text(hdc, frame, RECT{16, 88, 224, 104},
        std::to_wstring(level.width) + L" x " + std::to_wstring(level.height),
        kTextColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_game_text(hdc, frame, RECT{16, 104, 224, 120},
        localized(frame, 19, L"Diamonds") + L"  " + std::to_wstring(summary.collectible_tiles),
        kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_game_text(hdc, frame, RECT{16, 120, 224, 136},
        localized_ui(frame, L"Markers", L"Shenjat", L"\u6807\u8BB0", L"\u6A19\u8A18") +
            L"  " + std::to_wstring(summary.marker_tiles),
        kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_menu_item(hdc, frame, 16, 248, 208, localized(frame, 16, L"Continue"), menu.selected_item == 0);
    draw_menu_item(hdc, frame, 16, 276, 208, localized(frame, 3, L"Back"), menu.selected_item == 1);

    RECT preview{8, 146, 232, 242};
    fill_rect(hdc, preview, RGB(12, 20, 28));
    stroke_rect(hdc, preview, kPanelEdgeColor);
    draw_game_text(hdc, frame, RECT{preview.left, preview.top + 4, preview.right, preview.top + 20},
        localized_ui(frame, L"Original map", L"Harta origjinale", L"\u539F\u7248\u5730\u56FE", L"\u539F\u7248\u5730\u5716"), kMutedTextColor);
    const int map_width = preview.right - preview.left - 12;
    const int map_height = preview.bottom - preview.top - 26;
    const int cell_width = std::max(1, map_width / std::max(1, static_cast<int>(level.width)));
    const int cell_height = std::max(1, map_height / std::max(1, static_cast<int>(level.height)));
    const int cell = std::min({4, cell_width, cell_height});
    const int board_width = std::min(map_width, cell * level.width);
    const int board_height = std::min(map_height, cell * level.height);
    const int left = preview.left + (preview.right - preview.left - board_width) / 2;
    const int top = preview.top + 22 + (map_height - board_height) / 2;
    // Resample large levels into the preview instead of drawing outside it.
    const int saved_dc = SaveDC(hdc);
    IntersectClipRect(hdc, left, top, left + board_width, top + board_height);
    for (std::uint16_t y = 0; y < level.height; ++y) {
        for (std::uint16_t x = 0; x < level.width; ++x) {
            const auto tile = level.base_tiles[static_cast<std::size_t>(x) + static_cast<std::size_t>(y) * level.width];
            const COLORREF color = tile == 255 ? RGB(16, 23, 31) : tile == 2 ? RGB(230, 180, 68) : tile == 10 ? RGB(88, 127, 128) : tile < 3 ? RGB(72, 113, 116) : RGB(47, 72, 83);
            RECT tile_rect{
                left + x * board_width / level.width,
                top + y * board_height / level.height,
                left + (x + 1) * board_width / level.width,
                top + (y + 1) * board_height / level.height};
            fill_rect(hdc, tile_rect, color);
        }
    }
    if (saved_dc != 0) {
        RestoreDC(hdc, saved_dc);
    }
}

void draw_overlay_menu(HDC hdc, const RECT&, const dr::FrameState& frame) {
    RECT overlay{12, 52, 228, 268};
    fill_rect(hdc, overlay, RGB(23, 33, 42));
    stroke_rect(hdc, overlay, kAccentColor);
    draw_game_text(hdc, frame, RECT{overlay.left, overlay.top + 8, overlay.right, overlay.top + 28},
        localized_ui(frame, L"Paused", L"Pushim", L"\u5DF2\u6682\u505C", L"\u5DF2\u66AB\u505C"), kAccentColor);
    constexpr std::array<std::size_t, 6> indices{50, 49, 18, 28, 36, 22};
    constexpr std::array<std::wstring_view, 6> fallbacks{
        L"Resume", L"Restart", L"Help", L"Go to map", L"Main menu", L"Exit"};
    for (std::size_t index = 0; index < indices.size(); ++index) {
        draw_menu_item(hdc, frame,
            overlay.left + 8,
            overlay.top + 36 + static_cast<int>(index) * 28,
            200,
            localized(frame, indices[index], fallbacks[index]),
            frame.menu.selected_item == index);
    }
}

void draw_help_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    draw_brand(hdc, client, frame, localized(frame, 18, L"Help"));
    RECT panel{8, 64, 232, 286};
    fill_rect(hdc, panel, kPanelColor);
    stroke_rect(hdc, panel, kPanelEdgeColor);
    const std::array<std::size_t, 4> help_indices{29, 37, 38, 67};
    constexpr std::array<std::wstring_view, 4> help_fallbacks{
        L"How to move:", L"4, 6 to move left or right.",
        L"2, 8 to climb up or down.", L"Press * to reset and lose a life."};
    int y = panel.top + 12;
    for (std::size_t line_index = 0; line_index < help_indices.size(); ++line_index) {
        const auto index = help_indices[line_index];
        const auto message = localized(frame, index, help_fallbacks[line_index]);
        const int height = std::max(14L, measure_game_text(hdc, frame, message, 200,
            1, DT_LEFT | DT_WORDBREAK).cy);
        RECT line{panel.left + 12, y, panel.right - 12, std::min(y + height, 280)};
        draw_game_text(hdc, frame, line, message,
            kTextColor, 1, DT_LEFT | DT_WORDBREAK);
        y += height + 12;
    }
    draw_footer(hdc, client, frame, localized(frame, 3, L"Back") + L"  Esc / Enter");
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

void draw_confirmation(HDC hdc, const RECT&, const dr::FrameState& frame) {
    RECT overlay{12, 100, 228, 220};
    fill_rect(hdc, overlay, RGB(23, 33, 42));
    stroke_rect(hdc, overlay, kAccentColor);
    RECT prompt{20, 112, 220, 176};
    draw_game_text(hdc, frame, prompt,
        localized(frame, confirmation_prompt_index(frame.menu.confirmation_action), L"Are you sure?"),
        kTextColor, 1, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    draw_menu_item(hdc, frame, 20, 184, 96,
        localized(frame, 24, L"No"), frame.menu.selected_item == 0);
    draw_menu_item(hdc, frame, 124, 184, 96,
        localized(frame, 25, L"Yes"), frame.menu.selected_item == 1);
}

void draw_result_overlay(HDC hdc, const RECT&, const FrameState& frame,
                         const std::wstring& title, const std::wstring& prompt) {
    RECT overlay{12, 104, 228, 216};
    fill_rect(hdc, overlay, RGB(23, 33, 42));
    stroke_rect(hdc, overlay, kAccentColor);
    draw_game_text(hdc, frame, RECT{20, 120, 220, 148},
                  title, kAccentColor);
    draw_game_text(hdc, frame, RECT{20, 156, 220, 204},
                  prompt, kTextColor, 1, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
}

class BufferedCanvas final {
public:
    BufferedCanvas(HDC reference, int width, int height)
        : dc_(CreateCompatibleDC(reference)),
          bitmap_(CreateCompatibleBitmap(reference, width, height)) {
        if (dc_ != nullptr && bitmap_ != nullptr) {
            previous_ = SelectObject(dc_, bitmap_);
        }
    }

    ~BufferedCanvas() {
        if (ready()) {
            SelectObject(dc_, previous_);
        }
        if (bitmap_ != nullptr) {
            DeleteObject(bitmap_);
        }
        if (dc_ != nullptr) {
            DeleteDC(dc_);
        }
    }

    BufferedCanvas(const BufferedCanvas&) = delete;
    BufferedCanvas& operator=(const BufferedCanvas&) = delete;

    [[nodiscard]] HDC get() const { return ready() ? dc_ : nullptr; }

private:
    [[nodiscard]] bool ready() const {
        return previous_ != nullptr && previous_ != HGDI_ERROR;
    }

    HDC dc_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ previous_ = nullptr;
};

}  // namespace

namespace render {

CanvasViewport game_canvas_viewport(const RECT& client) {
    int width = std::max(1L, client.right - client.left);
    int height = std::max(1L, client.bottom - client.top);
#ifdef _DEBUG
    // Tools occupy shell space, never pixels of the original game canvas.
    if (width >= 480) {
        width -= 220;
    } else {
        height = std::max(1, height - 64);
    }
#endif
    const int integer_scale = std::min(width / CanvasViewport::kWidth,
                                       height / CanvasViewport::kHeight);
    int output_width = CanvasViewport::kWidth * integer_scale;
    int output_height = CanvasViewport::kHeight * integer_scale;
    if (integer_scale == 0) {
        // Tiny work areas still show the whole logical frame at its aspect ratio.
        if (static_cast<std::int64_t>(width) * CanvasViewport::kHeight <=
            static_cast<std::int64_t>(height) * CanvasViewport::kWidth) {
            output_width = width;
            output_height = std::max(1, width * CanvasViewport::kHeight / CanvasViewport::kWidth);
        } else {
            output_height = height;
            output_width = std::max(1, height * CanvasViewport::kWidth / CanvasViewport::kHeight);
        }
    }
    const int left = client.left + (width - output_width) / 2;
    const int top = client.top + (height - output_height) / 2;
    return {RECT{left, top, left + output_width, top + output_height}};
}

std::optional<POINT> canvas_point(const RECT& client, POINT physical) {
    const auto viewport = game_canvas_viewport(client);
    if (!PtInRect(&viewport.bounds, physical)) {
        return std::nullopt;
    }
    return POINT{
        static_cast<LONG>(static_cast<std::int64_t>(physical.x - viewport.bounds.left) *
            CanvasViewport::kWidth / (viewport.bounds.right - viewport.bounds.left)),
        static_cast<LONG>(static_cast<std::int64_t>(physical.y - viewport.bounds.top) *
            CanvasViewport::kHeight / (viewport.bounds.bottom - viewport.bounds.top))};
}

std::wstring asset_browser_title(const dr::FrameState& frame, const AssetBrowserView& browser) {
    const auto& packs = frame.sprite_packs;
    if (packs.empty()) {
        return L"Diamond Rush Port | asset browser | no sprite packs";
    }
    const auto& pack = packs[browser.pack_index];
    return L"Diamond Rush Port | asset browser | " + widen_ascii(pack.file_name) +
        L" entry " + std::to_wstring(browser.entry_index);
}

void paint_asset_browser(HDC hdc, const RECT& client, const dr::FrameState& frame, const AssetBrowserView& browser) {
    fill_rect(hdc, client, RGB(15, 19, 22));
    const auto& packs = frame.sprite_packs;
    text_at(hdc, 28, 24, L"ORIGINAL SPRITE ASSETS", kTextColor);
    if (packs.empty()) {
        text_at(hdc, 28, 70, L"No sprite packs decoded", RGB(232, 104, 91));
        return;
    }

    const auto& pack = packs[browser.pack_index];
    const auto& entry = pack.entries[browser.entry_index];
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
        std::to_wstring(browser.pack_index + 1) + L"/" + std::to_wstring(packs.size()));
    label(L"Entry", std::to_wstring(browser.entry_index) + L"  " +
        std::to_wstring(entry.byte_size) + L" bytes");
    if (!entry.blob) {
        label(L"Decode error", widen_ascii(entry.error));
        return;
    }

    const auto& blob = *entry.blob;
    if (!entry.error.empty()) {
        label(L"Compatibility", widen_ascii(entry.error));
    }
    const auto module_count = blob.modules_by_palette[browser.palette_index].size();
    label(L"Palette", std::to_wstring(browser.palette_index) + L" / " +
        std::to_wstring(blob.palette_count));
    label(L"Format / codec", std::to_wstring(blob.palette_format) + L" / " +
        std::to_wstring(blob.pixel_codec));
    label(L"View", browser.compositions ? L"Composition" : L"Module");
    label(L"Index", std::to_wstring(browser.item_index) + L" / " +
        std::to_wstring(browser.compositions ? blob.compositions.size() : module_count));

    std::optional<dr::DecodedImage> composition_image;
    const dr::DecodedImage* image = nullptr;
    std::string render_error;
    if (browser.compositions) {
        composition_image = dr::render_sprite_composition(
            blob, browser.item_index, browser.palette_index, render_error);
        if (composition_image) {
            image = &*composition_image;
        }
    } else if (browser.item_index < module_count) {
        image = &blob.modules_by_palette[browser.palette_index][browser.item_index];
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

void paint_frame(HDC hdc, const RECT& client, HFONT ui_font, const dr::FrameState& frame, const AssetBrowserView& browser) {
    const int width = std::max(1L, client.right - client.left);
    const int height = std::max(1L, client.bottom - client.top);
    BufferedCanvas back_buffer(hdc, width, height);
    const HDC output = back_buffer.get() != nullptr ? back_buffer.get() : hdc;
    fill_rect(output, client, RGB(7, 9, 10));
    BufferedCanvas logical_canvas(hdc, CanvasViewport::kWidth, CanvasViewport::kHeight);
    const HDC target = browser.active ? output : logical_canvas.get();
    if (target == nullptr) {
        BitBlt(hdc, client.left, client.top, width, height, output, 0, 0, SRCCOPY);
        return;
    }
    const RECT rect = browser.active ? client
        : RECT{0, 0, CanvasViewport::kWidth, CanvasViewport::kHeight};
    const auto previous_font = SelectObject(
        target,
        ui_font != nullptr ? ui_font : GetStockObject(DEFAULT_GUI_FONT));

    const COLORREF clear = to_colorref(frame.clear_color);
    HBRUSH brush = CreateSolidBrush(clear);
    FillRect(target, &rect, brush);
    DeleteObject(brush);

    SetBkMode(target, TRANSPARENT);
    if (browser.active) {
        paint_asset_browser(target, rect, frame, browser);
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
                    : frame.first_level.value();
                draw_level_preview(target, rect, frame, level);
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
            draw_result_overlay(target, rect, frame, localized(frame, 14, L"Complete!"),
                localized(frame, 28, L"Go to map") + L"  Enter");
            break;
        case dr::ScreenState::GameOver:
            draw_game_screen(target, rect, frame);
            draw_result_overlay(target, rect, frame, localized(frame, 26, L"Game over"),
                localized(frame, 49, L"Restart") + L"  Enter / Esc");
            break;
        case dr::ScreenState::Help:
            draw_help_screen(target, rect, frame);
            break;
        case dr::ScreenState::Confirm:
            if (frame.active_level) {
                draw_game_screen(target, rect, frame);
            } else {
                draw_brand(target, rect, frame, localized(frame, 36, L"Main menu"));
            }
            draw_confirmation(target, rect, frame);
            break;
        case dr::ScreenState::Options:
            draw_brand(target, rect, frame,
                localized_ui(frame, L"Options", L"Cil\u00EBsimet", L"\u8BBE\u7F6E", L"\u8A2D\u5B9A"));
            break;
        }
    }

    if (!browser.active && frame.menu.screen == dr::ScreenState::Options) {
        RECT options{8, 68, 232, 280};
        fill_rect(target, options, RGB(23, 33, 42));
        stroke_rect(target, options, kAccentColor);
        draw_menu_item(target, frame, 16, 80, 208,
            localized_ui(frame, L"Sound", L"Tingulli", L"\u58F0\u97F3", L"\u8072\u97F3"),
            frame.menu.selected_item == 0);
        draw_game_text(target, frame,
            RECT{128, 80, 216, 106},
            localized(frame, frame.menu.sound_enabled ? 43 : 42,
                frame.menu.sound_enabled ? L"On" : L"Off"), kTextColor,
            1, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        draw_menu_item(target, frame, 16, 120, 208,
            localized_ui(frame, L"MIDI voice", L"Z\u00EBri MIDI", L"MIDI \u97F3\u8272", L"MIDI \u97F3\u8272"),
            frame.menu.selected_item == 1);
        draw_game_text(target, frame,
            RECT{40, 148, 216, 168},
            frame.menu.midi_voice == 0 ? L"3110c Firmware" : L"Lloyd Bank", kTextColor,
            1, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        draw_menu_item(target, frame, 16, 180, 208,
            localized_ui(frame, L"Language", L"Gjuha", L"\u8BED\u8A00", L"\u8A9E\u8A00"),
            frame.menu.selected_item == 2);
        const auto language_name = frame.menu.language_index < frame.available_languages.size()
            ? widen_utf8(frame.available_languages[frame.menu.language_index].display_name)
            : L"English";
        draw_game_text(target, frame,
            RECT{40, 208, 216, 228},
            language_name, kTextColor, 1, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        draw_menu_item(target, frame, 16, 240, 208,
            localized(frame, 3, L"Back"), frame.menu.selected_item == 3);
    }
    if (!browser.active) {
        draw_global_notice(target, rect, frame);
    }

    if (previous_font != nullptr) {
        SelectObject(target, previous_font);
    }
    if (!browser.active) {
        const auto viewport = game_canvas_viewport(client);
        const int previous_mode = SetStretchBltMode(output, COLORONCOLOR);
        StretchBlt(output, viewport.bounds.left, viewport.bounds.top,
            viewport.bounds.right - viewport.bounds.left,
            viewport.bounds.bottom - viewport.bounds.top,
            target, 0, 0, CanvasViewport::kWidth, CanvasViewport::kHeight, SRCCOPY);
        SetStretchBltMode(output, previous_mode);
#ifdef _DEBUG
        if (frame.active_level && (frame.menu.screen == ScreenState::Game ||
            frame.menu.screen == ScreenState::Pause ||
            frame.menu.screen == ScreenState::LevelComplete ||
            frame.menu.screen == ScreenState::GameOver ||
            frame.menu.screen == ScreenState::Confirm)) {
            const auto old_debug_font = SelectObject(output,
                ui_font != nullptr ? ui_font : GetStockObject(DEFAULT_GUI_FONT));
            SetBkMode(output, TRANSPARENT);
            draw_game_debug_panel(output, client, frame);
            if (old_debug_font != nullptr) {
                SelectObject(output, old_debug_font);
            }
        }
#endif
    }
    if (output != hdc) {
        BitBlt(hdc, client.left, client.top, width, height, output, 0, 0, SRCCOPY);
    }

}

}  // namespace render

}  // namespace dr::win
