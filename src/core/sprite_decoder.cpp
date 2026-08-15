#include "core/sprite_decoder.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <limits>
#include <sstream>

#include "core/asset_report.hpp"

namespace dr {

namespace {

class Reader {
public:
    explicit Reader(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}

    [[nodiscard]] bool read_u8(std::uint8_t& value) {
        if (cursor_ >= bytes_.size()) {
            return false;
        }
        value = bytes_[cursor_++];
        return true;
    }

    [[nodiscard]] bool read_u16_le(std::uint16_t& value) {
        if (bytes_.size() - cursor_ < 2) {
            return false;
        }
        value = static_cast<std::uint16_t>(bytes_[cursor_]) |
                (static_cast<std::uint16_t>(bytes_[cursor_ + 1]) << 8);
        cursor_ += 2;
        return true;
    }

    [[nodiscard]] bool skip(std::size_t amount) {
        if (amount > bytes_.size() - cursor_) {
            return false;
        }
        cursor_ += amount;
        return true;
    }

    [[nodiscard]] bool read_bytes(std::size_t amount, std::vector<std::uint8_t>& output) {
        if (amount > bytes_.size() - cursor_) {
            return false;
        }
        output.assign(
            bytes_.begin() + static_cast<std::ptrdiff_t>(cursor_),
            bytes_.begin() + static_cast<std::ptrdiff_t>(cursor_ + amount));
        cursor_ += amount;
        return true;
    }

