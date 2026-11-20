#include "render/win_render_private.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace dr::win {
namespace {

struct StoryCanvas {
    int x = 0;
    int y = 0;
};

void story_fill(SoftwareSurface& surface, const StoryCanvas& canvas,
                int x, int y, int width, int height, std::uint32_t color) {
    const int left = std::max(x, canvas.x);
    const int top = std::max(y, canvas.y);
    const int right = std::min(x + width, canvas.x + 240);
    const int bottom = std::min(y + height, canvas.y + 320);
    if (right > left && bottom > top) {
        surface.fill(left, top, right - left, bottom - top, color);
    }
}

std::wstring utf8_text(std::string_view value) {
    if (value.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0) {
        return std::wstring(value.begin(), value.end());
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), result.data(), length);
    return result;
}

std::wstring dialogue_text(const FrameState& frame) {
    const auto& dialogue = frame.story.dialogue;
    if (dialogue.text_index) {
        return localized(frame, *dialogue.text_index);
    }
    return utf8_text(dialogue.text_token);
}

struct DialogueMeasure {
    std::wstring text;
    int content_height = 0;
};

DialogueMeasure dialogue_measure(HDC hdc, const FrameState& frame) {
    DialogueMeasure measure;
    measure.text = dialogue_text(frame);
    if (measure.text.empty()) {
        return measure;
    }
    const int max_width = frame.story.dialogue.hint ? 220 : 222;
    measure.content_height = std::max(12L, measure_game_text(
        hdc, frame, measure.text, max_width, 1, DT_WORDBREAK,
        GameTextStyle::StorySmall).cy);
    return measure;
}

void module_at(SoftwareSurface& surface, const StoryCanvas& canvas,
               const SpriteBlob* blob,
               std::size_t palette, std::size_t module, int x, int y,
               int anchor_x, int anchor_y,
               int clip_x, int clip_y, int clip_w, int clip_h) {
    if (blob == nullptr || palette >= blob->modules_by_palette.size() ||
        module >= blob->modules_by_palette[palette].size()) {
        return;
    }
    const auto& image = blob->modules_by_palette[palette][module];
    const int left = x - (anchor_x == 1 ? image.width / 2 : anchor_x == 2 ? image.width : 0);
    const int top = y - (anchor_y == 1 ? image.height / 2 : anchor_y == 2 ? image.height : 0);
    const int clipped_left = std::max(clip_x, canvas.x);
    const int clipped_top = std::max(clip_y, canvas.y);
    const int clipped_right = std::min(clip_x + clip_w, canvas.x + 240);
    const int clipped_bottom = std::min(clip_y + clip_h, canvas.y + 320);
    if (clipped_right > clipped_left && clipped_bottom > clipped_top) {
        surface.blit_clipped(image, left, top, clipped_left, clipped_top,
            clipped_right - clipped_left, clipped_bottom - clipped_top);
    }
}

void story_box(SoftwareSurface& surface, const SpriteBlob* ui,
               std::size_t palette, const StoryCanvas& canvas,
               int x, int y, int width, int height) {
    draw_framed_panel(surface, ui, palette, {canvas.x, canvas.y},
        x, y + 15, width, height + 2, 0xFF000049u);
}

}  // namespace

