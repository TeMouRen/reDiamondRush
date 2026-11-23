#include "render/win_render_private.hpp"

#include "world/chest_rules.hpp"
#include "player/animation_rules.hpp"
#include "render/animation_timing.hpp"
#include "render/board_layers.hpp"
#include "text/map_counter_font.hpp"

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
    std::size_t index) {
    if (index < frame.localized_text.size()) {
        return widen_utf8(frame.localized_text[index]);
    }
    return {};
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

std::wstring level_label(const FrameState& frame) {
    const auto& menu = frame.menu;
    const auto& map = frame.active_map;
    const bool secret = map && menu.level_index < map->nodes.size() &&
        map->nodes[menu.level_index].kind == 1;
    const auto number = secret ? static_cast<std::size_t>(std::count_if(map->nodes.begin(),
        map->nodes.end(), [&](const auto& n) { return n.kind == 1 && n.value <= menu.archive_level_index; }))
        : menu.archive_level_index + 1;
    auto label = localized(frame, secret ? 62 : 66);
    if (const auto pos = label.find(L"%U"); pos != std::wstring::npos) {
        label.replace(pos, 2, std::to_wstring(number));
    }
    return label;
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
    UINT format = DT_CENTER | DT_VCENTER | DT_SINGLELINE,
    GameTextStyle style = GameTextStyle::Normal) {
    const RECT physical{
        viewport.left + logical_rect.left * viewport.scale,
        viewport.top + logical_rect.top * viewport.scale,
        viewport.left + logical_rect.right * viewport.scale,
        viewport.top + logical_rect.bottom * viewport.scale};
    draw_game_text(hdc, frame, physical, value, color, viewport.scale, format, style);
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

void draw_seal_backdrop(SoftwareSurface& surface, const FrameState& frame, int offset_y) {
    const auto* floor = find_sprite_blob(frame, "0.f", 3);
    if (floor != nullptr && !floor->modules_by_palette.empty() &&
        !floor->modules_by_palette[0].empty()) {
        const auto& tile = floor->modules_by_palette[0][0];
        for (int y = (offset_y > 0 ? offset_y - tile.height : offset_y);
             y < kOriginalMenuHeight; y += tile.height) {
            for (int x = 0; x < kOriginalMenuWidth; x += tile.width) {
                surface.blit(tile, x, y);
            }
        }
    }
    blit_anchored(surface, cached_composition(find_sprite_blob(frame, "mmv.f", 0), 0, 0),
                  60, 76 + offset_y);
}

void draw_seal_treasure(SoftwareSurface& surface, const FrameState& frame,
                        std::size_t world, int center_x, int center_y) {
    // The three gem compositions share the original 28x27 bounds.
    blit_anchored(surface, cached_composition(find_sprite_blob(frame, "mmv.f", 3 - world), 0, 0),
                  center_x - 14, center_y - 13);
}

void draw_brand(HDC hdc, const RECT& client, const FrameState& frame, const std::wstring& section) {
    draw_game_text(hdc, frame, RECT{12, 10, client.right - 12, 28},
        widen_utf8(frame.game_name), kTextColor, 1, DT_LEFT | DT_SINGLELINE);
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
            localized(frame, 46), RGB(255, 247, 205));
    }
}

void draw_main_menu(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    const auto& menu = frame.menu;
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFFCB7D12u);
    draw_original_splash(surface, frame, false);
    struct MenuLine final {
        std::size_t id;
        std::wstring label;
        int half_width = 0;
    };
    const bool quitting = menu.screen == ScreenState::Confirm;
    std::vector<MenuLine> lines;
    if (quitting) {
        lines = {{0, localized(frame, 24)}, {1, localized(frame, 25)}};
    } else {
        lines = {{0, localized(frame, 16)}, {1, localized(frame, 40)},
            {2, localized(frame, 18)}, {4, localized(frame, 22)}};
    }
    const std::size_t first = !quitting && !menu.save_ready ? 1 : 0;
    const int visible_rows = static_cast<int>(lines.size() - first);
    const auto viewport = original_menu_viewport(client);
    const bool chinese = uses_chinese_font(frame);
    int row_step = chinese ? 1 : 15;
    for (std::size_t index = first; index < lines.size(); ++index) {
        auto& line = lines[index];
        const auto size = measure_game_text(hdc, frame, line.label, kOriginalMenuWidth,
            1, DT_SINGLELINE, GameTextStyle::MenuMedium);
        row_step = std::max(row_step, static_cast<int>(size.cy) + (chinese ? 1 : -1));
        line.half_width = static_cast<int>(size.cx) / 2;
    }
    const int first_y = kOriginalMenuHeight - (visible_rows + 1) * row_step - 3;
    const int panel_bottom = kOriginalMenuHeight - row_step;
    constexpr int center_x = kOriginalMenuWidth / 2;
    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    const auto* pattern = cached_composition(controls, 4, 0);
    if (quitting) {
        // method_152: the question has a separate stippled strip above the choices.
        const int anchor = first_y - 22;
        for (int y = anchor - 9; y < anchor + 13; ++y) {
            blit_anchored(surface, pattern, y % 2, y);
        }
        surface.fill(0, anchor - 11, kOriginalMenuWidth, 1, 0xFF000000u);
        surface.fill(0, anchor - 10, kOriginalMenuWidth, 1, 0xFFFFFFFFu);
        surface.fill(0, anchor + 13, kOriginalMenuWidth, 1, 0xFF000000u);
        surface.fill(0, anchor + 14, kOriginalMenuWidth, 1, 0xFFFFFFFFu);
    }
    for (int y = first_y - 1; y < panel_bottom; ++y) {
        blit_anchored(surface, pattern, y % 2, y);
    }
    surface.fill(0, first_y - 3, kOriginalMenuWidth, 1, 0xFF000000u);
    surface.fill(0, first_y - 2, kOriginalMenuWidth, 1, 0xFFFFFFFFu);
    surface.fill(0, panel_bottom, kOriginalMenuWidth, 1, 0xFF000000u);
    surface.fill(0, panel_bottom + 1, kOriginalMenuWidth, 1, 0xFFFFFFFFu);
    blit_anchored(surface, cached_composition(controls, 3, 0), 2, 308);
    for (std::size_t index = first; index < lines.size(); ++index) {
        const auto& line = lines[index];
        if (menu.selected_item != line.id) {
            continue;
        }
        const int y = first_y + static_cast<int>(index - first) * row_step;
        surface.fill(0, y, kOriginalMenuWidth, row_step + 1, 0xFFCE9B00u);
        const int diamond_offset = line.half_width + 8;
        const int center_y = y + row_step / 2;
        const auto* diamond = cached_composition(controls, 2, 0);
        blit_anchored(surface, diamond, center_x - diamond_offset, center_y);
        blit_anchored(surface, diamond, center_x + diamond_offset, center_y);
    }
    present_original_menu(hdc, client, surface, viewport);
    if (quitting) {
        original_text(hdc, frame, viewport,
            RECT{0, first_y - 32, kOriginalMenuWidth, first_y - 6}, localized(frame, 23),
            RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE, GameTextStyle::MenuMedium);
    }
    for (std::size_t index = first; index < lines.size(); ++index) {
        const auto& line = lines[index];
        const int y = first_y + static_cast<int>(index - first) * row_step;
        // MIDP draws at row center + 1, then the font wrapper subtracts 12.
        const int text_y = chinese ? y + row_step / 2 - 11 : y;
        original_text(hdc, frame, viewport,
            RECT{0, text_y, kOriginalMenuWidth, y + row_step}, line.label,
            RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE | (chinese ? 0 : DT_VCENTER),
            GameTextStyle::MenuMedium);
    }
}