    [[nodiscard]] std::size_t position() const {
        return cursor_;
    }

private:
    const std::vector<std::uint8_t>& bytes_;
    std::size_t cursor_ = 0;
};

bool fail(std::string& error, std::string message) {
    error = std::move(message);
    return false;
}

std::uint32_t decode_color(std::uint16_t format, const std::vector<std::uint8_t>& bytes) {
    const auto read_u16 = [&]() {
        return static_cast<std::uint16_t>(bytes[0]) |
               (static_cast<std::uint16_t>(bytes[1]) << 8);
    };

    switch (format) {
    case 0x8878:
    case 0x8888: {
        return static_cast<std::uint32_t>(bytes[0]) |
               (static_cast<std::uint32_t>(bytes[1]) << 8) |
               (static_cast<std::uint32_t>(bytes[2]) << 16) |
               (static_cast<std::uint32_t>(bytes[3]) << 24);
    }
    case 0x4444: {
        const auto value = read_u16();
        const auto alpha = static_cast<std::uint32_t>((value >> 12) & 0x0F) * 0x11;
        const auto red = static_cast<std::uint32_t>((value >> 8) & 0x0F) * 0x11;
        const auto green = static_cast<std::uint32_t>((value >> 4) & 0x0F) * 0x11;
        const auto blue = static_cast<std::uint32_t>(value & 0x0F) * 0x11;
        return (alpha << 24) | (red << 16) | (green << 8) | blue;
    }
    case 0x5515: {
        const auto value = read_u16();
        const auto alpha = (value & 0x8000u) != 0 ? 0xFF000000u : 0u;
        return alpha |
               ((static_cast<std::uint32_t>(value) & 0x7C00u) << 9) |
               ((static_cast<std::uint32_t>(value) & 0x03E0u) << 6) |
               ((static_cast<std::uint32_t>(value) & 0x001Fu) << 3);
    }
    case 0x6505: {
        const auto value = read_u16();
        const auto alpha = value == 63519u ? 0u : 0xFF000000u;
        return alpha |
               ((static_cast<std::uint32_t>(value) & 0xF800u) << 8) |
               ((static_cast<std::uint32_t>(value) & 0x07E0u) << 5) |
               ((static_cast<std::uint32_t>(value) & 0x001Fu) << 3);
    }
    default:
        return 0;
    }
}

bool append_palette_index(
    std::vector<std::uint32_t>& output,
    std::size_t& output_cursor,
    const std::vector<std::uint32_t>& palette,
    std::uint8_t index,
    std::string& error) {
    if (output_cursor >= output.size()) {
        return true;
    }
    if (index >= palette.size()) {
        return fail(error, "sprite pixel data references a palette index outside the palette");
    }
    output[output_cursor++] = palette[index];
    return true;
}

bool decode_pixels(
    std::uint16_t codec,
    const std::vector<std::uint8_t>& block,
    const std::vector<std::uint32_t>& palette,
    std::size_t pixel_count,
    std::vector<std::uint32_t>& output,
    std::string& error) {
    std::size_t input_cursor = 0;
    std::size_t output_cursor = 0;

    const auto read_byte = [&](std::uint8_t& value) {
        if (input_cursor >= block.size()) {
            return false;
        }
        value = block[input_cursor++];
        return true;
    };

    const auto repeat_palette_index = [&](std::size_t count, std::uint8_t index) {
        for (std::size_t repeat = 0; repeat < count && output_cursor < pixel_count; ++repeat) {
            if (!append_palette_index(output, output_cursor, palette, index, error)) {
                return false;
            }
        }
        return true;
    };

    while (output_cursor < pixel_count) {
        std::uint8_t value = 0;
        switch (codec) {
        case 10225:
            if (!read_byte(value)) {
                return fail(error, "sprite RLE data ended before the image was decoded");
            }
            if (value > 127) {
                std::uint8_t index = 0;
                if (!read_byte(index)) {
                    return fail(error, "sprite RLE run is missing its palette index");
                }
                if (!repeat_palette_index(value - 128u, index)) {
                    return false;
                }
            } else if (!append_palette_index(output, output_cursor, palette, value, error)) {
                return false;
            }
            break;

        case 5632:
            if (!read_byte(value)) {
                return fail(error, "4-bit sprite data ended before the image was decoded");
            }
            if (!append_palette_index(output, output_cursor, palette, value >> 4, error) ||
                !append_palette_index(output, output_cursor, palette, value & 0x0F, error)) {
                return false;
            }
            break;

        case 1024:
            if (!read_byte(value)) {
                return fail(error, "2-bit sprite data ended before the image was decoded");
            }
            for (int shift = 6; shift >= 0 && output_cursor < pixel_count; shift -= 2) {
                if (!append_palette_index(
                        output,
                        output_cursor,
                        palette,
                        static_cast<std::uint8_t>((value >> shift) & 0x03),
                        error)) {
                    return false;
                }
            }
            break;

        case 512:
            if (!read_byte(value)) {
                return fail(error, "1-bit sprite data ended before the image was decoded");
            }
            for (int shift = 7; shift >= 0 && output_cursor < pixel_count; --shift) {
                if (!append_palette_index(
                        output,
                        output_cursor,
                        palette,
                        static_cast<std::uint8_t>((value >> shift) & 0x01),
                        error)) {
                    return false;
                }
            }
            break;

        case 22018:
            if (!read_byte(value) ||
                !append_palette_index(output, output_cursor, palette, value, error)) {
                if (error.empty()) {
                    error = "indexed sprite data ended before the image was decoded";
                }
                return false;
            }
            break;

        case 22258:
            if (!read_byte(value)) {
                return fail(error, "variable-length sprite data ended before the image was decoded");
            }
            if (value > 127) {
                const auto run_length = static_cast<std::size_t>(value - 128u);
                for (std::size_t repeat = 0; repeat < run_length && output_cursor < pixel_count;
                     ++repeat) {
                    std::uint8_t index = 0;
                    if (!read_byte(index) ||
                        !append_palette_index(output, output_cursor, palette, index, error)) {
                        if (error.empty()) {
                            error = "variable-length sprite run is missing its palette index";
                        }
                        return false;
                    }
                }
            } else {
                std::uint8_t index = 0;
                if (!read_byte(index)) {
                    return fail(error, "variable-length sprite run is missing its palette index");
                }
                if (!repeat_palette_index(value, index)) {
                    return false;
                }
            }
            break;

        default:
            return fail(error, "sprite blob uses an unsupported pixel codec " +
                                   std::to_string(codec));
        }
    }

    return true;
}

}  // namespace

std::optional<SpriteBlob> decode_sprite_blob_impl(
    const std::vector<std::uint8_t>& bytes,
    std::string& error,
    bool skip_invalid_animation_frames) {
    error.clear();
    if (bytes.size() < 10) {
        error = "sprite blob is too small";
        return std::nullopt;
    }

    const auto read_u16_at = [&](std::size_t offset) {
        return static_cast<std::uint16_t>(bytes[offset]) |
               (static_cast<std::uint16_t>(bytes[offset + 1]) << 8);
    };

    const auto image_count = read_u16_at(6);
    if (image_count == 0) {
        error = "sprite blob has no images";
        return std::nullopt;
    }

    Reader reader(bytes);
    if (!reader.skip(8)) {
        error = "sprite blob header is truncated";
        return std::nullopt;
    }

    std::vector<std::uint16_t> dimensions(static_cast<std::size_t>(image_count) * 2u);
    for (auto& dimension : dimensions) {
        std::uint8_t value = 0;
        if (!reader.read_u8(value)) {
            error = "sprite blob is truncated in image dimensions";
            return std::nullopt;
        }
        dimension = value;
    }

    std::uint16_t module_record_count = 0;
    std::vector<std::uint8_t> module_records;
    if (!reader.read_u16_le(module_record_count) ||
        !reader.read_bytes(static_cast<std::size_t>(module_record_count) * 4u, module_records)) {
        error = "sprite blob is truncated in module metadata";
        return std::nullopt;
    }

    std::uint16_t composition_count = 0;
    std::vector<std::uint8_t> composition_records;
    std::vector<std::uint8_t> composition_bounds;
    if (!reader.read_u16_le(composition_count) ||
        !reader.read_bytes(static_cast<std::size_t>(composition_count) * 4u, composition_records) ||
        !reader.read_bytes(static_cast<std::size_t>(composition_count) * 4u, composition_bounds)) {
        error = "sprite blob is truncated in composition metadata";
        return std::nullopt;
    }

    std::uint16_t mapping_count = 0;
    std::vector<std::uint8_t> mapping_records;
    if (!reader.read_u16_le(mapping_count) ||
        !reader.read_bytes(static_cast<std::size_t>(mapping_count) * 5u, mapping_records)) {
        error = "sprite blob is truncated in mapping metadata";
        return std::nullopt;
    }

    std::uint16_t animation_count = 0;
    std::vector<std::uint8_t> animation_records;
    if (!reader.read_u16_le(animation_count) ||
        !reader.read_bytes(static_cast<std::size_t>(animation_count) * 4u, animation_records)) {
        error = "sprite blob is truncated in animation metadata";
        return std::nullopt;
    }

    std::uint16_t palette_format = 0;
    std::uint8_t palette_count = 0;
    std::uint8_t colors_per_palette = 0;
    if (!reader.read_u16_le(palette_format) ||
        !reader.read_u8(palette_count) ||
        !reader.read_u8(colors_per_palette)) {
        error = "sprite blob is truncated in palette metadata";
        return std::nullopt;
    }
    if (palette_count == 0 || colors_per_palette == 0) {
        error = "sprite blob has an empty palette";
        return std::nullopt;
    }
    if (palette_count > 16) {
        error = "sprite blob has more than the 16 palettes supported by the original";
        return std::nullopt;
    }

    std::size_t bytes_per_color = 0;
    switch (palette_format) {
    case 0x8878:
    case 0x8888:
        bytes_per_color = 4;
        break;
    case 0x4444:
    case 0x5515:
    case 0x6505:
        bytes_per_color = 2;
        break;
    default:
        error = "sprite blob uses an unsupported palette format " +
                std::to_string(palette_format);
        return std::nullopt;
    }

    const auto palette_size =
        static_cast<std::size_t>(palette_count) * static_cast<std::size_t>(colors_per_palette);
    std::vector<std::vector<std::uint32_t>> palettes(palette_count);
    for (auto& palette : palettes) {
        palette.reserve(colors_per_palette);
        for (std::size_t color = 0; color < colors_per_palette; ++color) {
            std::vector<std::uint8_t> encoded_color;
            if (!reader.read_bytes(bytes_per_color, encoded_color)) {
                error = "sprite blob is truncated in palette data";
                return std::nullopt;
            }
            palette.push_back(decode_color(palette_format, encoded_color));
        }
    }

    std::uint16_t codec = 0;
    if (!reader.read_u16_le(codec)) {
        error = "sprite blob is truncated before the pixel codec";
        return std::nullopt;
    }

    std::vector<std::vector<std::uint8_t>> pixel_blocks;
    pixel_blocks.reserve(image_count);
    for (std::size_t image = 0; image < image_count; ++image) {
        std::uint16_t block_size = 0;
        if (!reader.read_u16_le(block_size)) {
            error = "sprite blob is truncated before a pixel block header";
            return std::nullopt;
        }

        std::vector<std::uint8_t> block;
        if (!reader.read_bytes(block_size, block)) {
            error = "sprite blob is truncated inside a pixel block";
            return std::nullopt;
        }
        pixel_blocks.push_back(std::move(block));
    }

    SpriteBlob blob;
    blob.palette_format = palette_format;
    blob.pixel_codec = codec;
    blob.palette_count = palette_count;
    blob.colors_per_palette = colors_per_palette;
    blob.modules_by_palette.resize(palette_count);
    for (std::size_t palette_index = 0; palette_index < palette_count; ++palette_index) {
        auto& modules = blob.modules_by_palette[palette_index];
        modules.reserve(image_count);
        for (std::size_t image_index = 0; image_index < image_count; ++image_index) {
            const auto width = dimensions[image_index * 2u];
            const auto height = dimensions[image_index * 2u + 1u];
            const auto pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
            if (pixel_count == 0) {
                error = "sprite module " + std::to_string(image_index) + " has zero dimensions";
                return std::nullopt;
            }
            DecodedImage image;
            image.width = width;
            image.height = height;
            image.argb.resize(pixel_count);
            if (!decode_pixels(
                    codec,
                    pixel_blocks[image_index],
                    palettes[palette_index],
                    pixel_count,
                    image.argb,
                    error)) {
                error = "sprite module " + std::to_string(image_index) + ": " + error;
                return std::nullopt;
            }
            modules.push_back(std::move(image));
        }
    }

    blob.compositions.reserve(composition_count);
    for (std::size_t composition_index = 0;
         composition_index < composition_count;
         ++composition_index) {
        const auto record = composition_index * 4u;
        const auto part_count = composition_records[record];
        const auto part_offset = static_cast<std::uint16_t>(composition_records[record + 2u]) |
            (static_cast<std::uint16_t>(composition_records[record + 3u]) << 8);
        if (static_cast<std::size_t>(part_offset) + part_count > module_record_count) {
            error = "sprite composition " + std::to_string(composition_index) +
                    " references module metadata outside the blob";
            return std::nullopt;
        }
        SpriteComposition composition;
        composition.parts.reserve(part_count);
        for (std::size_t part = 0; part < part_count; ++part) {
            const auto source = (static_cast<std::size_t>(part_offset) + part) * 4u;
            composition.parts.push_back(SpriteCompositionPart{
                module_records[source],
                static_cast<std::int8_t>(module_records[source + 1u]),
                static_cast<std::int8_t>(module_records[source + 2u]),
                static_cast<std::uint8_t>(module_records[source + 3u] & 0x0Fu),
            });
        }
        blob.compositions.push_back(std::move(composition));
    }

    blob.animations.reserve(animation_count);
    for (std::size_t animation_index = 0;
         animation_index < animation_count;
         ++animation_index) {
        const auto record = animation_index * 4u;
        const auto frame_count = animation_records[record];
        const auto frame_offset = static_cast<std::uint16_t>(animation_records[record + 2u]) |
            (static_cast<std::uint16_t>(animation_records[record + 3u]) << 8);
        if (static_cast<std::size_t>(frame_offset) + frame_count > mapping_count) {
            error = "sprite animation " + std::to_string(animation_index) +
                    " references frame metadata outside the blob";
            return std::nullopt;
        }
        SpriteAnimation animation;
        animation.frames.reserve(frame_count);
        for (std::size_t frame = 0; frame < frame_count; ++frame) {
            const auto source = (static_cast<std::size_t>(frame_offset) + frame) * 5u;
            const auto composition_index = mapping_records[source];
            if (composition_index >= blob.compositions.size()) {
                if (skip_invalid_animation_frames && composition_index == 0xFFu) {
                    continue;
                }
                error = "sprite animation " + std::to_string(animation_index) +
                        " references a missing composition";
                return std::nullopt;
            }
            animation.frames.push_back(SpriteAnimationFrame{
                composition_index,
                mapping_records[source + 1u],
                static_cast<std::int8_t>(mapping_records[source + 2u]),
                static_cast<std::int8_t>(mapping_records[source + 3u]),
                static_cast<std::uint8_t>(mapping_records[source + 4u] & 0x0Fu),
            });
        }
        blob.animations.push_back(std::move(animation));
    }

    static_cast<void>(palette_size);
    static_cast<void>(composition_bounds);
    return blob;
}

std::optional<SpriteBlob> decode_sprite_blob(
    const std::vector<std::uint8_t>& bytes,
    std::string& error) {
    return decode_sprite_blob_impl(bytes, error, false);
}

std::optional<SpriteBlob> decode_sprite_blob_for_export(
    const std::vector<std::uint8_t>& bytes,
    std::string& error) {
    return decode_sprite_blob_impl(bytes, error, true);
}

std::optional<DecodedImage> decode_first_sprite_image(
    const std::vector<std::uint8_t>& bytes,
    std::string& error) {
    const auto blob = decode_sprite_blob(bytes, error);
    if (!blob || blob->modules_by_palette.empty() || blob->modules_by_palette[0].empty()) {
        if (error.empty()) {
            error = "sprite blob contains no decoded modules";
        }
        return std::nullopt;
    }
    return blob->modules_by_palette[0][0];
}

std::optional<SpritePack> load_sprite_pack(
    const std::filesystem::path& resource_root,
    const std::string& file_name,
    std::string& error) {
    error.clear();
    const auto path = resource_root / file_name;
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        error = "unable to open sprite pack " + path.string();
        return std::nullopt;
    }
    std::uint8_t entry_count = 0;
    stream.read(reinterpret_cast<char*>(&entry_count), 1);
    if (!stream) {
        error = "sprite pack is missing its entry count";
        return std::nullopt;
    }

