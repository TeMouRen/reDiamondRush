#include "world/world_map.hpp"

#include <fstream>

namespace dr {

namespace {

std::vector<std::uint8_t> read_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return {};
    }

    stream.seekg(0, std::ios::end);
    const auto size = static_cast<std::size_t>(stream.tellg());
    stream.seekg(0, std::ios::beg);

    std::vector<std::uint8_t> bytes(size);
    if (size > 0) {
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    }
    return bytes;
}

std::uint16_t read_u16_le(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset]) |
           (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
}

}  // namespace

std::optional<WorldMap> load_world_map(const std::filesystem::path& path, std::string& error) {
    error.clear();

    const auto bytes = read_file(path);
    if (bytes.size() < 3) {
        error = path.filename().string() + " is missing or too small";
        return std::nullopt;
    }

    const auto payload_bytes = read_u16_le(bytes, 0);
    const auto record_count = bytes[2];
    if (bytes.size() != static_cast<std::size_t>(payload_bytes) + 3u) {
        error = path.filename().string() + " has an unexpected payload size";
        return std::nullopt;
    }

    WorldMap map;
    map.file_name = path.filename().string();
    map.payload_bytes = payload_bytes;
    map.record_count = record_count;
    map.nodes.reserve(record_count);

    std::size_t cursor = 3;
    std::uint8_t minimum_gate = 0xFF;

    for (std::size_t index = 0; index < record_count; ++index) {
        if (cursor + 5 > bytes.size()) {
            error = path.filename().string() + " is truncated in record header";
            return std::nullopt;
        }

        WorldMapNode node;
        node.x = bytes[cursor++];
        node.y = bytes[cursor++];
        node.kind = bytes[cursor++];
        node.value = bytes[cursor++];
        node.link_count = bytes[cursor++];
        if (node.kind == 1 && node.value < minimum_gate) {
            minimum_gate = node.value;
        }

        if (node.x >= 12 || node.y >= 12) {
            error = path.filename().string() + " contains a node outside the 12x12 map grid";
            return std::nullopt;
        }

        if (cursor + static_cast<std::size_t>(node.link_count) * 2u > bytes.size()) {
            error = path.filename().string() + " is truncated in record links";
            return std::nullopt;
        }

        node.links.reserve(node.link_count);
        for (std::size_t link = 0; link < node.link_count; ++link) {
            WorldMapLink edge;
            edge.x = bytes[cursor++];
            edge.y = bytes[cursor++];
            if (edge.x >= 12 || edge.y >= 12) {
                error = path.filename().string() + " contains a link outside the 12x12 map grid";
                return std::nullopt;
            }
            node.links.push_back(edge);
        }

        map.nodes.push_back(std::move(node));
    }

    if (cursor != bytes.size()) {
        error = path.filename().string() + " has trailing data after the last record";
        return std::nullopt;
    }

    map.minimum_gate = minimum_gate == 0xFF ? 0 : minimum_gate;
    return map;
}

}  // namespace dr