void draw_world_select(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    const auto& menu = frame.menu;
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFF0B392Bu);
    draw_seal_backdrop(surface, frame);
    const auto* shop_icon = find_sprite_blob(frame, "ms.f", 0);
    blit_anchored(surface, cached_composition(shop_icon, 11, 0), 144, 159);
    const auto* wheel = find_sprite_blob(frame, "mmv.f", 0);
    for (std::size_t world = 0; world < 3; ++world) {
        if (menu.seal_destination_available(world)) {
            blit_anchored(surface, cached_composition(wheel, world + 1, 0), 60, 76);
        }
    }
    const auto& gem = menu.world_seal_gem;
    for (std::size_t world = 0; world < kSealGemPositions.size(); ++world) {
        if ((menu.world_treasure_mask & (1u << world)) != 0 && (!gem || gem->world != world)) {
            const auto [x, y] = kSealGemPositions[world];
            draw_seal_treasure(surface, frame, world, x, y);
        }
    }
    const auto viewport = original_menu_viewport(client);
    constexpr auto font = GameTextStyle::StorySmall;
    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    blit_anchored(surface, cached_composition(controls, 3, 0), 2, 308);
    blit_anchored(surface, cached_composition(controls, 0, 0), 223, 308);
    constexpr COLORREF white = RGB(255, 255, 255);
    const auto draw_back_label = [&] {
        original_text(hdc, frame, viewport, RECT{0, 302, 218, 320}, localized(frame, 36), white,
            DT_RIGHT | DT_SINGLELINE, font);
    };
    if (gem) {
        const auto [x, y] = kSealGemPositions[gem->world];
        const int age = static_cast<int>(menu.visual_tick - gem->started_at);
        const int steps = std::min(age, gem->flash_start()) + 1;
        draw_seal_treasure(surface, frame, gem->world,
            std::min(x, gem->start + steps * gem->x_step),
            std::min(y, gem->start + steps * gem->y_step));
        const int flash = age - gem->flash_start();
        const bool flashing = flash >= 0 && flash < gem->flash_ticks && flash % 2 == 1;
        if (flashing) {
            surface.fill(0, 0, kOriginalMenuWidth, kOriginalMenuHeight, 838860u * flash);
        } else if (age >= gem->sparkle_start()) {
            blit_anchored(surface, cached_animation_frame(find_sprite_blob(frame, "cm.f", 7),
                gem->sparkle_animation, age - gem->sparkle_start(), 0), x - 12, y - 12);
        }
        present_original_menu(hdc, client, surface, viewport);
        if (!flashing) draw_back_label();
        return;
    }
    const auto selected = std::min<std::size_t>(menu.selected_item, 3);
    auto prompt_selection = selected;
    const auto* pointer = find_sprite_blob(frame, "mmv.f", 4);
    auto pointer_position = dr::kSealPointerOffsets[selected];
    if (menu.world_seal_pointer_move) {
        const auto& move = *menu.world_seal_pointer_move;
        const auto age = menu.visual_tick - move.started_at;
        if (age < 8) {
            prompt_selection = move.from;
            const auto [start_x, start_y] = dr::kSealPointerOffsets[move.from];
            const auto [target_x, target_y] = dr::kSealPointerOffsets[move.to];
            pointer_position = {start_x, start_y};
            for (int step = 0; step < static_cast<int>(age); ++step) {
                const int remaining = 8 - step;
                pointer_position.first += (target_x - pointer_position.first) / remaining;
                pointer_position.second += (target_y - pointer_position.second) / remaining;
            }
        }
    }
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
        120 + pointer_position.first,
        136 + pointer_position.second);
    constexpr std::array<std::size_t, 4> destination_ids{1, 4, 64, 63};
    std::wstring action;
    if (menu.seal_destination_available(prompt_selection)) {
        action = localized(frame, 45);
    } else {
        auto currency = localized(frame, 48);
        CharLowerBuffW(currency.data(), static_cast<DWORD>(currency.size()));
        action = std::to_wstring(menu.seal_requirements[prompt_selection]) + L" " + currency;
    }
    const auto prompt = action + L" " + localized(frame, 77) + L"\n" +
        localized(frame, destination_ids[prompt_selection]);
    constexpr UINT format = DT_CENTER | DT_WORDBREAK;
    const auto size = measure_game_text(hdc, frame, prompt, 220, 1, format, font);
    const auto line_height = measure_game_text(hdc, frame, L"5", 220, 1, DT_SINGLELINE, font).cy;
    // method_125 centers the measured lines at x=120, with the first line anchored at y=240.
    draw_framed_panel(surface, find_sprite_blob(frame, "demoui.f", 0), 0, {0, 0},
        (240 - size.cx) / 2 - 3, 240 - line_height / 2 - 3, size.cx + 6, size.cy + 5,
        0xFF6C490Bu);
    present_original_menu(hdc, client, surface, viewport);
    original_text(hdc, frame, viewport, RECT{10, 228, 230, 302}, prompt, white, format, font);
    draw_back_label();
}

