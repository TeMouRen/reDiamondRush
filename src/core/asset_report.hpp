#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace dr {

struct PackEntrySummary {
    std::uint32_t offset = 0;
    std::uint32_t length = 0;
};

struct PackSummary {
    std::string file_name;
    std::uint8_t entry_count = 0;
    std::vector<PackEntrySummary> entries;
    std::string first_entry_tag;
    std::uint64_t total_payload_bytes = 0;
};

struct SpriteBlobSummary {
    std::uint16_t image_count = 0;
    std::uint16_t module_count = 0;
    std::uint16_t composition_count = 0;
    std::uint16_t mapping_count = 0;
    std::uint16_t animation_count = 0;
    std::uint16_t palette_format = 0;
    std::uint8_t palette_count = 0;
    std::uint8_t colors_per_palette = 0;
    std::uint16_t pixel_codec = 0;
    std::uint32_t pixel_payload_bytes = 0;
};

struct LanguagePackSummary {
    std::string file_name;
    std::uint16_t string_count = 0;
    std::vector<std::string> preview_strings;
};

struct AssetReport {
    bool found = false;
    bool target_manifest_valid = false;
    std::filesystem::path root;
    std::size_t file_count = 0;
    std::uint64_t total_bytes = 0;
    std::size_t target_manifest_file_count = 0;
    std::uint64_t target_manifest_bytes = 0;
    std::uint64_t target_manifest_fingerprint = 0;
    std::size_t mc_size = 0;
    std::vector<std::string> errors;
    std::optional<LanguagePackSummary> language;
    std::optional<PackSummary> sound_pack;
    std::optional<PackSummary> ui_pack;
    std::optional<SpriteBlobSummary> ui_sprite_blob;
};

AssetReport inspect_assets(const std::filesystem::path& resource_root);

std::optional<std::vector<std::uint8_t>> read_pack_entry(
    const std::filesystem::path& path,
    std::size_t index,
    std::string& error);

}  // namespace dr
