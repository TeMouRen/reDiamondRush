#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dr {

struct WorldMapLink {
    std::uint8_t x = 0;
    std::uint8_t y = 0;
};

struct WorldMapNode {
    std::uint8_t x = 0;
    std::uint8_t y = 0;
    std::uint8_t kind = 0;
    std::uint8_t value = 0;
    std::uint8_t link_count = 0;
    std::vector<WorldMapLink> links;
};

struct WorldMap {
    std::string file_name;
    std::uint16_t payload_bytes = 0;
    std::uint8_t record_count = 0;
    std::uint8_t minimum_gate = 0;
    std::vector<WorldMapNode> nodes;
};

std::optional<WorldMap> load_world_map(
    const std::filesystem::path& path,
    std::string& error);

}  // namespace dr
