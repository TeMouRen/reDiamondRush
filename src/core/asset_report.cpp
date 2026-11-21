#include "core/asset_report.hpp"

#include "text/text_catalog.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <utility>

namespace dr {

namespace {

using ByteBuffer = std::vector<std::uint8_t>;

std::uint16_t read_u16_le(const ByteBuffer& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset]) |
           (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
}

std::uint32_t read_u32_le(const ByteBuffer& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

ByteBuffer read_file(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return {};
    }

    stream.seekg(0, std::ios::end);
    const auto size = static_cast<std::size_t>(stream.tellg());
    stream.seekg(0, std::ios::beg);

    ByteBuffer bytes(size);
    if (size > 0) {
        stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    }
    return bytes;
}

void count_files(const std::filesystem::path& root, std::size_t& file_count, std::uint64_t& total_bytes) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
        if (ec) {
            break;
        }
        if (!entry.is_regular_file()) {
            continue;
        }
        ++file_count;
        total_bytes += entry.file_size(ec);
    }
}

struct TargetManifestSummary final {
    std::size_t file_count = 0;
    std::uint64_t total_bytes = 0;
    std::uint64_t fingerprint = 14695981039346656037ull;
};

TargetManifestSummary target_manifest(const std::filesystem::path& root) {
    constexpr std::uint64_t kFnvPrime = 1099511628211ull;
    TargetManifestSummary summary;
    std::vector<std::pair<std::string, std::filesystem::path>> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(root, ec)) {
        if (ec) {
            break;
        }
        if (!entry.is_regular_file()) {
            continue;
        }
        const auto relative = entry.path().lexically_relative(root).generic_string();
        // Optional Windows fonts and sound banks are separate from the JAR.
        if (relative.starts_with("fonts/") || relative.starts_with("soundfonts/") ||
            relative == "NokiaPureS40HANS_Rg.ttf") {
            continue;
        }
        files.emplace_back(relative, entry.path());
    }
    std::sort(files.begin(), files.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });

    const auto mix = [&](std::uint8_t byte) {
        summary.fingerprint ^= byte;
        summary.fingerprint *= kFnvPrime;
    };
    for (const auto& [relative, path] : files) {
        for (const auto byte : relative) {
            mix(static_cast<std::uint8_t>(byte));
        }
        mix(0);
        std::ifstream stream(path, std::ios::binary);
        if (!stream) {
            continue;
        }
        std::array<char, 8192> buffer{};
        while (stream) {
            stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto count = stream.gcount();
            for (std::streamsize index = 0; index < count; ++index) {
                mix(static_cast<std::uint8_t>(buffer[static_cast<std::size_t>(index)]));
            }
            summary.total_bytes += static_cast<std::uint64_t>(count);
        }
        mix(0);
    }
    summary.file_count = files.size();
    return summary;
}

std::optional<LanguagePackSummary> parse_language_pack(
    const std::filesystem::path& path,
    std::vector<std::string>& errors) {
    std::string error;
    const auto catalog = TextCatalog::load(path.parent_path(), "xx", error);
    if (!catalog) {
        errors.push_back(error);
        return std::nullopt;
    }

    LanguagePackSummary summary;
    summary.file_name = catalog->file_name();
    summary.string_count = static_cast<std::uint16_t>(catalog->entries().size());

    const auto preview_count =
        std::min<std::size_t>(summary.string_count, static_cast<std::size_t>(3));
    for (std::size_t index = 0; index < preview_count; ++index) {
        summary.preview_strings.emplace_back(catalog->text(index));
    }

    return summary;
}

std::string printable_tag(const ByteBuffer& bytes) {
    if (bytes.size() < 4) {
        return "<short>";
    }

    bool ascii = true;
    for (std::size_t index = 0; index < 4; ++index) {
        const auto value = bytes[index];
        if (value < 32 || value > 126) {
            ascii = false;
            break;
        }
    }

    if (ascii) {
        return std::string(bytes.begin(), bytes.begin() + 4);
    }

    std::ostringstream out;
    out << std::hex << std::uppercase << std::setfill('0');
    for (std::size_t index = 0; index < std::min<std::size_t>(4, bytes.size()); ++index) {
        if (index > 0) {
            out << ' ';
        }
        out << std::setw(2) << static_cast<int>(bytes[index]);
    }
    return out.str();
}