void draw_shop_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    const auto& menu = frame.menu;
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFF2A1608u);
    draw_seal_backdrop(surface, frame);
    const auto* map_icons = find_sprite_blob(frame, "ms.f", 0);
    const auto* stipple = cached_composition(map_icons, 16, 0);
    for (int y = 0; y < kOriginalMenuHeight; y += 24) {
        for (int x = 0; x < kOriginalMenuWidth; x += 24) {
            blit_anchored(surface, stipple, x, y);
        }
    }

    const auto title = localized(frame, 63);
    const int title_height = measure_game_text(hdc, frame, title, 240, 1,
        DT_SINGLELINE, GameTextStyle::MenuMedium).cy;
    surface.fill(0, 0, 240, title_height, 0xFF000000u);
    surface.fill(0, title_height, 240, 1, 0xFFFFFFFFu);
    const auto* border = find_sprite_blob(frame, "demoui.f", 0);
    constexpr std::uint32_t panel_color = 0xFF4A3408u;
    // method_344 adds 15 to the supplied y and 2 to the interior height.
    draw_framed_panel(surface, border, 0, {0, 0}, 10, 50, 220, 92, panel_color);
    draw_framed_panel(surface, border, 0, {0, 0}, 10, 170, 220, 72, panel_color);

    const auto selected = std::min<std::size_t>(menu.selected_item, 3);
    blit_anchored(
        surface,
        cached_composition(map_icons, 14, 0),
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
            const bool filled = segment < static_cast<int>(menu.shop_preview_max_health);
            const auto module = filled ? 15u : 13u;
            surface.blit(modules[module], x, 175);
            x += modules[module].width;
        }
        surface.blit(modules[17], x, 175);
    }

    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    blit_anchored(surface, cached_composition(controls, 3, 0), 2, 308);
    blit_anchored(surface, cached_composition(controls, 0, 0), 223, 308);

    const auto prefix = localized(frame, 125);
    const auto balance = std::to_wstring(menu.shop_balance);
    const auto currency = localized(frame, 19);
    const auto body_style = GameTextStyle::StorySmall;
    const bool chinese = uses_chinese_font(frame);
    int balance_left = 0;
    int currency_left = 0;
    if (chinese) {
        const auto prefix_width = measure_game_text(hdc, frame, prefix, 240, 1, DT_SINGLELINE, body_style).cx;
        const auto currency_width = measure_game_text(hdc, frame, currency, 240, 1, DT_SINGLELINE, body_style).cx;
        constexpr int space = 4;
        balance_left = (240 - prefix_width - currency_width - map_counter_width(balance) - 2 * space) / 2;
        const int digits_left = balance_left + prefix_width + space;
        draw_map_counter(surface, digits_left, 253, balance);
        currency_left = digits_left + map_counter_width(balance) + space;
    }

    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    constexpr COLORREF white = RGB(255, 255, 255);
    original_text(hdc, frame, viewport, RECT{0, -3, 240, title_height}, title, white,
        DT_CENTER | DT_SINGLELINE, GameTextStyle::MenuMedium);
    for (std::size_t item = 0; item < 4; ++item) {
        const int y = 54 + static_cast<int>(item) * 20;
        original_text(hdc, frame, viewport, RECT{53, y, 228, y + 20},
            localized(frame, 120 + item), white, DT_LEFT | DT_SINGLELINE, body_style);
    }

    const auto message = localized(frame, menu.shop_message_text);
    const auto price = menu.shop_price < 0 ? message :
        localized(frame, 47) + L" " + std::to_wstring(menu.shop_price) + L"\n" + localized(frame, 27);
    original_text(hdc, frame, viewport, RECT{10, 198, 230, 241}, price, white,
        DT_CENTER | DT_WORDBREAK, body_style);
    if (menu.shop_price >= 0) {
        original_text(hdc, frame, viewport, RECT{20, 268, 220, 313}, message, white,
            DT_CENTER | DT_WORDBREAK, body_style);
    }
    if (chinese) {
        original_text(hdc, frame, viewport, RECT{balance_left, 248, 240, 268},
            prefix, white, DT_LEFT | DT_SINGLELINE, body_style);
        original_text(hdc, frame, viewport, RECT{currency_left, 248, 240, 268},
            currency, white, DT_LEFT | DT_SINGLELINE, body_style);
    } else {
        original_text(hdc, frame, viewport, RECT{0, 248, 240, 268},
            prefix + L" " + balance + L" " + currency, white, DT_CENTER | DT_SINGLELINE, body_style);
    }
}