void draw_framed_panel(SoftwareSurface& surface, const SpriteBlob* ui, std::size_t palette,
    POINT canvas_origin, int x, int y, int width, int height, std::uint32_t color) {
    const StoryCanvas canvas{static_cast<int>(canvas_origin.x), static_cast<int>(canvas_origin.y)};
    x += canvas.x;
    y += canvas.y;
    story_fill(surface, canvas, x, y, width, height, color);
    const int all_x = canvas.x;
    const int all_y = canvas.y;
    for (int edge_y = y; edge_y <= y + height; edge_y += 8) {
        module_at(surface, canvas, ui, palette, 7, x, edge_y, 2, 0,
            x - 3, y, width + 6, height);
        module_at(surface, canvas, ui, palette, 5, x + width, edge_y, 0, 0,
            x - 3, y, width + 6, height);
    }
    for (int edge_x = x; edge_x <= x + width; edge_x += 8) {
        module_at(surface, canvas, ui, palette, 4, edge_x, y, 0, 2,
            x, y - 3, width, height + 6);
        module_at(surface, canvas, ui, palette, 6, edge_x, y + height, 0, 0,
            x, y - 3, width, height + 6);
    }
    module_at(surface, canvas, ui, palette, 0, x, y, 2, 2,
        all_x, all_y, 240, 320);
    module_at(surface, canvas, ui, palette, 1, x + width, y, 0, 2,
        all_x, all_y, 240, 320);
    module_at(surface, canvas, ui, palette, 2, x, y + height, 2, 0,
        all_x, all_y, 240, 320);
    module_at(surface, canvas, ui, palette, 3, x + width, y + height, 0, 0,
        all_x, all_y, 240, 320);
}

namespace {

void paint_frame(SoftwareSurface& surface, const FrameState& frame,
                 const StoryCanvas& canvas,
                 int sprite, int sprite_frame, int x, int y) {
    if (sprite < 0 || sprite_frame < 0) {
        return;
    }
    const auto* blob = find_sprite_blob(frame, "demoSpr.bin",
        static_cast<std::size_t>(sprite));
    const auto* image = cached_composition(blob,
        static_cast<std::size_t>(sprite_frame), 0);
    if (image != nullptr) {
        surface.blit_clipped(image->image, x - image->origin_x,
            y - image->origin_y, canvas.x, canvas.y, 240, 320);
    }
}

}  // namespace

void draw_story_surface(HDC hdc, SoftwareSurface& surface, const FrameState& frame) {
    const auto& story = frame.story;
    if (!story.active) {
        return;
    }
    // HUD, world and story share the original 240x320 logical screen.
    const auto canvas = StoryCanvas{(surface.width() - 240) / 2,
                                    (surface.height() - 320) / 2};
    if (story.letterbox) {
        surface.fill(0, 0, surface.width(), std::max(0, canvas.y + 42), 0xFF000000u);
        surface.fill(0, canvas.y + 278, surface.width(),
            surface.height() - (canvas.y + 278), 0xFF000000u);
        surface.fill(0, canvas.y + 42, std::max(0, canvas.x), 236, 0xFF000000u);
        surface.fill(canvas.x + 240, canvas.y + 42,
            surface.width() - (canvas.x + 240), 236, 0xFF000000u);
    }

    for (const auto& visual : story.visuals) {
        switch (visual.kind) {
        case StoryVisual::Kind::SpriteFrame:
            paint_frame(surface, frame, canvas, visual.sprite, visual.frame,
                canvas.x + visual.x, canvas.y + visual.y);
            break;
        case StoryVisual::Kind::Flash:
            story_fill(surface, canvas, canvas.x, canvas.y, 240, 320,
                0xFF000000u | (static_cast<std::uint32_t>(visual.color) & 0xFFFFFFu));
            break;
        case StoryVisual::Kind::WhiteReveal:
            story_fill(surface, canvas, canvas.x + visual.x, canvas.y + visual.y,
                visual.width, visual.height, 0xFFFFFFFFu);
            break;
        }
    }

    const auto* ui = find_sprite_blob(frame, "demoui.f", 0);
    if (story.dialogue.visible) {
        const auto measured = dialogue_measure(hdc, frame);
        const int box_height = measured.content_height + (story.dialogue.hint ? 6 : 2);
        if (story.dialogue.hint) {
            story_box(surface, ui, 1, canvas, 6, 197, 226, box_height);
            const auto hint = localized(frame, 30);
            const auto size = measure_game_text(
                hdc, frame, hint, 200, 1, DT_SINGLELINE, GameTextStyle::StorySmall);
            const int label_width = std::max(1L, size.cx) + 10;
            const int label_height = std::max(12L, size.cy) + 4;
            story_box(surface, ui, 1, canvas, 16, 192 - label_height,
                label_width, label_height);
        } else {
            story_box(surface, ui, 0, canvas, story.dialogue.x,
                story.dialogue.y, 226, box_height);
        }
        if (!story.dialogue.closing && (frame.menu.visual_tick / 2u) % 4u < 2u) {
            const int indicator_x = story.dialogue.hint
                ? 223 : story.dialogue.x + 216;
            const int indicator_y = story.dialogue.hint
                ? 197 : story.dialogue.y + 11 + box_height + 2;
            module_at(surface, canvas, ui, 0, 9,
                canvas.x + indicator_x, canvas.y + indicator_y,
                1, 0, canvas.x, canvas.y, 240, 320);
        }
    }

    if (story.portrait_visible) {
        const int x = canvas.x + story.portrait_x;
        const int y = canvas.y + story.portrait_y;
        story_fill(surface, canvas, x - 3, y - 3, 109, 45, 0xFF000000u);
        const auto* portrait = find_sprite_blob(frame, "demoSpr.bin",
            static_cast<std::size_t>(std::max(0, story.portrait_sprite)));
        if (portrait != nullptr && !portrait->animations.empty() &&
            !portrait->animations.front().frames.empty()) {
            const auto index = static_cast<std::size_t>(story.portrait_tick) %
                portrait->animations.front().frames.size();
            const auto* image = cached_animation_frame(portrait, 0, index, 0);
            if (image != nullptr) {
                surface.blit_clipped(image->image, x - image->origin_x,
                    y - image->origin_y, canvas.x, canvas.y, 240, 320);
            }
        }
        paint_frame(surface, frame, canvas, 0, story.portrait_frame, x, y);
        paint_frame(surface, frame, canvas, 1, story.portrait_badge, x + 90, y - 6);
    }
}