std::optional<PackSummary> parse_pack(
    const std::filesystem::path& path,
    std::vector<std::string>& errors,
    ByteBuffer* first_entry_bytes = nullptr) {
    const auto bytes = read_file(path);
    if (bytes.empty()) {
        errors.push_back(path.filename().string() + " is missing or empty");
        return std::nullopt;
    }

    const std::uint8_t entry_count = bytes.front();
    const std::size_t header_size = 1u + static_cast<std::size_t>(entry_count) * 8u;
    if (bytes.size() < header_size) {
        errors.push_back(path.filename().string() + " has a truncated pack header");
        return std::nullopt;
    }

    PackSummary summary;
    summary.file_name = path.filename().string();
    summary.entry_count = entry_count;
    summary.entries.reserve(entry_count);

    for (std::size_t index = 0; index < entry_count; ++index) {
        const std::size_t entry_base = 1u + index * 8u;
        const auto offset = read_u32_le(bytes, entry_base);
        const auto length = read_u32_le(bytes, entry_base + 4u);
        summary.entries.push_back(PackEntrySummary{offset, length});
        summary.total_payload_bytes += length;

        const std::uint64_t absolute_end =
            static_cast<std::uint64_t>(header_size) + offset + length;
        if (absolute_end > bytes.size()) {
            errors.push_back(path.filename().string() + " entry " + std::to_string(index) +
                             " points outside the file");
            return std::nullopt;
        }
    }

    if (!summary.entries.empty()) {
        const auto& first = summary.entries.front();
        const auto payload_begin = header_size + first.offset;
        const auto payload_end = payload_begin + first.length;
        ByteBuffer blob(bytes.begin() + static_cast<std::ptrdiff_t>(payload_begin),
                        bytes.begin() + static_cast<std::ptrdiff_t>(payload_end));
        summary.first_entry_tag = printable_tag(blob);
        if (first_entry_bytes != nullptr) {
            *first_entry_bytes = std::move(blob);
        }
    }

    return summary;
}

std::optional<SpriteBlobSummary> parse_sprite_blob(
    const ByteBuffer& bytes,
    std::vector<std::string>& errors) {
    if (bytes.size() < 10) {
        errors.push_back("ui.f entry 0 is too small to be a sprite blob");
        return std::nullopt;
    }

    SpriteBlobSummary summary;
    summary.image_count = read_u16_le(bytes, 6);
    std::size_t cursor = 8;

    const auto advance = [&](std::size_t amount, const char* label) -> bool {
        if (cursor + amount > bytes.size()) {
            errors.push_back(std::string("ui.f entry 0 is truncated while reading ") + label);
            return false;
        }
        cursor += amount;
        return true;
    };

    if (!advance(static_cast<std::size_t>(summary.image_count) * 2u, "image dimensions")) {
        return std::nullopt;
    }

    if (cursor + 2 > bytes.size()) {
        errors.push_back("ui.f entry 0 is truncated before module metadata");
        return std::nullopt;
    }
    summary.module_count = read_u16_le(bytes, cursor);
    cursor += 2;
    if (!advance(static_cast<std::size_t>(summary.module_count) * 4u, "module metadata")) {
        return std::nullopt;
    }

    if (cursor + 2 > bytes.size()) {
        errors.push_back("ui.f entry 0 is truncated before composition metadata");
        return std::nullopt;
    }
    summary.composition_count = read_u16_le(bytes, cursor);
    cursor += 2;
    if (!advance(static_cast<std::size_t>(summary.composition_count) * 4u, "composition records")) {
        return std::nullopt;
    }
    if (!advance(static_cast<std::size_t>(summary.composition_count) * 4u, "composition transforms")) {
        return std::nullopt;
    }

    if (cursor + 2 > bytes.size()) {
        errors.push_back("ui.f entry 0 is truncated before mapping metadata");
        return std::nullopt;
    }
    summary.mapping_count = read_u16_le(bytes, cursor);
    cursor += 2;
    if (!advance(static_cast<std::size_t>(summary.mapping_count) * 5u, "mapping records")) {
        return std::nullopt;
    }

    if (cursor + 2 > bytes.size()) {
        errors.push_back("ui.f entry 0 is truncated before animation metadata");
        return std::nullopt;
    }
    summary.animation_count = read_u16_le(bytes, cursor);
    cursor += 2;
    if (!advance(static_cast<std::size_t>(summary.animation_count) * 4u, "animation records")) {
        return std::nullopt;
    }

    if (summary.image_count == 0) {
        return summary;
    }

    if (cursor + 4 > bytes.size()) {
        errors.push_back("ui.f entry 0 is truncated before palette metadata");
        return std::nullopt;
    }

    summary.palette_format = read_u16_le(bytes, cursor);
    cursor += 2;
    summary.palette_count = bytes[cursor++];
    summary.colors_per_palette = bytes[cursor++];

    std::size_t bytes_per_color = 0;
    switch (static_cast<std::int16_t>(summary.palette_format)) {
    case static_cast<std::int16_t>(0x8878):
        bytes_per_color = 4;
        break;
    case static_cast<std::int16_t>(0x4444):
    case static_cast<std::int16_t>(0x5515):
    case static_cast<std::int16_t>(0x6505):
        bytes_per_color = 2;
        break;
    default:
        bytes_per_color = 0;
        break;
    }

    if (bytes_per_color > 0) {
        if (!advance(static_cast<std::size_t>(summary.palette_count) *
                         static_cast<std::size_t>(summary.colors_per_palette) *
                         bytes_per_color,
                     "palette data")) {
            return std::nullopt;
        }
    }

    if (cursor + 2 > bytes.size()) {
        errors.push_back("ui.f entry 0 is truncated before pixel codec");
        return std::nullopt;
    }
    summary.pixel_codec = read_u16_le(bytes, cursor);
    cursor += 2;

    std::size_t scan = cursor;
    std::uint32_t pixel_bytes = 0;
    for (std::size_t index = 0; index < summary.image_count; ++index) {
        if (scan + 2 > bytes.size()) {
            errors.push_back("ui.f entry 0 is truncated before a pixel block header");
            return std::nullopt;
        }
        const auto block_size = read_u16_le(bytes, scan);
        scan += 2;
        pixel_bytes += block_size;
        if (scan + block_size > bytes.size()) {
            errors.push_back("ui.f entry 0 is truncated inside a pixel block");
            return std::nullopt;
        }
        scan += block_size;
    }
    summary.pixel_payload_bytes = pixel_bytes;
    if (!advance(scan - cursor, "pixel payload")) {
        return std::nullopt;
    }

    return summary;
}

}  // namespace