    SpritePack pack;
    pack.file_name = file_name;
    pack.entries.reserve(entry_count);
    for (std::size_t entry_index = 0; entry_index < entry_count; ++entry_index) {
        std::string entry_error;
        auto bytes = read_pack_entry(path, entry_index, entry_error);
        SpritePackEntry entry;
        if (bytes) {
            entry.byte_size = bytes->size();
            entry.blob = decode_sprite_blob(*bytes, entry_error);
            if (!entry.blob && file_name == "mmv.f" &&
                entry_index >= 1 && entry_index <= 3) {
                // The three world icons contain dangling animation references,
                // but their static compositions are complete.
                const auto strict_error = entry_error;
                std::string compatible_error;
                entry.blob = decode_sprite_blob_for_export(*bytes, compatible_error);
                if (entry.blob) {
                    entry_error = "strict decode failed; compatible static composition: " +
                        strict_error;
                } else if (!compatible_error.empty()) {
                    entry_error += "; compatible decode: " + compatible_error;
                }
            }
        }
        entry.error = std::move(entry_error);
        pack.entries.push_back(std::move(entry));
    }
    return pack;
}

std::optional<DecodedImage> render_sprite_composition(
    const SpriteBlob& blob,
    std::size_t composition_index,
    std::size_t palette_index,
    std::string& error) {
    const auto rendered = render_sprite_composition_anchored(
        blob, composition_index, palette_index, 0, error);
    if (!rendered) {
        return std::nullopt;
    }
    return rendered->image;
}