void draw_global_notice(
    HDC hdc,
    const RECT& client,
    const dr::FrameState& frame) {
    if (!frame.menu.shop_purchase_notice) {
        return;
    }
    const auto message = localized(frame, 32);
    constexpr auto style = GameTextStyle::StorySmall;
    const auto measured = measure_game_text(hdc, frame, message, 220, 1, DT_WORDBREAK, style);
    const int text_width = std::clamp(static_cast<int>(measured.cx), 1, 220);
    const int text_height = std::max(1, static_cast<int>(measured.cy));
    const int x = (240 - text_width) / 2;
    const int y = (320 - text_height) / 2;
    // method_353 centers the text bounds first, then method_344 translates its panel.
    const int width = text_width + 12;
    const int height = text_height + 8;
    SoftwareSurface panel(width + 5, height + 5, 0xFF4A3408u);
    draw_framed_panel(panel, find_sprite_blob(frame, "demoui.f", 0), 0,
        {0, 0}, 2, 2, width, height, 0xFF4A3408u);
    const auto viewport = original_menu_viewport(client);
    panel.draw(hdc, viewport.left + (x - 8) * viewport.scale,
        viewport.top + (y + 10) * viewport.scale,
        panel.width() * viewport.scale, panel.height() * viewport.scale);
    original_text(hdc, frame, viewport, RECT{x, y + 14, x + text_width, y + 20 + text_height},
        message, RGB(255, 255, 255), DT_LEFT | DT_WORDBREAK, style);
}

// MIDP drawRoundRect(2, top, 236, height, 8, 8) includes the last row and column.
static void draw_map_bar(SoftwareSurface& surface, int top, int height,
                         std::uint32_t fill, std::uint32_t edge) {
    for (int row = 0; row <= height; ++row) {
        const int d = std::min(row, height - row);
        const int inset = d == 0 ? 3 : d < 3 ? 1 : 0;
        surface.fill(2 + inset, top + row, 237 - 2 * inset, 1, edge);
        if (d > 0) {
            const int inner = d == 1 ? 3 : inset + 1;
            surface.fill(2 + inner, top + row, 237 - 2 * inner, 1, fill);
        }
    }
}