AssetReport inspect_assets(const std::filesystem::path& resource_root) {
    AssetReport report;

    if (resource_root.empty() ||
        !std::filesystem::is_regular_file(resource_root / "mc") ||
        !std::filesystem::is_regular_file(resource_root / "lang.xx")) {
        report.errors.push_back("Resource directory is not configured or is incomplete");
        return report;
    }

    report.found = true;
    report.root = resource_root;
    count_files(report.root, report.file_count, report.total_bytes);
    const auto manifest = target_manifest(report.root);
    report.target_manifest_file_count = manifest.file_count;
    report.target_manifest_bytes = manifest.total_bytes;
    report.target_manifest_fingerprint = manifest.fingerprint;
    constexpr std::size_t kTargetFileCount = 50;
    constexpr std::uint64_t kTargetBytes = 654840;
    constexpr std::uint64_t kTargetFingerprint = 0xC1A99F72A45EF960ull;
    report.target_manifest_valid =
        manifest.file_count == kTargetFileCount &&
        manifest.total_bytes == kTargetBytes &&
        manifest.fingerprint == kTargetFingerprint;
    if (!report.target_manifest_valid) {
        report.errors.push_back(
            "resource manifest mismatch: expected target JAR file set (50 files, "
            "654840 bytes, fingerprint C1A99F72A45EF960)");
        report.found = false;
        return report;
    }

    const auto mc_path = report.root / "mc";
    if (std::error_code ec; std::filesystem::exists(mc_path, ec)) {
        report.mc_size = static_cast<std::size_t>(std::filesystem::file_size(mc_path, ec));
    } else {
        report.errors.push_back("mc is missing");
    }

    report.language = parse_language_pack(report.root / "lang.xx", report.errors);

    report.sound_pack = parse_pack(report.root / "snd.f", report.errors, nullptr);

    ByteBuffer ui_first_entry;
    report.ui_pack = parse_pack(report.root / "ui.f", report.errors, &ui_first_entry);
    if (!ui_first_entry.empty()) {
        report.ui_sprite_blob = parse_sprite_blob(ui_first_entry, report.errors);
    }

    return report;
}

std::optional<std::vector<std::uint8_t>> read_pack_entry(
    const std::filesystem::path& path,
    std::size_t index,
    std::string& error) {
    error.clear();
    const auto bytes = read_file(path);
    if (bytes.empty()) {
        error = path.filename().string() + " is missing or empty";
        return std::nullopt;
    }

    const auto entry_count = static_cast<std::size_t>(bytes.front());
    if (index >= entry_count) {
        error = path.filename().string() + " does not contain entry " + std::to_string(index);
        return std::nullopt;
    }

    const std::size_t header_size = 1u + entry_count * 8u;
    if (bytes.size() < header_size) {
        error = path.filename().string() + " has a truncated pack header";
        return std::nullopt;
    }

    const std::size_t entry_base = 1u + index * 8u;
    const auto offset = read_u32_le(bytes, entry_base);
    const auto length = read_u32_le(bytes, entry_base + 4u);
    const auto payload_begin = static_cast<std::uint64_t>(header_size) + offset;
    const auto payload_end = payload_begin + length;
    if (payload_end > bytes.size()) {
        error = path.filename().string() + " entry " + std::to_string(index) +
                " points outside the file";
        return std::nullopt;
    }

    return std::vector<std::uint8_t>(
        bytes.begin() + static_cast<std::ptrdiff_t>(payload_begin),
        bytes.begin() + static_cast<std::ptrdiff_t>(payload_end));
}

}  // namespace dr
