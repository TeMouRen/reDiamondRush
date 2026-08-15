#include "core/text_catalog.hpp"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <utility>

namespace dr {

namespace {

using ByteBuffer = std::vector<std::uint8_t>;

std::uint16_t read_u16_be(const ByteBuffer& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(bytes[offset]) << 8) |
        static_cast<std::uint16_t>(bytes[offset + 1]));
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
    if (!bytes.empty()) {
        stream.read(
            reinterpret_cast<char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    }
    return bytes;
}

void append_utf8(std::string& output, char32_t codepoint) {
    if (codepoint <= 0x7F) {
        output.push_back(static_cast<char>(codepoint));
    } else if (codepoint <= 0x7FF) {
        output.push_back(static_cast<char>(0xC0 | (codepoint >> 6)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint <= 0xFFFF) {
        output.push_back(static_cast<char>(0xE0 | (codepoint >> 12)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    } else {
        output.push_back(static_cast<char>(0xF0 | (codepoint >> 18)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F)));
        output.push_back(static_cast<char>(0x80 | (codepoint & 0x3F)));
    }
}

std::optional<std::vector<char16_t>> decode_modified_utf16(
    const ByteBuffer& bytes,
    std::size_t offset,
    std::size_t length) {
    std::vector<char16_t> units;
    const auto end = offset + length;
    std::size_t cursor = offset;
    while (cursor < end) {
        const auto first = bytes[cursor++];
        if ((first & 0x80u) == 0) {
            if (first == 0) {
                return std::nullopt;
            }
            units.push_back(static_cast<char16_t>(first));
            continue;
        }
        if ((first & 0xE0u) == 0xC0u && cursor < end) {
            const auto second = bytes[cursor++];
            if ((second & 0xC0u) != 0x80u) {
                return std::nullopt;
            }
            const auto unit = static_cast<std::uint16_t>(
                ((first & 0x1Fu) << 6) | (second & 0x3Fu));
            if (unit < 0x80 && unit != 0) {
                return std::nullopt;
            }
            units.push_back(static_cast<char16_t>(unit));
            continue;
        }
        if ((first & 0xF0u) == 0xE0u && cursor + 1 < end) {
            const auto second = bytes[cursor++];
            const auto third = bytes[cursor++];
            if ((second & 0xC0u) != 0x80u || (third & 0xC0u) != 0x80u) {
                return std::nullopt;
            }
            const auto unit = static_cast<std::uint16_t>(
                ((first & 0x0Fu) << 12) |
                ((second & 0x3Fu) << 6) |
                (third & 0x3Fu));
            if (unit < 0x800) {
                return std::nullopt;
            }
            units.push_back(static_cast<char16_t>(unit));
            continue;
        }
        return std::nullopt;
    }
    return units;
}

std::optional<std::string> decode_modified_utf8(
    const ByteBuffer& bytes,
    std::size_t offset,
    std::size_t length) {
    const auto units = decode_modified_utf16(bytes, offset, length);
    if (!units) {
        return std::nullopt;
    }

    std::string output;
    for (std::size_t index = 0; index < units->size(); ++index) {
        const auto unit = static_cast<std::uint16_t>((*units)[index]);
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            if (index + 1 >= units->size()) {
                return std::nullopt;
            }
            const auto low = static_cast<std::uint16_t>((*units)[index + 1]);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                const auto codepoint = static_cast<char32_t>(
                    0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00));
                append_utf8(output, codepoint);
                ++index;
                continue;
            }
            return std::nullopt;
        }
        if (unit >= 0xDC00 && unit <= 0xDFFF) {
            return std::nullopt;
        }
        append_utf8(output, unit);
    }
    return output;
}

std::optional<TextCatalog> parse_catalog(
    const std::filesystem::path& path,
    std::string& error) {
    const auto bytes = read_file(path);
    if (bytes.size() < 2) {
        error = path.filename().string() + " is missing or too small";
        return std::nullopt;
    }

    const auto first_offset = read_u16_be(bytes, 0);
    if (first_offset < 2 || first_offset > bytes.size() || (first_offset % 2) != 0) {
        error = path.filename().string() + " has an invalid offset table";
        return std::nullopt;
    }

    const auto count = static_cast<std::size_t>(first_offset / 2);
    std::vector<std::string> entries;
    entries.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const auto entry_offset = static_cast<std::size_t>(read_u16_be(bytes, index * 2));
        if (entry_offset + 2 > bytes.size()) {
            error = path.filename().string() + " entry " + std::to_string(index) +
                " points outside the file";
            return std::nullopt;
        }
        const auto entry_length = static_cast<std::size_t>(read_u16_be(bytes, entry_offset));
        if (entry_offset + 2 + entry_length > bytes.size()) {
            error = path.filename().string() + " entry " + std::to_string(index) +
                " is truncated";
            return std::nullopt;
        }
        const auto text = decode_modified_utf8(bytes, entry_offset + 2, entry_length);
        if (!text) {
            error = path.filename().string() + " entry " + std::to_string(index) +
                " has invalid modified UTF-8";
            return std::nullopt;
        }
        entries.push_back(*text);
    }
    return TextCatalog(path.filename().string(), std::move(entries));
}

} // namespace

TextCatalog::TextCatalog(std::string file_name, std::vector<std::string> entries)
    : file_name_(std::move(file_name)), entries_(std::move(entries)) {}

std::optional<TextCatalog> TextCatalog::load(
    const std::filesystem::path& resource_root,
    std::string_view locale,
    std::string& error) {
    error.clear();
    if (!locale.empty() && locale != "xx") {
        const auto localized_path = resource_root / ("lang." + std::string(locale));
        std::error_code filesystem_error;
        if (std::filesystem::is_regular_file(localized_path, filesystem_error)) {
            return parse_catalog(localized_path, error);
        }
        const auto separator = locale.find_first_of("-_");
        if (separator != std::string_view::npos && separator > 0) {
            const auto language_path =
                resource_root / ("lang." + std::string(locale.substr(0, separator)));
            filesystem_error.clear();
            if (std::filesystem::is_regular_file(language_path, filesystem_error)) {
                return parse_catalog(language_path, error);
            }
        }
    }
    return parse_catalog(resource_root / "lang.xx", error);
}

const std::string& TextCatalog::file_name() const noexcept {
    return file_name_;
}

const std::vector<std::string>& TextCatalog::entries() const noexcept {
    return entries_;
}

std::string_view TextCatalog::text(std::size_t index) const noexcept {
    return index < entries_.size() ? entries_[index] : std::string_view{};
}

} // namespace dr
