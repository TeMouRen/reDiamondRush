#pragma once

#include <cstdint>
#include <vector>

namespace dr {

struct DecodedImage {
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::vector<std::uint32_t> argb;
};

}  // namespace dr