std::optional<RenderedSprite> render_sprite_composition_anchored(
    const SpriteBlob& blob,
    std::size_t composition_index,
    std::size_t palette_index,
    std::uint8_t transform,
    std::string& error) {
    error.clear();
    if (palette_index >= blob.modules_by_palette.size()) {
        error = "sprite palette index is outside the blob";
        return std::nullopt;
    }
    if (composition_index >= blob.compositions.size()) {
        error = "sprite composition index is outside the blob";
        return std::nullopt;
    }
    const auto& modules = blob.modules_by_palette[palette_index];
    const auto& composition = blob.compositions[composition_index];
    if (composition.parts.empty()) {
        RenderedSprite empty;
        empty.image.width = 1;
        empty.image.height = 1;
        empty.image.argb = {0u};
        return empty;
    }

    int left = std::numeric_limits<int>::max();
    int top = std::numeric_limits<int>::max();
    int right = std::numeric_limits<int>::min();
    int bottom = std::numeric_limits<int>::min();
    for (const auto& part : composition.parts) {
        if (part.module_index >= modules.size()) {
            error = "sprite composition references a missing module";
            return std::nullopt;
        }
        const auto& module = modules[part.module_index];
        const bool flip_x = (transform & 1u) != 0;
        const bool flip_y = (transform & 2u) != 0;
        const int part_x = flip_x
            ? -static_cast<int>(part.x) - module.width
            : static_cast<int>(part.x);
        const int part_y = flip_y
            ? -static_cast<int>(part.y) - module.height
            : static_cast<int>(part.y);
        left = std::min(left, part_x);
        top = std::min(top, part_y);
        right = std::max(right, part_x + module.width);
        bottom = std::max(bottom, part_y + module.height);
    }
    const int width = right - left;
    const int height = bottom - top;
    if (width <= 0 || height <= 0 || width > 65535 || height > 65535) {
        error = "sprite composition has invalid bounds";
        return std::nullopt;
    }

    RenderedSprite rendered;
    rendered.origin_x = -left;
    rendered.origin_y = -top;
    auto& output = rendered.image;
    output.width = static_cast<std::uint16_t>(width);
    output.height = static_cast<std::uint16_t>(height);
    output.argb.assign(static_cast<std::size_t>(width) * height, 0u);
    for (const auto& part : composition.parts) {
        const auto& module = modules[part.module_index];
        const bool frame_flip_x = (transform & 1u) != 0;
        const bool frame_flip_y = (transform & 2u) != 0;
        const auto module_transform = static_cast<std::uint8_t>(transform ^ part.transform);
        const bool module_flip_x = (module_transform & 1u) != 0;
        const bool module_flip_y = (module_transform & 2u) != 0;
        const int destination_x = (frame_flip_x
            ? -static_cast<int>(part.x) - module.width
            : static_cast<int>(part.x)) - left;
        const int destination_y = (frame_flip_y
            ? -static_cast<int>(part.y) - module.height
            : static_cast<int>(part.y)) - top;
        for (int y = 0; y < module.height; ++y) {
            const int source_y = module_flip_y ? module.height - 1 - y : y;
            for (int x = 0; x < module.width; ++x) {
                const int source_x = module_flip_x ? module.width - 1 - x : x;
                const auto source = module.argb[
                    static_cast<std::size_t>(source_x) +
                    static_cast<std::size_t>(source_y) * module.width];
                const auto alpha = (source >> 24) & 0xFFu;
                if (alpha == 0) {
                    continue;
                }
                auto& destination = output.argb[
                    static_cast<std::size_t>(destination_x + x) +
                    static_cast<std::size_t>(destination_y + y) * output.width];
                if (alpha == 0xFFu) {
                    destination = source;
                    continue;
                }
                const auto inverse = 255u - alpha;
                const auto destination_alpha = (destination >> 24) & 0xFFu;
                const auto output_alpha = alpha + destination_alpha * inverse / 255u;
                const auto blend = [&](int shift) {
                    if (output_alpha == 0) {
                        return 0u;
                    }
                    const auto source_term = ((source >> shift) & 0xFFu) * alpha;
                    const auto destination_term =
                        ((destination >> shift) & 0xFFu) * destination_alpha * inverse / 255u;
                    return (source_term + destination_term) / output_alpha;
                };
                destination = (output_alpha << 24) |
                    (blend(16) << 16) | (blend(8) << 8) | blend(0);
            }
        }
    }
    return rendered;
}

std::optional<RenderedSprite> render_sprite_animation_frame(
    const SpriteBlob& blob,
    std::size_t animation_index,
    std::size_t frame_index,
    std::size_t palette_index,
    std::uint8_t transform,
    std::string& error) {
    error.clear();
    if (animation_index >= blob.animations.size()) {
        error = "sprite animation index is outside the blob";
        return std::nullopt;
    }
    const auto& animation = blob.animations[animation_index];
    if (frame_index >= animation.frames.size()) {
        error = "sprite animation frame index is outside the animation";
        return std::nullopt;
    }
    const auto& frame = animation.frames[frame_index];
    return render_sprite_composition_anchored(
        blob,
        frame.composition_index,
        palette_index,
        static_cast<std::uint8_t>(frame.transform ^ transform),
        error);
}

std::optional<DecodedImage> load_first_ui_sprite(
    const std::filesystem::path& resource_root,
    std::string& error) {
    auto bytes = read_pack_entry(resource_root / "ui.f", 0, error);
    if (!bytes) {
        return std::nullopt;
    }
    return decode_first_sprite_image(*bytes, error);
}

}  // namespace dr
