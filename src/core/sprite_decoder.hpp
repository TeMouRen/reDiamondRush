#pragma once

#include <filesystem>
#include <optional>
#include <cstdint>
#include <string>
#include <vector>

#include "render/image.hpp"

namespace dr {

struct SpriteCompositionPart final {
    std::uint8_t module_index = 0;
    std::int8_t x = 0;
    std::int8_t y = 0;
    std::uint8_t transform = 0;
};

struct SpriteComposition final {
    std::vector<SpriteCompositionPart> parts;
};

struct SpriteAnimationFrame final {
    std::uint8_t composition_index = 0;
    std::uint8_t duration = 0;
    std::int8_t x = 0;
    std::int8_t y = 0;
    std::uint8_t transform = 0;
};

struct SpriteAnimation final {
    std::vector<SpriteAnimationFrame> frames;
};

struct RenderedSprite final {
    DecodedImage image;
    int origin_x = 0;
    int origin_y = 0;
};

struct SpriteBlob final {
    std::uint16_t palette_format = 0;
    std::uint16_t pixel_codec = 0;
    std::uint8_t palette_count = 0;
    std::uint8_t colors_per_palette = 0;
    std::vector<std::vector<DecodedImage>> modules_by_palette;
    std::vector<SpriteComposition> compositions;
    std::vector<SpriteAnimation> animations;
};

struct SpritePackEntry final {
    std::size_t byte_size = 0;
    std::optional<SpriteBlob> blob;
    std::string error;
};

struct SpritePack final {
    std::string file_name;
    std::vector<SpritePackEntry> entries;
};

std::optional<SpriteBlob> decode_sprite_blob(
    const std::vector<std::uint8_t>& bytes,
    std::string& error);

std::optional<SpriteBlob> decode_sprite_blob_for_export(
    const std::vector<std::uint8_t>& bytes,
    std::string& error);

std::optional<SpritePack> load_sprite_pack(
    const std::filesystem::path& resource_root,
    const std::string& file_name,
    std::string& error);

std::optional<DecodedImage> render_sprite_composition(
    const SpriteBlob& blob,
    std::size_t composition_index,
    std::size_t palette_index,
    std::string& error);

std::optional<RenderedSprite> render_sprite_composition_anchored(
    const SpriteBlob& blob,
    std::size_t composition_index,
    std::size_t palette_index,
    std::uint8_t transform,
    std::string& error);

std::optional<RenderedSprite> render_sprite_animation_frame(
    const SpriteBlob& blob,
    std::size_t animation_index,
    std::size_t frame_index,
    std::size_t palette_index,
    std::uint8_t transform,
    std::string& error);

std::optional<DecodedImage> decode_first_sprite_image(
    const std::vector<std::uint8_t>& bytes,
    std::string& error);

std::optional<DecodedImage> load_first_ui_sprite(
    const std::filesystem::path& resource_root,
    std::string& error);

}  // namespace dr
