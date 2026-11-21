#pragma once

#include "render/win_render_private.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace dr::win {
namespace map_counter_detail {

// Raw X3 captures menu4/menu7: one row holds eight 4-bit white coverage
// samples, leftmost pixel first. 4, 6 and 8 are approximations; the captures
// show the other glyphs. Only the slash descends below the tenth row.
using Glyph = std::array<std::uint32_t, 13>;
inline constexpr Glyph glyphs[] = {
    {0x07EFFE50u, 0x6FA12DF2u, 0xCF1004F9u, 0xFD0000FCu, 0xFC0000FCu,
     0xFC0000FCu, 0xFE0001FCu, 0xCF1005F9u, 0x6FA22DF3u, 0x08EFFE50u},
    {0x003FC000u, 0x06FFC000u, 0x0F9FC000u, 0x000FC000u, 0x000FC000u,
     0x000FC000u, 0x000FC000u, 0x000FC000u, 0x000FC000u, 0x0FFFFFC0u},
    {0x4BFFFE81u, 0xFA5005FAu, 0x000000FCu, 0x000009F7u, 0x0004CF50u,
     0x009FB100u, 0x0DD40000u, 0x8F400000u, 0xFE000000u, 0xFFFFFFFCu},
    {0x4AEFFB30u, 0xFA502AF4u, 0x000000FCu, 0x00004BD3u, 0x0FFFFF50u,
     0x00015DF3u, 0x000001FAu, 0x000001FAu, 0xFA502BF2u, 0x39FFFA20u},
    {0x0000BFC0u, 0x0006FFC0u, 0x002F9FC0u, 0x00CF1FC0u, 0x06F50FC0u,
     0x2F900FC0u, 0xAFFFFFFCu, 0x00000FC0u, 0x00000FC0u, 0x00000FC0u},
    {0xFFFFFFFCu, 0xFC000000u, 0xFC000000u, 0xFC000000u, 0xFFFFFB30u,
     0x00004CF2u, 0x000001FAu, 0x000001FAu, 0xFA503BF3u, 0x5DFFFB30u},
    {0x03BFFFF0u, 0x2FA30000u, 0x8F100000u, 0xCFCFFD40u, 0xCFB217F6u,
     0xCF1000EEu, 0xCF0000CFu, 0x9F4000FDu, 0x4FD21AF4u, 0x05DFFC30u},
    {0xFFFFFFFCu, 0x000003F9u, 0x00001ED0u, 0x00009F20u, 0x0004F800u,
     0x000CF100u, 0x003F9000u, 0x009F3000u, 0x00CF0000u, 0x00FC0000u},
    {0x05DFFD50u, 0x4FA12DF4u, 0x9F1004F9u, 0x4FA12AF4u, 0x06EFFE50u,
     0x6FA12DF2u, 0xCF1004F9u, 0xCF1004F9u, 0x6FA22DF3u, 0x08EFFE50u},
    {0x03CFFD50u, 0x4FA12DF4u, 0xDF0004F9u, 0xFC0000FCu, 0xEE0001FCu,
     0x6F712BFCu, 0x04DFFCFCu, 0x000001F8u, 0x00003AF2u, 0x0FFFFB30u},
    {0x00000FE0u, 0x00005F90u, 0x0000AF30u, 0x0000FE00u, 0x0005F700u,
     0x000AF200u, 0x001FD000u, 0x006F7000u, 0x00BF2000u, 0x01FD0000u,
     0x06F60000u, 0x0BF10000u, 0x1FB00000u},
};

constexpr int advance(wchar_t ch) {
    return ch == L'/' ? 6 : ch >= L'0' && ch <= L'9' ? 9 : 0;
}

}  // namespace map_counter_detail

[[nodiscard]] inline int map_counter_width(std::wstring_view text) {
    int width = 0;
    for (wchar_t ch : text) {
        width += map_counter_detail::advance(ch);
    }
    return width;
}

inline void draw_map_counter(SoftwareSurface& surface, int left, int ink_top, std::wstring_view text) {
    for (wchar_t ch : text) {
        const int advance = map_counter_detail::advance(ch);
        if (advance == 0) {
            continue;
        }
        const bool slash = ch == L'/';
        const auto& glyph = map_counter_detail::glyphs[slash ? 10 : ch - L'0'];
        const int ink_left = left + (slash ? -1 : 1);
        for (int y = 0; y < (slash ? 13 : 10); ++y) {
            for (int x = 0; x < 8; ++x) {
                const auto coverage = (glyph[y] >> (28 - 4 * x)) & 15u;
                if (coverage != 0) {
                    surface.blend_fill(ink_left + x, ink_top + y, 1, 1, 0xFFFFFFFFu,
                                       static_cast<std::uint8_t>(coverage * 17));
                }
            }
        }
        left += advance;
    }
}

}  // namespace dr::win
