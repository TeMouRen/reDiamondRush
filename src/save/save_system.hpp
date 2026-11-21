#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "world/world_archive.hpp"
#include "world/world_map.hpp"

namespace dr {

struct SavedLevel final {
    static constexpr std::uint8_t cleared_flag = 0x02;
    static constexpr std::uint8_t unlocked_flag = 0x40;

    std::uint8_t special_collected_count = 0;
    std::uint8_t special_collectible_total = 0;
    std::uint8_t flags = 0;
    std::uint8_t processed_marker_count = 0;
    std::vector<std::pair<std::uint8_t, std::uint8_t>> marker_positions;
};

struct SavedWorld final {
    std::uint16_t section_offset = 0;
    std::uint16_t level_count = 0;
    std::uint8_t minimum_gate = 0;
    std::vector<std::uint16_t> level_offsets;
    std::vector<SavedLevel> levels;
};

struct GameSaveRecord final {
    std::vector<std::uint8_t> bytes;
    std::size_t used_size = 0;
    std::uint8_t total_special_collectibles = 0;
    std::uint16_t diamonds_collected = 0;
    std::uint16_t special_collectibles_collected = 0;
    std::uint8_t player_lives = 5;
    std::uint8_t max_health = 4;
    std::uint8_t tool_state = 0;
    bool diving_gear = false;
    std::vector<SavedWorld> worlds;
};

[[nodiscard]] std::optional<GameSaveRecord> parse_game_save(
    const std::vector<std::uint8_t>& bytes,
    std::string& error);
[[nodiscard]] std::optional<GameSaveRecord> build_new_game_save(
    const std::vector<WorldArchive>& archives,
    const std::vector<WorldMap>& maps,
    std::string& error);
void apply_saved_chest_markers(
    WorldLevel& level,
    const SavedLevel& saved_level,
    bool treasure_level);
[[nodiscard]] bool apply_level_markers(
    GameSaveRecord& save,
    std::size_t world_index,
    std::size_t level_index,
    std::span<const std::pair<std::uint8_t, std::uint8_t>> processed_markers,
    std::span<const std::pair<std::uint8_t, std::uint8_t>> special_collectible_markers,
    std::string& error);
[[nodiscard]] bool apply_level_progress(
    GameSaveRecord& save,
    std::size_t world_index,
    std::size_t level_index,
    std::span<const std::pair<std::uint8_t, std::uint8_t>> processed_markers,
    std::span<const std::pair<std::uint8_t, std::uint8_t>> special_collectible_markers,
    std::size_t diamonds_collected,
    std::string& error);

class SaveSystem {
public:
    explicit SaveSystem(std::filesystem::path root);

    [[nodiscard]] const std::filesystem::path& root() const;
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> load(
        std::string_view name,
        std::string& error) const;
    [[nodiscard]] bool store(
        std::string_view name,
        const GameSaveRecord& record,
        std::string& error) const;
    [[nodiscard]] bool store_bytes(
        std::string_view name,
        std::span<const std::uint8_t> bytes,
        std::string& error) const;

private:
    std::filesystem::path root_;
};

}  // namespace dr