void draw_level_select(HDC hdc, const RECT& client, const dr::FrameState& frame, const dr::WorldMap& map) {
    const auto& menu = frame.menu;
    const auto& move = menu.world_map_move;
    const auto* from = menu.level_index < map.nodes.size() ? &map.nodes[menu.level_index] : nullptr;
    const auto* to = move ? &map.nodes[move->destination] : nullptr;
    const int age = move ? static_cast<int>(menu.visual_tick - move->started_at) : 0;
    const bool unlocking = move && age < move->walk_start();
    const bool lighting_path = move && age < move->reveal_ticks();
    const auto path_endpoint_open = [&](const dr::WorldMapNode* node) {
        return !(unlocking && node == to) && frame.world_level_unlocked(node->value);
    };
    constexpr std::array<std::uint32_t, 3> backgrounds{0xFF0E5512u, 0xFF0D4351u, 0xFF4F818Eu};
    constexpr std::array<std::uint32_t, 3> status_bars{0xFF2F7B46u, 0xFF3D618Au, 0xFF38A1BDu};
    constexpr std::array<std::uint32_t, 3> bar_edges{0xFF83C42Au, 0xFF59A0D2u, 0xFF71F9FFu};
    constexpr std::array<std::size_t, 3> region_names{1, 4, 64};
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
        return std::pair<int, int>{37 + x * dr::WorldMapMove::grid_spacing,
                                 73 + y * dr::WorldMapMove::grid_spacing};
    };
    const auto draw_path = [&](int x, int y, int target_x, int target_y,
                               std::size_t composition, std::size_t bright,
                               int lit_dots, bool reverse) {
        const int step_x = target_x < x ? -1 : 1;
        const int step_y = target_y < y ? -1 : 1;
        const int dx = std::abs(target_x - x);
        const int dy = std::abs(target_y - y);
        constexpr int spacing = dr::WorldMapMove::dot_spacing;
        const int dots = (std::max(dx, dy) + 1) / spacing;
        int error = 0;
        int step = 1;
        // i.axVoid(): Bresenham with a strict error comparison, drawing
        // every eighth visited pixel starting from the source node centre.
        for (;;) {
            if (step % spacing == 0) {
                const int dot = step / spacing;
                const bool lit = (reverse ? dots + 1 - dot : dot) <= lit_dots;
                draw_map_frame(map_icons, lit ? bright : composition, x, y);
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
            const bool endpoint_open = path_endpoint_open(node);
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
                const bool target_open = path_endpoint_open(target);
                if (secret_path && !endpoint_open && !target_open) {
                    continue;
                }
                const bool path_unlocked = endpoint_open && target_open;
                const std::size_t bright = secret_path ? 8u : 2u;
                const std::size_t path_composition = path_unlocked ? bright : (secret_path ? 4u : 3u);
                const bool active_path = unlocking &&
                    ((node == from && target == to) || (node == to && target == from));
                constexpr int dot_ticks = dr::WorldMapMove::dot_ticks;
                const int lit_dots = active_path ? (age + dot_ticks - 1) / dot_ticks : 0;
                const auto [target_x, target_y] = point_for(target->x, target->y);
                draw_path(node_x + 6, node_y + 6, target_x + 6, target_y + 6,
                          path_composition, bright, lit_dots, node == to);
            }
            const bool secret_level = node->kind == 1;
            const bool unlocked = endpoint_open || (node == to && !lighting_path);
            if (node->kind > 1 || (secret_level && !unlocked && node != to)) {
                continue;
            }
            const int icon_offset = secret_level ? 2 : 0;
            const auto archive_level = static_cast<std::size_t>(node->value);
            const bool all_collected =
                archive_level < frame.world_level_special_collected_counts.size() &&
                archive_level < frame.world_level_special_collectible_totals.size() &&
                frame.world_level_special_collected_counts[archive_level] ==
                    frame.world_level_special_collectible_totals[archive_level];
            if (unlocked && all_collected) {
                draw_map_frame(map_icons, secret_level ? 18u : 17u,
                               node_x + icon_offset, node_y + icon_offset);
            }
            const std::size_t node_composition =
                secret_level ? (unlocked ? 9u : 5u) : !unlocked ? 1u : node->link_count > 2 ? 13u : 0u;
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
    const auto region = localized(frame, region_names[world]);
    const int font_height = std::clamp(static_cast<int>(measure_game_text(
        hdc, frame, region, 240, 1, DT_SINGLELINE, GameTextStyle::MenuMedium).cy), 1, 50);
    const int bar_height = font_height + 6;
    const int bar_top = 69 - bar_height;
    draw_map_bar(surface, bar_top, bar_height, status_bars[world], bar_edges[world]);
    draw_map_bar(surface, 275, font_height + 4, status_bars[world], bar_edges[world]);

    if (from) {
        const auto [node_x, node_y] = point_for(from->x, from->y);
        int hero_x = node_x;
        int hero_y = node_y;
        bool facing_left = menu.world_map_facing_left;
        if (move) {
            const auto [target_x, target_y] = point_for(to->x, to->y);
            if (age >= move->walk_start()) {
                const int steps = age - move->walk_start();
                // Strict-error Bresenham with the handset's ten-pixel steps.
                const auto walk_offset = [&](int delta) {
                    const int count = (2 * steps * std::abs(delta) + move->pixels - 1) /
                                      (2 * move->pixels);
                    return count * (delta < 0 ? -1 : 1) * dr::WorldMapMove::walk_step;
                };
                hero_x += walk_offset(target_x - node_x);
                hero_y += walk_offset(target_y - node_y);
                facing_left = target_x < node_x;
            } else if (!lighting_path) {
                const int offset = to->kind == 1 ? 2 : 0;
                const int sparkle = std::min(age - move->reveal_ticks(), move->sparkle_ticks - 1);
                draw_map_frame(find_sprite_blob(frame, "cm.f", 7),
                    static_cast<std::size_t>(sparkle),
                    target_x + offset, target_y + offset);
            }
        }
        blit_anchored(surface, cached_composition(
                          map_icons, facing_left ? 7u : 6u, 0),
                      hero_x + 6, hero_y + 6);
        const auto level = from->value;
        if (!move && level < frame.world_level_special_collectible_totals.size() &&
            level < frame.world_level_special_collected_counts.size()) {
            const auto total = frame.world_level_special_collectible_totals[level];
            const auto found = std::min(frame.world_level_special_collected_counts[level], total);
            const auto count = std::to_wstring(found) + L"/" + std::to_wstring(total);
            const int width = map_counter_width(count) + 20;
            const int center_x = node_x + 6;
            int x = center_x - width / 2;
            int y = node_y + 6 - 43;
            if (y <= 63) {
                y = 63;
                x = center_x + 20;
                if (x + width >= 220) x = center_x - width - 20;
            }
            x = std::max(25, x);
            if (x + width >= 220) x = 170;
            // The X3's top and left border start one pixel inside the layout bounds.
            draw_framed_panel(surface, find_sprite_blob(frame, "demoui.f", 0), 0,
                {0, 0}, x + 1, y + 1, width - 1, 18, 0xFF0090B2u);
            draw_map_counter(surface, x + 2, y + 3, count);
            blit_anchored(surface, cached_composition(map_icons, 10, 0), x + width - 16, y + 1);
        }
    }
    blit_anchored(surface, cached_composition(map_icons, 12, 0), 10, 278);
    blit_anchored(surface, cached_composition(map_icons, 11, 0), 80, 280);
    blit_anchored(surface, cached_composition(map_icons, 10, 0), 155, 280);
    draw_map_counter(surface, 41, 283, std::to_wstring(menu.player_lives));
    draw_map_counter(surface, 99, 283, std::to_wstring(menu.total_collected));
    draw_map_counter(surface, 174, 283, std::to_wstring(menu.total_special_collected) +
        L"/" + std::to_wstring(std::max(menu.total_special_collected, menu.total_special_collectibles)));
    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    blit_anchored(surface, cached_composition(controls, 3, 0), 2, 308);
    blit_anchored(surface, cached_composition(controls, 0, 0), 223, 308);
    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);
    constexpr COLORREF white = RGB(255, 255, 255);
    original_text(hdc, frame, viewport, RECT{0, 0, 240, 40}, region, white,
        DT_CENTER | DT_SINGLELINE, GameTextStyle::MenuMedium);
    original_text(hdc, frame, viewport, RECT{8, bar_top + bar_height / 2 - 12, 235, 70},
        level_label(frame), white, DT_LEFT | DT_SINGLELINE, GameTextStyle::MenuMedium);
    original_text(hdc, frame, viewport, RECT{0, 302, 218, 320}, localized(frame, 60),
        white, DT_RIGHT | DT_SINGLELINE, GameTextStyle::StorySmall);
}