void draw_story_text(HDC hdc, const FrameState& frame, const RECT& viewport) {
    const auto& story = frame.story;
    if (!story.active) {
        return;
    }
    const StoryCanvas canvas{
        viewport.left + (viewport.right - viewport.left - 240) / 2,
        viewport.top + (viewport.bottom - viewport.top - 320) / 2};
    const int saved_dc = SaveDC(hdc);
    IntersectClipRect(hdc, canvas.x, canvas.y, canvas.x + 240, canvas.y + 320);
    if (story.dialogue.visible) {
        const auto measure = dialogue_measure(hdc, frame);
        const int text_x = canvas.x + (story.dialogue.hint ? 8 : story.dialogue.x + 2);
        const int text_y = canvas.y + (story.dialogue.hint ? 212 : story.dialogue.y + 15);
        draw_game_text(hdc, frame,
            RECT{text_x, text_y, text_x + (story.dialogue.hint ? 220 : 222),
                std::min(canvas.y + 320, text_y + measure.content_height + 3)},
            measure.text, RGB(255, 255, 255), 1, DT_LEFT | DT_WORDBREAK,
            GameTextStyle::StorySmall);
        if (story.dialogue.hint) {
            const auto label = localized(frame, 30);
            // Original label position is (19, 200) with the system font's -12 adjustment.
            const int label_y = canvas.y + (uses_chinese_font(frame) ? 188 : 185);
            draw_game_text(hdc, frame,
                RECT{canvas.x + 19, label_y, canvas.x + 210, canvas.y + 207},
                label, RGB(255, 255, 255), 1, DT_LEFT | DT_SINGLELINE, GameTextStyle::StorySmall);
        }
    }
    if (story.skip_label) {
        const auto label = localized(frame, 65);
        const int label_y = uses_chinese_font(frame) ? 318 - measure_game_text(
            hdc, frame, label, 128, 1, DT_SINGLELINE, GameTextStyle::StorySmall).cy : 302;
        draw_game_text(hdc, frame,
            RECT{canvas.x + 2, canvas.y + label_y, canvas.x + 130, canvas.y + 320},
            label, RGB(255, 255, 255), 1, DT_LEFT | DT_SINGLELINE, GameTextStyle::StorySmall);
    }
    if (saved_dc != 0) {
        RestoreDC(hdc, saved_dc);
    }
}

}  // namespace dr::win
