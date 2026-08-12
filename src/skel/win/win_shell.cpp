#include "skel/win/win_shell.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <stdexcept>
#include <tuple>
#include <vector>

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

    void blit(const dr::DecodedImage& image, int left, int top) {
        for (int source_y = 0; source_y < image.height; ++source_y) {
            const int destination_y = top + source_y;
            if (destination_y < 0 || destination_y >= height_) {
                continue;
            }
            for (int source_x = 0; source_x < image.width; ++source_x) {
                const int destination_x = left + source_x;
                if (destination_x < 0 || destination_x >= width_) {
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

    void draw(HDC hdc, int left, int top) const {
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
            width_,
            height_,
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

std::size_t timed_animation_frame(
    const dr::SpriteAnimation& animation,
    std::uint64_t tick) {
    std::uint64_t total_duration = 0;
    for (const auto& frame : animation.frames) {
        total_duration += std::max<std::uint8_t>(1, frame.duration);
    }
    if (total_duration == 0) {
        return 0;
    }
    auto remaining = tick % total_duration;
    for (std::size_t index = 0; index < animation.frames.size(); ++index) {
        const auto duration = std::max<std::uint8_t>(1, animation.frames[index].duration);
        if (remaining < duration) {
            return index;
        }
        remaining -= duration;
    }
    return 0;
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

void draw_title_screen(HDC hdc, const RECT& client) {
    draw_brand(hdc, client, L"A NATIVE RECONSTRUCTION");
    RECT hero{0, 145, client.right, 290};
    text_centered(hdc, hero, L"DIAMOND RUSH", RGB(246, 192, 102));
    RECT subtitle{0, 255, client.right, 300};
    text_centered(hdc, subtitle, L"A journey through three lost worlds", kMutedTextColor);
    RECT line{client.right / 2 - 70, 326, client.right / 2 + 70, 328};
    fill_rect(hdc, line, kAccentColor);
    draw_footer(hdc, client, L"Press Enter to begin");
}

void draw_main_menu(HDC hdc, const RECT& client, const dr::MenuFrame& menu) {
    draw_brand(hdc, client, L"MAIN MENU");
    RECT panel{56, 112, 440, 430};
    fill_rect(hdc, panel, kPanelColor);
    stroke_rect(hdc, panel, kPanelEdgeColor);
    text_at(hdc, 84, 158, L"Choose a path", kMutedTextColor);
    draw_menu_item(hdc, 80, 190, 330,
                   menu.save_ready ? L"Play" : L"Play (save unavailable)",
                   menu.selected_item == 0);
    draw_menu_item(hdc, 80, 242, 330, L"New game", menu.selected_item == 1);
    draw_menu_item(hdc, 80, 294, 330, L"Options", menu.selected_item == 2);
    draw_menu_item(hdc, 80, 346, 330, L"Quit", menu.selected_item == 3);
    RECT side{544, 140, client.right - 56, 370};
    fill_rect(hdc, side, RGB(24, 42, 53));
    stroke_rect(hdc, side, RGB(58, 91, 101));
    text_at(hdc, 575, 175, L"THREE WORLDS", kAccentColor);
    text_at(hdc, 575, 218, L"Angkor Wat", kTextColor);
    text_at(hdc, 575, 253, L"Scotland", kTextColor);
    text_at(hdc, 575, 288, L"Tibet", kTextColor);
    text_at(hdc, 575, 336, L"Original assets loaded", kMutedTextColor);
    draw_footer(hdc, client, L"Arrow keys select    Enter confirms");
}

void draw_world_select(HDC hdc, const RECT& client, const dr::MenuFrame& menu) {
    draw_brand(hdc, client, L"SELECT WORLD");
    const std::array<std::wstring, 3> names{L"Angkor Wat", L"Scotland", L"Tibet"};
    const std::array<std::wstring, 3> subtitles{L"Ancient temples", L"Misty highlands", L"Frozen heights"};
    for (std::size_t index = 0; index < names.size(); ++index) {
        const int x = 54 + static_cast<int>(index) * 290;
        RECT card{x, 134, x + 255, 390};
        fill_rect(hdc, card, menu.selected_item == index ? RGB(56, 63, 61) : kPanelColor);
        stroke_rect(hdc, card, menu.selected_item == index ? kAccentColor : kPanelEdgeColor);
        RECT number{x + 18, 154, x + 70, 206};
        text_centered(hdc, number, std::to_wstring(index + 1), kAccentColor);
        text_at(hdc, x + 20, 244, names[index], kTextColor);
        text_at(hdc, x + 20, 278, subtitles[index], kMutedTextColor);
        text_at(hdc, x + 20, 335, index == 0 ? L"13 map nodes" : index == 1 ? L"13 map nodes" : L"14 map nodes", kMutedTextColor);
    }
    draw_footer(hdc, client, L"Left/Right select    Enter opens    Esc returns");
}

void draw_level_select(HDC hdc, const RECT& client, const dr::MenuFrame& menu, const dr::WorldMap& map) {
    draw_brand(hdc, client, L"SELECT LEVEL");
    RECT list{42, 112, 366, client.bottom - 68};
    fill_rect(hdc, list, kPanelColor);
    stroke_rect(hdc, list, kPanelEdgeColor);
    text_at(hdc, 68, 140, L"LEVEL PATH", kAccentColor);
    text_at(hdc, 68, 176, L"Selected level", kMutedTextColor);
    text_at(hdc, 68, 216, L"Level " + std::to_wstring(menu.archive_level_index + 1), kTextColor);
    text_at(hdc, 68, 258, menu.level_index < map.nodes.size() && map.nodes[menu.level_index].kind == 1
                ? L"Gate node" : L"Playable node",
            menu.level_index < map.nodes.size() && map.nodes[menu.level_index].kind == 1
                ? RGB(236, 132, 95) : RGB(132, 204, 157));
    text_at(hdc, 68, 318, L"Use Up/Down to browse", kMutedTextColor);

    const int graph_left = 420;
    RECT graph{graph_left, 112, client.right - 42, client.bottom - 68};
    fill_rect(hdc, graph, RGB(18, 29, 39));
    stroke_rect(hdc, graph, kPanelEdgeColor);
    const int step_x = std::max(1, static_cast<int>(graph.right - graph.left - 50) / 11);
    const int step_y = std::max(1, static_cast<int>(graph.bottom - graph.top - 55) / 11);
    const auto point_for = [&](std::uint8_t x, std::uint8_t y) {
        return POINT{graph.left + 25 + static_cast<int>(x) * step_x,
                     graph.top + 28 + static_cast<int>(y) * step_y};
    };
    for (const auto& node : map.nodes) {
        const auto from = point_for(node.x, node.y);
        for (const auto& link : node.links) {
            const auto to = point_for(link.x, link.y);
            HPEN link_pen = CreatePen(PS_SOLID, 2, RGB(75, 111, 128));
            const auto old_pen = SelectObject(hdc, link_pen);
            MoveToEx(hdc, from.x, from.y, nullptr);
            LineTo(hdc, to.x, to.y);
            SelectObject(hdc, old_pen);
            DeleteObject(link_pen);
        }
    }
    for (std::size_t index = 0; index < map.nodes.size(); ++index) {
        const auto& node = map.nodes[index];
        const auto center = point_for(node.x, node.y);
        const bool selected = index == menu.level_index;
        const COLORREF color = selected ? kAccentColor : node.kind == 1 ? RGB(224, 122, 93) : RGB(80, 170, 205);
        HBRUSH node_brush = CreateSolidBrush(color);
        HPEN node_pen = CreatePen(PS_SOLID, selected ? 3 : 1, kTextColor);
        const auto old_brush = SelectObject(hdc, node_brush);
        const auto old_pen = SelectObject(hdc, node_pen);
        Ellipse(hdc, center.x - (selected ? 11 : 7), center.y - (selected ? 11 : 7),
                center.x + (selected ? 11 : 7), center.y + (selected ? 11 : 7));
        SelectObject(hdc, old_pen);
        SelectObject(hdc, old_brush);
        DeleteObject(node_pen);
        DeleteObject(node_brush);
        text_at(hdc, center.x + 12, center.y - 8, std::to_wstring(node.value), kTextColor);
    }
    draw_footer(hdc, client, L"Up/Down select level    Enter previews    Esc returns");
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
    const auto player_remaining = std::max(
        0.0f,
        static_cast<float>(frame.menu.player_motion_ticks) -
            6.0f * frame.menu.gameplay_step_fraction);
    const auto player_offset = static_cast<int>(
        std::lround(24.0f * player_remaining / 18.0f));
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
    const int maximum_camera_x = std::max(
        0,
        static_cast<int>(level.width) * tile_size - board_width);
    const int maximum_camera_y = std::max(
        0,
        static_cast<int>(level.height) * tile_size - board_height);
    const int camera_pixel_x = std::clamp(
        player_world_x - (visible_columns / 2) * tile_size,
        0,
        maximum_camera_x);
    const int camera_pixel_y = std::clamp(
        player_world_y - (visible_rows / 2) * tile_size,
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
    const auto* common_effects = find_sprite_blob(frame, "cm.f", 7);
    const auto* exit_arrows = find_sprite_blob(frame, "cm.f", 0);
    const auto* door_segments = find_sprite_blob(frame, "cm.f", 1);
    const auto* red_chest = find_sprite_blob(frame, "gen2.f", 2);
    const auto* blue_chest = find_sprite_blob(frame, "gen3.f", 3);
    const auto* key_locks = find_sprite_blob(frame, "gen2.f", 8);
    const auto* generic_effects = find_sprite_blob(frame, "gen0.f", 7);
    const auto* gen3_objects = find_sprite_blob(frame, "gen3.f", 0);
    const auto* flame_device = find_sprite_blob(frame, "gen0.f", 9);
    const auto* flame_jet = find_sprite_blob(frame, "gen1.f", 0);
    const auto* base16_object = find_sprite_blob(frame, "gen1.f", 3);
    const auto* creature = find_sprite_blob(
        frame,
        "gen1.f",
        frame.menu.world_index == 1 ? 7 : 5);
    const auto creature_palette = frame.menu.world_index == 2 ? 2u : 0u;
    const auto* gameplay_ui = find_sprite_blob(frame, "ui.f", 2);
    const auto* key_items = find_sprite_blob(frame, "gen0.f", 2);
    const auto* health_items = find_sprite_blob(frame, "gen0.f", 8);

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
            const auto trigger_code = static_cast<std::uint8_t>(
                level.trigger_tiles[index] & 0xff);
            const int tile_x = view_x * tile_size + camera_shift_x;
            const int tile_y = view_y * tile_size + camera_shift_y;
            int object_offset_x = 0;
            int object_offset_y = 0;
            int rock_rotation_adjustment = 0;
            if (index < frame.object_motions.size()) {
                const auto& motion = frame.object_motions[index];
                const auto substep = 6.0f * frame.menu.gameplay_step_fraction;
                const auto remaining = std::max(
                    0.0f,
                    static_cast<float>(motion.progress) - substep);
                const auto scaled = [&](float total) {
                    return static_cast<int>(std::lround(24.0f * remaining / total));
                };
                float motion_total = 0.0f;
                switch (motion.phase) {
                case dr::ObjectMotionPhase::FallDown:
                    motion_total = 18.0f;
                    object_offset_y = -scaled(18.0f);
                    break;
                case dr::ObjectMotionPhase::RollDownLeft:
                    motion_total = 12.0f;
                    object_offset_x = scaled(12.0f);
                    object_offset_y = -scaled(12.0f);
                    break;
                case dr::ObjectMotionPhase::RollDownRight:
                    motion_total = 12.0f;
                    object_offset_x = -scaled(12.0f);
                    object_offset_y = -scaled(12.0f);
                    break;
                case dr::ObjectMotionPhase::PushedLeft:
                    motion_total = 18.0f;
                    object_offset_x = scaled(18.0f);
                    break;
                case dr::ObjectMotionPhase::PushedRight:
                    motion_total = 18.0f;
                    object_offset_x = -scaled(18.0f);
                    break;
                case dr::ObjectMotionPhase::Idle:
                case dr::ObjectMotionPhase::RollPrepLeft:
                case dr::ObjectMotionPhase::RollPrepRight:
                    break;
                }
                if (motion_total > 0.0f && motion.rotation_steps != 0) {
                    rock_rotation_adjustment = -static_cast<int>(std::lround(
                        static_cast<float>(motion.rotation_steps) * remaining / motion_total));
                }
            }

            if (base == 0xFFu || base < 80) {
                if (floor != nullptr) {
                    surface.blit(*floor, tile_x, tile_y);
                } else {
                    surface.fill(tile_x, tile_y, tile_size, tile_size, 0xFF16212Au);
                }
            }

            const dr::RenderedSprite* sprite = nullptr;
            if (base >= 80) {
                sprite = cached_composition(static_terrain, base - 80u, 0);
            } else if (base == 0) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto final_rotation = static_cast<int>((state & 0x38) >> 3);
                const auto composition = static_cast<std::size_t>(
                    (final_rotation + rock_rotation_adjustment + 8) % 8);
                sprite = cached_composition(world_objects, composition, 0);
            } else if (base == 1 || base == 2) {
                const auto frame_index = static_cast<std::size_t>((frame.menu.visual_tick & 63u) >> 1);
                const auto composition = frame_index < 4 ? frame_index : 0;
                sprite = cached_composition(common_diamonds, composition, base == 1 ? 0 : 1);
            } else if (base == 10) {
                sprite = cached_composition(diggable_terrain, 0, 0);
            } else if (base == 16) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                sprite = animation_frame(base16_object, (state & 7) == 4 ? 1u : 0u);
            } else if ((base == 19 || base == 43) && creature != nullptr) {
                const auto state = index < level.state_tiles.size() ? level.state_tiles[index] : 0;
                const auto direction = static_cast<int>(state & 7);
                int animation_index = 0;
                if (frame.menu.world_index == 1) {
                    // Scotland's 19/43 creatures only use idle and walking cycles 0/2.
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
                sprite = animation_frame(
                    creature,
                    static_cast<std::size_t>(animation_index),
                    base == 43 ? 1u : creature_palette);
            } else if (base == 22 || base == 23) {
                if (flame_jet != nullptr && !flame_jet->animations.empty() &&
                    !flame_jet->animations.front().frames.empty()) {
                    const auto& animation = flame_jet->animations.front();
                    const auto frame_index = static_cast<std::size_t>(frame.menu.visual_tick / 2) %
                        animation.frames.size();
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
            } else if (base == 31 && trigger_code != 8 && trigger_code != 9) {
                sprite = animation_frame(gen3_objects, 0);
            } else if (base == 32) {
                sprite = animation_frame(diggable_terrain, 0);
            } else if (base == 36) {
                sprite = animation_frame(generic_effects, 0);
            }

            if (sprite != nullptr) {
                blit_anchored(
                    surface,
                    sprite,
                    tile_x + object_offset_x,
                    tile_y + object_offset_y);
            } else if (base != 255 && base < 80 &&
                       trigger_code != 8 && trigger_code != 9) {
                surface.fill(tile_x + 7, tile_y + 7, 10, 10, 0xFFB04755u);
            }

        }
    }

    for (const auto& effect : frame.gameplay_effects) {
        const auto effect_x = static_cast<int>(effect.x) * tile_size - camera_pixel_x;
        const auto effect_y = static_cast<int>(effect.y) * tile_size - camera_pixel_y;
        const auto* blob = effect.kind == dr::GameplayEffectKind::Common
            ? common_effects
            : diggable_terrain;
        const auto animation_index = effect.kind == dr::GameplayEffectKind::Common
            ? static_cast<std::size_t>(effect.animation)
            : 0u;
        if (blob == nullptr || animation_index >= blob->animations.size() ||
            blob->animations[animation_index].frames.empty()) {
            continue;
        }
        const auto& animation = blob->animations[animation_index];
        const auto effect_frame = std::min<std::size_t>(effect.age, animation.frames.size() - 1);
        const auto& mapping = animation.frames[effect_frame];
        blit_anchored(
            surface,
            cached_animation_frame(blob, animation_index, effect_frame, 0),
            effect_x + mapping.x,
            effect_y + mapping.y);
    }

    const auto* player_blob = find_sprite_blob(frame, "o.f", 0);
    const bool player_visible = frame.menu.player_invulnerability_ticks == 0 ||
        ((frame.menu.visual_tick >> 1u) & 1u) == 0;
    if (player_visible && player_blob != nullptr && !player_blob->animations.empty()) {
        const auto requested_animation = frame.menu.player_animation;
        const auto animation_index = std::min<std::size_t>(
            requested_animation,
            player_blob->animations.size() - 1);
        const auto& animation = player_blob->animations[animation_index];
        if (!animation.frames.empty()) {
            const auto elapsed_animation_ticks = frame.menu.visual_tick >=
                    frame.menu.player_animation_started_at
                ? frame.menu.visual_tick - frame.menu.player_animation_started_at
                : 0;
            const auto animation_ticks =
                requested_animation == 40 || requested_animation == 47
                ? static_cast<std::uint64_t>(frame.menu.chest_action_ticks) * 2u
                : elapsed_animation_ticks;
            const auto frame_index = timed_animation_frame(animation, animation_ticks);
            const auto& mapping = animation.frames[frame_index];
            const auto* player = cached_animation_frame(
                player_blob, animation_index, frame_index, 0);
        const int player_tile_x = player_world_x - camera_pixel_x;
        const int player_tile_y = player_world_y - camera_pixel_y;
            blit_anchored(
                surface,
                player,
                player_tile_x + mapping.x,
                player_tile_y + mapping.y);
        }
    }

    if (frame.menu.player_displaying_chest_reward && frame.menu.chest_reward_base) {
        const int reward_x = player_world_x - camera_pixel_x;
        const int reward_y = player_world_y - camera_pixel_y - tile_size;
        const auto reward = *frame.menu.chest_reward_base;
        if ((reward == 4 || reward == 5) && key_items != nullptr &&
            key_items->modules_by_palette.size() > (reward == 4 ? 0u : 1u) &&
            !key_items->modules_by_palette[reward == 4 ? 0u : 1u].empty()) {
            const auto& key = key_items->modules_by_palette[reward == 4 ? 0u : 1u].front();
            surface.blit(key, reward_x + (tile_size - key.width) / 2, reward_y);
        } else if ((reward == 6 || reward == 7) && health_items != nullptr) {
            blit_anchored(
                surface,
                cached_composition(health_items, reward == 6 ? 0u : 1u, 0),
                reward_x,
                reward_y);
        } else {
            const auto palette = reward == 2 ? 1u : 0u;
            blit_anchored(
                surface,
                cached_composition(common_diamonds, 0, palette),
                reward_x,
                reward_y);
        }
    }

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
            const auto trigger = index < level.trigger_tiles.size()
                ? level.trigger_tiles[index]
                : -1;
            if (trigger == -1) {
                continue;
            }
            const auto trigger_code = static_cast<std::uint8_t>(trigger & 0xFF);
            const int tile_x = view_x * tile_size + camera_shift_x;
            const int tile_y = view_y * tile_size + camera_shift_y;
            if ((trigger_code == 8 || trigger_code == 9) &&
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
                auto door_frame = static_cast<int>((trigger >> 8) & 0xF0) / 16 - 1;
                door_frame = std::clamp(door_frame, 0, 2);
                const auto palette = static_cast<std::size_t>(frame.menu.world_index);
                if (door_frame < static_cast<int>(door_segments->compositions.size())) {
                    const auto above = index >= level.width
                        ? static_cast<std::uint8_t>(level.trigger_tiles[index - level.width] & 0xff)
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
            } else if (trigger_code == 14 || trigger_code == 33) {
                const auto* chest = trigger_code == 14 ? red_chest : blue_chest;
                if (chest == nullptr || chest->animations.empty()) {
                    continue;
                }
                const auto& animation = chest->animations.front();
                if (!animation.frames.empty()) {
                    const auto encoded_frame = static_cast<std::size_t>(
                        std::max(0, trigger >> 8));
                    const auto frame_index = std::min(
                        encoded_frame,
                        animation.frames.size() - 1);
                    blit_anchored(
                        surface,
                        cached_animation_frame(
                            chest,
                            0,
                            frame_index,
                            0),
                        tile_x,
                        tile_y);
                }
            } else if ((trigger_code == 5 || trigger_code == 28) &&
                       exit_arrows != nullptr &&
                       !exit_arrows->modules_by_palette.empty() &&
                       exit_arrows->modules_by_palette.front().size() >= 2) {
                surface.blit(
                    exit_arrows->modules_by_palette.front()[0],
                    tile_x,
                    tile_y);
            } else if (trigger_code == 10) {
                blit_anchored(surface, cached_composition(diggable_terrain, 0, 0), tile_x, tile_y);
            } else if (trigger_code >= 80) {
                blit_anchored(
                    surface,
                    cached_composition(static_terrain, trigger_code - 80u, 0),
                    tile_x,
                    tile_y);
            } else if (trigger_code >= 20 && trigger_code <= 25) {
                const auto* trigger_animations = frame.menu.world_index == 0
                    ? find_sprite_blob(frame, "gen0.f", 4)
                    : frame.menu.world_index == 1
                        ? find_sprite_blob(frame, "gen2.f", 1)
                        : nullptr;
                if (trigger_animations == nullptr) {
                    continue;
                }
                const auto animation_index = static_cast<std::size_t>(trigger_code - 20u);
                if (animation_index >= trigger_animations->animations.size()) {
                    continue;
                }
                const auto& animation = trigger_animations->animations[animation_index];
                if (animation.frames.empty()) {
                    continue;
                }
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
            }
        }
    }

    surface.draw(hdc, left, top);
    stroke_rect(hdc, RECT{left - 1, top - 1, left + board_width + 1, top + board_height + 1},
                kPanelEdgeColor);
    RECT hud{client.right - 280, 128, client.right - 36, 348};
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
    draw_footer(hdc, client, frame.menu.last_move_blocked
        ? L"Blocked    Arrow keys move    Esc pauses"
        : L"Arrow keys move    Esc pauses");
}

void draw_overlay_menu(HDC hdc, const RECT& client, const dr::FrameState& frame) {
    RECT overlay{client.right / 2 - 190, client.bottom / 2 - 150, client.right / 2 + 190, client.bottom / 2 + 150};
    fill_rect(hdc, overlay, RGB(23, 33, 42));
    stroke_rect(hdc, overlay, kAccentColor);
    text_centered(hdc, RECT{overlay.left, overlay.top + 24, overlay.right, overlay.top + 62}, L"PAUSED", kAccentColor);
    draw_menu_item(hdc, overlay.left + 24, overlay.top + 82, 330, L"Resume", frame.menu.selected_item == 0);
    draw_menu_item(hdc, overlay.left + 24, overlay.top + 128, 330, L"Restart checkpoint", frame.menu.selected_item == 1);
    draw_menu_item(hdc, overlay.left + 24, overlay.top + 174, 330, L"Level preview", frame.menu.selected_item == 2);
    draw_menu_item(hdc, overlay.left + 24, overlay.top + 220, 330, L"Main menu", frame.menu.selected_item == 3);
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
    std::filesystem::path resource_root)
    : instance_(instance),
      show_command_(show_command),
      runtime_(std::move(resource_root)),
      last_tick_(std::chrono::steady_clock::now()) {}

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
        for (const int gameplay_key : {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_SPACE, VK_RETURN, VK_ESCAPE}) {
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
            draw_title_screen(target, rect);
            break;
        case dr::ScreenState::MainMenu:
            draw_main_menu(target, rect, frame.menu);
            break;
        case dr::ScreenState::WorldSelect:
            draw_world_select(target, rect, frame.menu);
            break;
        case dr::ScreenState::LevelSelect:
            if (frame.active_map) {
                draw_level_select(target, rect, frame.menu, *frame.active_map);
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
        draw_menu_item(target, options.left + 22, options.top + 128, 316, L"Back", frame.menu.selected_item == 1);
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
