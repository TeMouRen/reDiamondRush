#include "world/world_archive.hpp"

#include <fstream>
#include <limits>

namespace dr {
namespace {

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return {};
    }
    stream.seekg(0, std::ios::end);
    const auto end = stream.tellg();
    if (end < 0) {
        return {};
    }
    stream.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end));
    if (!bytes.empty()) {
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!stream) {
        return {};
    }
    return bytes;
}

std::uint16_t read_u16_le(const std::vector<std::uint8_t>& bytes, std::size_t& cursor) {
    const auto value = static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[cursor]) |
        (static_cast<std::uint16_t>(bytes[cursor + 1]) << 8));
    cursor += 2;
    return value;
}

bool fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

std::uint8_t world_index_from_file_name(const std::string& file_name) noexcept {
    if (file_name.size() >= 2 && file_name[0] == 'w' &&
        file_name[1] >= '0' && file_name[1] <= '2') {
        return static_cast<std::uint8_t>(file_name[1] - '0');
    }
    return 0;
}

bool read_layer(
    const std::vector<std::uint8_t>& bytes,
    std::size_t& cursor,
    std::size_t tile_count,
    std::vector<std::uint8_t>& output,
    const std::string& file_name,
    const char* layer_name,
    std::string& error) {
    if (tile_count > bytes.size() - cursor) {
        return fail(error, file_name + " is truncated in " + layer_name);
    }
    output.assign(
        bytes.begin() + static_cast<std::ptrdiff_t>(cursor),
        bytes.begin() + static_cast<std::ptrdiff_t>(cursor + tile_count));
    cursor += tile_count;
    return true;
}

bool read_signed_layer(
    const std::vector<std::uint8_t>& bytes,
    std::size_t& cursor,
    std::size_t tile_count,
    std::vector<std::int32_t>& output,
    const std::string& file_name,
    const char* layer_name,
    std::string& error) {
    if (tile_count > bytes.size() - cursor) {
        return fail(error, file_name + " is truncated in " + layer_name);
    }
    output.resize(tile_count);
    for (std::size_t index = 0; index < tile_count; ++index) {
        const auto value = bytes[cursor + index];
        output[index] = value < 128 ? value : static_cast<std::int32_t>(value) - 256;
    }
    cursor += tile_count;
    return true;
}

} // namespace

std::optional<WorldArchive> load_world_archive(
    const std::filesystem::path& path,
    std::string& error) {
    error.clear();
    const auto bytes = read_file(path);
    const auto file_name = path.filename().string();
    if (bytes.size() < 2) {
        error = file_name + " is missing or too small";
        return std::nullopt;
    }

    WorldArchive archive;
    archive.file_name = file_name;
    archive.format_version = bytes[0];
    archive.level_count = bytes[1];
    if (archive.format_version != 1) {
        error = file_name + " uses unsupported world format version " +
            std::to_string(archive.format_version);
        return std::nullopt;
    }

    std::size_t cursor = 2;
    archive.levels.reserve(archive.level_count);
    for (std::size_t level_index = 0; level_index < archive.level_count; ++level_index) {
        if (bytes.size() - cursor < 4) {
            error = file_name + " is truncated before level " + std::to_string(level_index);
            return std::nullopt;
        }

        WorldLevel level;
        level.world_index = world_index_from_file_name(file_name);
        level.archive_level_index = static_cast<std::uint16_t>(level_index);
        level.width = read_u16_le(bytes, cursor);
        level.height = read_u16_le(bytes, cursor);
        const auto tile_count = level.tile_count();
        if (level.width == 0 || level.height == 0 ||
            tile_count > std::numeric_limits<std::size_t>::max() / 3u) {
            error = file_name + " contains invalid dimensions at level " +
                std::to_string(level_index);
            return std::nullopt;
        }

        if (!read_layer(bytes, cursor, tile_count, level.base_tiles, file_name, "base layer", error) ||
            !read_signed_layer(bytes, cursor, tile_count, level.state_tiles, file_name, "state layer", error) ||
            !read_signed_layer(bytes, cursor, tile_count, level.trigger_tiles, file_name, "trigger layer", error)) {
            return std::nullopt;
        }
        level.environment_tiles.assign(tile_count, 0);
        archive.levels.push_back(std::move(level));
    }

    if (cursor != bytes.size()) {
        error = file_name + " has trailing bytes after the last level";
        return std::nullopt;
    }
    return archive;
}

WorldLevelSummary summarize_world_level(const WorldLevel& level) {
    WorldLevelSummary summary;
    for (std::size_t index = 0; index < level.base_tiles.size(); ++index) {
        const auto tile = level.base_tiles[index];
        if (tile == 2) {
            ++summary.collectible_tiles;
        } else if (tile == 1) {
            ++summary.diamond_value;
        } else if (tile == 41) {
            summary.diamond_value += level.state_tiles[index] > 0
                ? static_cast<std::size_t>(level.state_tiles[index]) : 1u;
        }
    }
    for (const auto tile : level.trigger_tiles) {
        const auto code = tile & 0xff;
        if (code == 14 || code == 33) {
            ++summary.marker_tiles;
        }
    }
    return summary;
}

} // namespace dr
