#include "render/win_render_private.hpp"

#include <array>
#include <random>

namespace dr::win {
namespace {

constexpr int kWidth = render::CanvasViewport::kWidth;
constexpr int kHeight = render::CanvasViewport::kHeight;
constexpr auto kWhite = RGB(255, 255, 255);

void draw_diamond_rain(SoftwareSurface& surface, const FrameState& frame) {
    const auto* diamonds = find_sprite_blob(frame, "cm.f", 2);
    if (diamonds == nullptr || diamonds->compositions.empty() ||
        diamonds->modules_by_palette.empty() || diamonds->modules_by_palette[0].empty()) {
        return;
    }

    constexpr int columns = 12;
    constexpr int rows = 13;
    constexpr int step = 24;
    // The original adds 4 px per update, shifting rows only after passing 24.
    constexpr int ticks_per_row = step / 4 + 1;
    const auto tick = frame.ending.rain_ticks;
    const auto newest = tick / ticks_per_row;
    const int offset = static_cast<int>(tick % ticks_per_row) * 4;
    const auto animation = tick % diamonds->modules_by_palette[0].size();
    const auto* spinning = cached_composition(diamonds, animation, 0);
    const auto* still = cached_composition(diamonds, 0, 0);

    for (int row = 0; row < rows && static_cast<std::uint64_t>(row) <= newest; ++row) {
        // Seed by row so painting twice cannot change the drops already on screen.
        const auto generation = static_cast<std::uint32_t>(newest - row) + 1u;
        std::minstd_rand random(generation * 0x9E3779B9u);
        std::array<bool, columns> occupied{};
        for (int drop = 0; drop < 3; ++drop) {
            auto column = random() % columns;
            while (occupied[column]) {
                column = random() % columns;
            }
            occupied[column] = true;
            const auto* sprite = random() % 2 == 0 ? spinning : still;
            blit_anchored(surface, sprite, static_cast<int>(column) * step,
                (row - 1) * step + offset);
        }
    }
}

}  // namespace

void draw_ending_screen(HDC hdc, const RECT& client, const FrameState& frame) {
    const auto& ending = frame.ending;
    SoftwareSurface surface(kWidth, kHeight,
        ending.wheel_visible ? 0xFF0B392Bu : ending.flash_color);
    if (ending.wheel_visible) {
        draw_seal_backdrop(surface, frame, ending.offset_y);
        blit_anchored(surface, cached_composition(find_sprite_blob(frame, "ms.f", 0), 11, 0),
            144, 159 + ending.offset_y);
    }
    for (std::size_t world = 0; world < kSealGemPositions.size(); ++world) {
        const auto [x, y] = kSealGemPositions[world];
        draw_seal_treasure(surface, frame, world, x, y + ending.offset_y);
    }
    if (ending.phase >= EndingPhase::Rain) {
        draw_diamond_rain(surface, frame);
    }

    GameTextLayout message;
    RECT bounds{};
    if (ending.phase == EndingPhase::Congratulations) {
        const auto text = localized(frame, 15) + L"\n" + localized(frame, 20);
        message = GameTextLayout(hdc, frame, text, 220, kWhite, 1,
            DT_CENTER | DT_WORDBREAK, GameTextStyle::StorySmall);
        const auto size = message.size();
        const int top = (kHeight - size.cy) / 2 + 12;
        draw_framed_panel(surface, find_sprite_blob(frame, "demoui.f", 0), 0, {0, 0},
            (kWidth - size.cx) / 2 - 3, top, size.cx + 6, size.cy + 8, 0xFF6C490Bu);
        bounds = RECT{client.left + 10, client.top + top, client.left + kWidth - 10,
            client.top + top + size.cy + 3};
    }
    surface.draw(hdc, client.left, client.top);
    message.draw(hdc, bounds);
}

void draw_credits_screen(HDC hdc, const RECT& client, const FrameState& frame) {
    SoftwareSurface surface(kWidth, kHeight, 0xFF000000u);
    blit_anchored(surface, cached_composition(find_sprite_blob(frame, "ui.f", 3), 0, 0), 223, 308);
    surface.draw(hdc, client.left, client.top);

    const int clip = SaveDC(hdc);
    if (clip == 0) {
        return;
    }
    IntersectClipRect(hdc, client.left, client.top, client.right, client.bottom);
    // Six shrinking bars at both edges screen the incoming and outgoing lines.
    int edge = 0;
    for (int height = 6; height > 0; --height) {
        ExcludeClipRect(hdc, client.left, client.top + edge, client.right,
            client.top + edge + height);
        ExcludeClipRect(hdc, client.left, client.bottom - edge - height, client.right,
            client.bottom - edge);
        edge += height + 1;
    }
    constexpr int line_height = 17;
    int y = 306 - frame.ending.credits_scroll;
    for (const auto& line : frame.ending.credits_lines) {
        if (y >= kHeight) {
            break;
        }
        if (y > -line_height && !line.empty()) {
            draw_game_text(hdc, frame, {client.left + 3, client.top + y,
                client.right - 3, client.top + y + line_height},
                std::wstring(line.begin(), line.end()), kWhite, 1,
                DT_CENTER | DT_SINGLELINE, GameTextStyle::StorySmall);
        }
        y += line_height;
    }
    RestoreDC(hdc, clip);
}

}  // namespace dr::win
