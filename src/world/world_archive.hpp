#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dr {

struct WorldLevel final {
    std::uint8_t world_index = 0;
    std::uint16_t archive_level_index = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    std::vector<std::uint8_t> base_tiles;
    std::vector<std::int32_t> state_tiles;
    std::vector<std::int32_t> trigger_tiles;
    // Runtime-generated environment cells such as the original f203e water grid.
    std::vector<std::int32_t> environment_tiles;

    [[nodiscard]] std::size_t tile_count() const noexcept {
        return static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    }
};

struct WorldArchive final {
    std::string file_name;
    std::uint8_t format_version = 0;
    std::uint8_t level_count = 0;
    std::vector<WorldLevel> levels;
};

struct WorldLevelSummary final {
    std::size_t collectible_tiles = 0;
    std::size_t diamond_value = 0;
    std::size_t marker_tiles = 0;
};

[[nodiscard]] std::optional<WorldArchive> load_world_archive(
    const std::filesystem::path& path,
    std::string& error);
[[nodiscard]] WorldLevelSummary summarize_world_level(const WorldLevel& level);

} // namespace dr