void draw_level_preview(HDC hdc, const RECT& client, const dr::FrameState& frame, const dr::WorldLevel& level) {
    const auto& menu = frame.menu;
    draw_brand(hdc, client, frame,
        localized_ui(frame, L"Level preview", L"Pamja e etap\u00EBs", L"\u5173\u5361\u9884\u89C8", L"\u95DC\u5361\u9810\u89BD"));
    const auto summary = dr::summarize_world_level(level);
    RECT info{8, 64, 232, 140};
    fill_rect(hdc, info, kPanelColor);
    stroke_rect(hdc, info, kPanelEdgeColor);
    auto stage = localized(frame, 66);
    if (const auto number = stage.find(L"%U"); number != std::wstring::npos) {
        stage.replace(number, 2, std::to_wstring(menu.archive_level_index + 1));
    }
    draw_game_text(hdc, frame, RECT{16, 68, 224, 86}, stage,
        kAccentColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_game_text(hdc, frame, RECT{16, 88, 224, 104},
        std::to_wstring(level.width) + L" x " + std::to_wstring(level.height),
        kTextColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_game_text(hdc, frame, RECT{16, 104, 224, 120},
        localized(frame, 19) + L"  " + std::to_wstring(summary.collectible_tiles),
        kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_game_text(hdc, frame, RECT{16, 120, 224, 136},
        localized_ui(frame, L"Markers", L"Shenjat", L"\u6807\u8BB0", L"\u6A19\u8A18") +
            L"  " + std::to_wstring(summary.marker_tiles),
        kMutedTextColor, 1, DT_LEFT | DT_SINGLELINE);
    draw_menu_item(hdc, frame, 16, 248, 208, localized(frame, 16), menu.selected_item == 0);
    draw_menu_item(hdc, frame, 16, 276, 208, localized(frame, 3), menu.selected_item == 1);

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

void draw_help_screen(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    SoftwareSurface surface(kOriginalMenuWidth, kOriginalMenuHeight, 0xFF000000u);
    const auto* controls = find_sprite_blob(frame, "ui.f", 3);
    blit_anchored(surface, cached_composition(controls, 0, 0), 223, 308);
    const auto viewport = original_menu_viewport(client);
    present_original_menu(hdc, client, surface, viewport);

    // Original state 33 uses the small font at (120, 10); the MIDP wrapper
    // subtracts 12 from y. Only the last two paragraphs use the 220px wrapper.
    constexpr auto style = GameTextStyle::StorySmall;
    int y = -2;
    const auto block = [&](const std::wstring& value, int inset, UINT format) {
        const int height = measure_game_text(hdc, frame, value, kOriginalMenuWidth - 2 * inset,
            1, format, style).cy;
        original_text(hdc, frame, viewport, RECT{inset, y, kOriginalMenuWidth - inset, y + height},
            value, RGB(255, 255, 255), format, style);
        y += height;
    };
    const auto title = localized(frame, 18);
    const int line_height = measure_game_text(hdc, frame, title, 240, 1, DT_SINGLELINE, style).cy;
    block(title + L"\n\n" + localized(frame, 29) + L"\n" + localized(frame, 37) + L"\n" +
        localized(frame, 38) + L"\n\n" + localized(frame, 119), 0, DT_CENTER);
    y += line_height;
    block(localized(frame, 118), 10, DT_CENTER | DT_WORDBREAK);
    y += line_height;
    block(localized(frame, 67), 10, DT_CENTER | DT_WORDBREAK);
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
        localized(frame, confirmation_prompt_index(frame.menu.confirmation_action)),
        kTextColor, 1, DT_CENTER | DT_VCENTER | DT_WORDBREAK);
    draw_menu_item(hdc, frame, 20, 184, 96,
        localized(frame, 24), frame.menu.selected_item == 0);
    draw_menu_item(hdc, frame, 124, 184, 96,
        localized(frame, 25), frame.menu.selected_item == 1);
}

void draw_level_result(HDC hdc, const FrameState& frame) {
    const auto& m = frame.menu;
    const auto age = m.visual_tick - m.result_started_at;
    const auto starts = m.result_phase_starts();
    const auto phase = m.result_revealed ? 5 :
        static_cast<int>(std::upper_bound(starts.begin(), starts.end(), age) - starts.begin()) - 1;
    const int tick = age < starts[phase] ? 1000 :
        static_cast<int>(std::min<std::uint64_t>(age - starts[phase], 100000));
    const auto slide = [&](int p) { return phase == p ? std::min(0, -100 + tick * 10) : 0; };
    SoftwareSurface surface(240, 320, 0xFF201400u);
    const auto* gems = find_sprite_blob(frame, "cm.f", 2);
    const auto* hero = find_sprite_blob(frame, "o.f", 0);
    const auto* medal = find_sprite_blob(frame, "ui.f", 4);
    const auto* life = find_sprite_blob(frame, "cm.f", 4);
    const auto* sparkle = find_sprite_blob(frame, "cm.f", 7);
    const auto module = [&](const SpriteBlob* sprite, int x, int y) {
        if (sprite && !sprite->modules_by_palette.empty() && !sprite->modules_by_palette[0].empty()) {
            surface.blit(sprite->modules_by_palette[0][0], x, y);
        }
    };
    const auto earned = m.earned_result_awards();
    constexpr std::array<int, 4> ys{75, 131, 187, 243};
    for (int row = 0; row < 4 && row < phase; ++row) {
        const int x = 7 + slide(row + 1);
        if (row < 2) blit_anchored(surface, cached_composition(gems, 0, row), x, ys[row]);
        else blit_anchored(surface, cached_animation_frame(hero, row == 2 ? 10 : 12, 0,
            player_palette_for_max_health(m.player_max_health)), x, row == 2 ? 191 : 243);
        if (earned[row] && phase >= row + 2) {
            module(medal, 180, ys[row] + 11);
            if (m.new_result_awards & (4u << row)) {
                module(life, 200, ys[row] - 6);
                const auto sparkle_frame = static_cast<std::size_t>(
                    row == 0 || row == 3 ? tick * 2 : tick / 2);
                if (phase == row + 2 && sparkle && !sparkle->animations.empty() &&
                    sparkle_frame < sparkle->animations[0].frames.size()) {
                    blit_anchored(surface, cached_animation_frame(sparkle, 0, sparkle_frame, 0),
                        200, ys[row] - 6);
                }
            }
        }
    }
    surface.draw(hdc, 0, 0);
    const auto line = [&](int x, int y, const std::wstring& s) {
        draw_game_text(hdc, frame, RECT{x - 120, y - 12, x + 120, y + 12}, s,
            RGB(255,255,255), 1, DT_CENTER | DT_SINGLELINE, GameTextStyle::StorySmall);
    };
    line(120 + slide(0), 15, level_label(frame));
    line(120 + (phase == 0 ? std::min(0, -340 + tick * 10) : 0), 32, localized(frame, 14));
    constexpr std::array<int, 4> labels{19, 48, 68, 78};
    const auto shown = phase == 1 ? std::min(m.collected, static_cast<std::size_t>(tick / 2)) : m.collected;
    const std::array<std::wstring, 4> values{
        std::to_wstring(shown) + L"/" + std::to_wstring(m.level_collectibles),
        std::to_wstring(m.special_collected) + L"/" + std::to_wstring(m.special_total),
        std::to_wstring(m.level_hits), std::to_wstring(m.level_retries)};
    for (int row = 0; row < 4 && row < phase; ++row) {
        line(120, ys[row], localized(frame, labels[row]));
        line(120, ys[row] + 16, values[row]);
    }
    draw_game_text(hdc, frame, RECT{5,300,235,320}, localized(frame, phase == 5 ? 17 : 65),
        RGB(255,255,255), 1, DT_LEFT | DT_BOTTOM | DT_SINGLELINE, GameTextStyle::StorySmall);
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

}  // namespace

namespace render {

FramePainter::BufferedCanvas::~BufferedCanvas() {
    if (dc_ != nullptr) {
        DeleteDC(dc_);
    }
    if (bitmap_ != nullptr) {
        DeleteObject(bitmap_);
    }
}

HDC FramePainter::BufferedCanvas::ensure(HDC reference, int width, int height) {
    if (bitmap_ != nullptr && width_ == width && height_ == height) {
        return dc_;
    }
    if (dc_ == nullptr) {
        dc_ = CreateCompatibleDC(reference);
        if (dc_ == nullptr) {
            return nullptr;
        }
    }
    const HBITMAP resized = CreateCompatibleBitmap(reference, width, height);
    if (resized == nullptr) {
        return nullptr;
    }
    const auto previous = SelectObject(dc_, resized);
    if (previous == nullptr || previous == HGDI_ERROR) {
        DeleteObject(resized);
        return nullptr;
    }
    if (bitmap_ != nullptr) {
        DeleteObject(bitmap_);
    }
    bitmap_ = resized;
    width_ = width;
    height_ = height;
    return dc_;
}

#ifdef _DEBUG
RECT debug_game_area(const RECT& client) {
    RECT area = client;
    area.right = debug_panel_bounds(client).left - 8;
    return area;
}
#endif

RECT wide_view_sidebar_bounds(const RECT& client) {
    const LONG width = client.right - client.left;
    const LONG height = client.bottom - client.top;
    const LONG right = client.right - std::clamp((width - 240) / 10, 8L, 36L);
    const LONG top = client.top + std::clamp(height - 372, 12L, 128L);
    return RECT{right - std::min(244L, width / 2), top, right, top + 360};
}

RECT wide_view_game_area(const RECT& client) {
    const auto panel = wide_view_sidebar_bounds(client);
    const LONG width = client.right - client.left;
    const LONG height = client.bottom - client.top;
    const LONG margin = client.right - panel.right;
    const LONG gap = std::clamp((width - 240) / 8, 8L, 44L);
    const LONG vertical_margin = std::clamp(height - 350, 16L, 170L);
    const LONG top_margin = vertical_margin * 96 / 170;
    return RECT{client.left + margin, client.top + top_margin,
        panel.left - gap, client.bottom - (vertical_margin - top_margin)};
}

#ifdef _DEBUG
RECT debug_panel_bounds(const RECT& client) {
    return wide_view_sidebar_bounds(client);
}

RECT debug_wide_game_area(const RECT& client) {
    return wide_view_game_area(client);
}

bool debug_panel_visible(const FrameState& frame) {
    const auto& menu = frame.menu;
    return frame.active_level && (menu.screen == ScreenState::Game ||
        menu.screen == ScreenState::Pause ||
        menu.screen == ScreenState::LevelComplete ||
        menu.screen == ScreenState::GameOver ||
        ((menu.screen == ScreenState::Help || menu.screen == ScreenState::Confirm) &&
         menu.return_screen == ScreenState::Pause));
}

RECT debug_teleport_toggle_bounds(const RECT& client) {
    const auto panel = debug_panel_bounds(client);
    return RECT{panel.left + 22, panel.top + 276, panel.right - 22, panel.top + 312};
}

RECT debug_wide_view_toggle_bounds(const RECT& client) {
    auto bounds = debug_teleport_toggle_bounds(client);
    OffsetRect(&bounds, 0, 44);
    return bounds;
}
#endif

CanvasViewport game_canvas_viewport(const RECT& area) {
    const int width = std::max(1L, area.right - area.left);
    const int height = std::max(1L, area.bottom - area.top);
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
    const int left = area.left + (width - output_width) / 2;
    const int top = area.top + (height - output_height) / 2;
    return {RECT{left, top, left + output_width, top + output_height}};
}

std::optional<POINT> canvas_point(const RECT& area, POINT physical) {
    const auto viewport = game_canvas_viewport(area);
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

void FramePainter::paint_frame(HDC hdc, const RECT& client, HFONT ui_font,
                               const FrameState& frame, const AssetBrowserView& browser,
                               bool native_capture, bool wide_view_enabled) {
    const int width = std::max(1L, client.right - client.left);
    const int height = std::max(1L, client.bottom - client.top);
    const HDC back_buffer = window_canvas_.ensure(hdc, width, height);
    const HDC output = back_buffer != nullptr ? back_buffer : hdc;
    fill_rect(output, client, RGB(7, 9, 10));
#ifdef _DEBUG
    const bool show_debug_panel = !browser.active && !native_capture && debug_panel_visible(frame);
    const bool wide_view = !browser.active && !native_capture &&
        wide_view_active(frame, wide_view_enabled);
    const auto canvas_area = show_debug_panel ? debug_game_area(client) : client;
#else
    const bool wide_view = !browser.active && !native_capture &&
        wide_view_active(frame, wide_view_enabled);
    const auto& canvas_area = client;
#endif
    const bool native_canvas = browser.active || wide_view;
    const HDC target = native_canvas ? output :
        logical_canvas_.ensure(hdc, CanvasViewport::kWidth, CanvasViewport::kHeight);
    if (target == nullptr) {
        if (back_buffer != nullptr) {
            BitBlt(hdc, client.left, client.top, width, height, output, 0, 0, SRCCOPY);
        }
        return;
    }
    const RECT rect = native_canvas ? client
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
        case dr::ScreenState::Pause:
            draw_game_screen(target, rect, frame, wide_view);
            break;
        case dr::ScreenState::LevelComplete:
            draw_level_result(target, frame);
            break;
        case dr::ScreenState::Ending:
            draw_ending_screen(target, rect, frame);
            break;
        case dr::ScreenState::Credits:
            draw_credits_screen(target, rect, frame);
            break;
        case dr::ScreenState::GameOver:
            draw_game_screen(target, rect, frame);
            draw_result_overlay(target, rect, frame, localized(frame, 26),
                localized(frame, 49) + L"  Enter / Esc");
            break;
        case dr::ScreenState::Help:
            draw_help_screen(target, rect, frame);
            break;
        case dr::ScreenState::Confirm:
            if (frame.menu.return_screen == ScreenState::MainMenu &&
                frame.menu.confirmation_action == ConfirmationAction::ExitGame) {
                draw_main_menu(target, rect, frame);
                break;
            }
            if (frame.active_level) {
                draw_game_screen(target, rect, frame, wide_view);
            } else {
                draw_brand(target, rect, frame, localized(frame, 36));
            }
            if (frame.menu.return_screen != ScreenState::Pause) {
                draw_confirmation(target, rect, frame);
            }
            break;
        }
    }

    if (!browser.active) {
        draw_global_notice(target, rect, frame);
    }

    if (previous_font != nullptr) {
        SelectObject(target, previous_font);
    }
    if (!native_canvas) {
        const auto viewport = native_capture ? CanvasViewport{client} : game_canvas_viewport(canvas_area);
        const int previous_mode = SetStretchBltMode(output, COLORONCOLOR);
        StretchBlt(output, viewport.bounds.left, viewport.bounds.top,
            viewport.bounds.right - viewport.bounds.left,
            viewport.bounds.bottom - viewport.bounds.top,
            target, 0, 0, CanvasViewport::kWidth, CanvasViewport::kHeight, SRCCOPY);
        SetStretchBltMode(output, previous_mode);
    }
#ifdef _DEBUG
    if (show_debug_panel) {
        const auto old_debug_font = SelectObject(output,
            ui_font != nullptr ? ui_font : GetStockObject(DEFAULT_GUI_FONT));
        SetBkMode(output, TRANSPARENT);
        draw_game_debug_panel(output, client, frame, wide_view_enabled);
        if (old_debug_font != nullptr) {
            SelectObject(output, old_debug_font);
        }
    }
#endif
    if (output != hdc) {
        BitBlt(hdc, client.left, client.top, width, height, output, 0, 0, SRCCOPY);
    }

}

}  // namespace render

}  // namespace dr::win
