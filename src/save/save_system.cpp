#include "save/save_system.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <fstream>
#include <limits>

#include <windows.h>

#include "world/chest_rules.hpp"

namespace dr {

namespace {

constexpr std::size_t kRecordCapacity = 1001;
constexpr std::size_t kWorldOffsetTable = 14;

std::uint16_t read_u16_le(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset]) |
        (static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

void write_u16_le(std::vector<std::uint8_t>& bytes, std::size_t offset, std::size_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1] = static_cast<std::uint8_t>(value >> 8);
}

bool fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

bool range_fits(std::size_t offset, std::size_t length, std::size_t size) {
    return offset <= size && length <= size - offset;
}

} // namespace

std::optional<GameSaveRecord> parse_game_save(
    const std::vector<std::uint8_t>& bytes,
    std::string& error) {
    error.clear();
    if (bytes.size() < kWorldOffsetTable + 6 || bytes.size() > kRecordCapacity) {
        error = "DiamondRush record must contain the 1001-byte save capacity or a shorter valid prefix";
        return std::nullopt;
    }

    GameSaveRecord save;
    save.bytes = bytes;
    save.total_special_collectibles = bytes[0];
    save.diamonds_collected = read_u16_le(bytes, 4);
    save.special_collectibles_collected = read_u16_le(bytes, 6);
    save.player_lives = bytes[3];
    save.max_health = bytes[8] == 0 ? 4 : bytes[8];
    save.tool_state = bytes[9];
    save.diving_gear = bytes[10] != 0;
    save.worlds.reserve(3);
    save.used_size = kWorldOffsetTable + 6;
    std::vector<std::pair<std::size_t, std::size_t>> occupied_ranges;
    occupied_ranges.emplace_back(0, kWorldOffsetTable + 6);
    std::size_t previous_section = kWorldOffsetTable + 6;

    const auto add_range = [&](std::size_t begin, std::size_t length) {
        for (const auto& [other_begin, other_length] : occupied_ranges) {
            const auto end = begin + length;
            const auto other_end = other_begin + other_length;
            if (begin < other_end && other_begin < end) {
                return false;
            }
        }
        occupied_ranges.emplace_back(begin, length);
        return true;
    };

    for (std::size_t world = 0; world < 3; ++world) {
        if (!range_fits(kWorldOffsetTable + world * 2, 2, bytes.size())) {
            error = "DiamondRush record is truncated in world offsets";
            return std::nullopt;
        }
        SavedWorld saved_world;
        saved_world.section_offset = read_u16_le(bytes, kWorldOffsetTable + world * 2);
        const auto section = static_cast<std::size_t>(saved_world.section_offset);
        if (section < previous_section || !range_fits(section, 3, bytes.size())) {
            error = "DiamondRush world section points outside the record";
            return std::nullopt;
        }
        saved_world.level_count = read_u16_le(bytes, section);
        saved_world.minimum_gate = bytes[section + 2];
        const auto table_bytes = static_cast<std::size_t>(saved_world.level_count) * 2u;
        if (!range_fits(section + 3, table_bytes, bytes.size())) {
            error = "DiamondRush world level-offset table is truncated";
            return std::nullopt;
        }
        const auto section_length = 3 + table_bytes;
        if (!add_range(section, section_length)) {
            error = "DiamondRush world sections or offset tables overlap";
            return std::nullopt;
        }
        save.used_size = std::max(save.used_size, section + 3 + table_bytes);
        previous_section = section + section_length;
        saved_world.level_offsets.reserve(saved_world.level_count);
        saved_world.levels.reserve(saved_world.level_count);
        for (std::size_t level = 0; level < saved_world.level_count; ++level) {
            const auto level_offset = read_u16_le(bytes, section + 3 + level * 2);
            saved_world.level_offsets.push_back(level_offset);
            const auto record = static_cast<std::size_t>(level_offset);
            if (!range_fits(record, 5, bytes.size())) {
                error = "DiamondRush level record points outside the save";
                return std::nullopt;
            }

            SavedLevel saved_level;
            saved_level.special_collected_count = bytes[record];
            saved_level.special_collectible_total = bytes[record + 1];
            saved_level.flags = bytes[record + 2];
            saved_level.processed_marker_count = bytes[record + 3];
            auto marker_count = static_cast<std::size_t>(bytes[record + 4]);
            if (marker_count == 0 && saved_level.processed_marker_count != 0) {
                // Older port saves encoded the count as little-endian u16.
                marker_count = saved_level.processed_marker_count;
                saved_level.processed_marker_count = 0;
                save.bytes[record + 3] = 0;
                save.bytes[record + 4] = static_cast<std::uint8_t>(marker_count);
            }
            if (saved_level.processed_marker_count > marker_count) {
                error = "DiamondRush processed marker count exceeds its marker list";
                return std::nullopt;
            }
            const auto marker_bytes = static_cast<std::size_t>(marker_count) * 2u;
            if (!range_fits(record + 5, marker_bytes, bytes.size())) {
                error = "DiamondRush level marker list is truncated";
                return std::nullopt;
            }
            if (!add_range(record, 5 + marker_bytes)) {
                error = "DiamondRush level records overlap another save structure";
                return std::nullopt;
            }
            saved_level.marker_positions.reserve(marker_count);
            for (std::size_t marker = 0; marker < marker_count; ++marker) {
                saved_level.marker_positions.emplace_back(
                    bytes[record + 5 + marker * 2],
                    bytes[record + 5 + marker * 2 + 1]);
            }
            save.used_size = std::max(save.used_size, record + 5 + marker_bytes);
            saved_world.levels.push_back(std::move(saved_level));
        }
        save.worlds.push_back(std::move(saved_world));
    }
    if (save.used_size > bytes.size()) {
        error = "DiamondRush save used prefix exceeds the record";
        return std::nullopt;
    }
    return save;
}

std::optional<GameSaveRecord> build_new_game_save(
    const std::vector<WorldArchive>& archives,
    const std::vector<WorldMap>& maps,
    std::string& error) {
    error.clear();
    if (archives.size() != 3 || maps.size() != 3) {
        error = "a new DiamondRush save requires exactly three worlds and three maps";
        return std::nullopt;
    }

    GameSaveRecord save;
    save.bytes.assign(kRecordCapacity, 0);
    save.bytes[3] = 5;
    save.bytes[8] = 4;
    save.used_size = 20;
    save.player_lives = 5;
    save.max_health = 4;
    save.tool_state = 0;
    save.diving_gear = false;
    save.worlds.reserve(3);

    std::size_t total_collectibles = 0;
    for (std::size_t world = 0; world < 3; ++world) {
        // i.class reads this count from w*.bin; the map only supplies the gate value.
        const auto level_count = archives[world].levels.size();
        if (level_count > 0xffu) {
            error = "world archive level count does not fit the original save field";
            return std::nullopt;
        }

        const auto section = save.used_size;
        if (section > 0xffffu) {
            error = "new save world section exceeds 16-bit offsets";
            return std::nullopt;
        }
        write_u16_le(save.bytes, kWorldOffsetTable + world * 2, section);
        if (!range_fits(section, 3 + level_count * 2, save.bytes.size())) {
            error = "new save world section exceeds the 1001-byte capacity";
            return std::nullopt;
        }

        SavedWorld saved_world;
        saved_world.section_offset = static_cast<std::uint16_t>(section);
        saved_world.level_count = static_cast<std::uint16_t>(level_count);
        saved_world.minimum_gate = maps[world].minimum_gate;
        write_u16_le(save.bytes, section, level_count);
        save.bytes[section + 2] = saved_world.minimum_gate;
        save.used_size = section + 3 + level_count * 2;

        for (std::size_t level_index = 0; level_index < level_count; ++level_index) {
            if (save.used_size > 0xffffu) {
                error = "new save level record exceeds 16-bit offsets";
                return std::nullopt;
            }
            const auto record = save.used_size;
            write_u16_le(save.bytes, section + 3 + level_index * 2, record);

            const auto summary = summarize_world_level(archives[world].levels[level_index]);
            if (summary.collectible_tiles > 0xffu) {
                error = "level collectible count does not fit the original save field";
                return std::nullopt;
            }
            const auto& trigger_layer = archives[world].levels[level_index].trigger_tiles;
            if (archives[world].levels[level_index].width > 0xffu ||
                archives[world].levels[level_index].height > 0xffu) {
                error = "level dimensions do not fit the original marker coordinate fields";
                return std::nullopt;
            }
            std::vector<std::pair<std::uint8_t, std::uint8_t>> markers;
            for (std::uint16_t y = 0; y < archives[world].levels[level_index].height; ++y) {
                for (std::uint16_t x = 0; x < archives[world].levels[level_index].width; ++x) {
                    const auto index = static_cast<std::size_t>(x) +
                        static_cast<std::size_t>(y) * archives[world].levels[level_index].width;
                    const auto trigger = trigger_layer[index] & 0xff;
                    if (trigger == 14 || trigger == 33) {
                        markers.emplace_back(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y));
                    }
                }
            }
            if (markers.size() > 0xffu || !range_fits(record, 5 + markers.size() * 2, save.bytes.size())) {
                error = "level marker list exceeds the original save capacity";
                return std::nullopt;
            }

            save.bytes[record] = 0;
            save.bytes[record + 1] = static_cast<std::uint8_t>(summary.collectible_tiles);
            save.bytes[record + 2] = 0;
            save.bytes[record + 3] = 0;
            save.bytes[record + 4] = static_cast<std::uint8_t>(markers.size());
            for (std::size_t marker = 0; marker < markers.size(); ++marker) {
                save.bytes[record + 5 + marker * 2] = markers[marker].first;
                save.bytes[record + 5 + marker * 2 + 1] = markers[marker].second;
            }
            save.used_size = record + 5 + markers.size() * 2;
            total_collectibles += summary.collectible_tiles;

            SavedLevel saved_level;
            saved_level.special_collectible_total = static_cast<std::uint8_t>(
                summary.collectible_tiles);
            saved_level.marker_positions = std::move(markers);
            saved_world.level_offsets.push_back(static_cast<std::uint16_t>(record));
            saved_world.levels.push_back(std::move(saved_level));
        }
        save.worlds.push_back(std::move(saved_world));
    }

    if (total_collectibles > 0xffu) {
        error = "total collectible count does not fit the original save field";
        return std::nullopt;
    }
    save.total_special_collectibles = static_cast<std::uint8_t>(total_collectibles);
    save.bytes[0] = save.total_special_collectibles;
    return save;
}

void apply_saved_chest_markers(
    WorldLevel& level,
    const SavedLevel& saved_level,
    bool treasure_level) {
    const auto tile_count = std::min({
        level.tile_count(),
        level.base_tiles.size(),
        level.state_tiles.size(),
        level.trigger_tiles.size()});
    for (std::size_t index = 0; index < tile_count; ++index) {
        const auto trigger = level.trigger_tiles[index] & 0xff;
        if (trigger != 14 && trigger != 33) {
            continue;
        }

        const auto coordinate = std::pair{
            static_cast<std::uint8_t>(index % level.width),
            static_cast<std::uint8_t>(index / level.width)};
        const bool marker_remaining = coordinate !=
                std::pair<std::uint8_t, std::uint8_t>{
                    static_cast<std::uint8_t>(0), static_cast<std::uint8_t>(0)} &&
            std::find(
                saved_level.marker_positions.begin(),
                saved_level.marker_positions.end(),
                coordinate) != saved_level.marker_positions.end();

        if (treasure_level) {
            level.trigger_tiles[index] = trigger;
            if (!marker_remaining) {
                level.base_tiles[index] = 41;
                level.state_tiles[index] = 10;
            }
            continue;
        }

        // These rewards are recreated from the level archive on every entry.
        // The reward type stays authoritative even for old saves that already
        // cleared the coordinate while the port still used the wrong rule.
        if (chest_reward_reopens_on_level_entry(level.base_tiles[index])) {
            level.trigger_tiles[index] = 33;
            continue;
        }

        level.trigger_tiles[index] = marker_remaining
            ? 33
            : (kChestOpenFrame << 8) | 33;
        if (!marker_remaining) {
            level.base_tiles[index] = 0xff;
            level.state_tiles[index] = -1;
        }
    }
}

bool apply_level_markers(
    GameSaveRecord& save,
    std::size_t world_index,
    std::size_t level_index,
    std::span<const std::pair<std::uint8_t, std::uint8_t>> processed_markers,
    std::span<const std::pair<std::uint8_t, std::uint8_t>> special_collectible_markers,
    std::string& error) {
    error.clear();
    if (world_index >= save.worlds.size() ||
        level_index >= save.worlds[world_index].levels.size() ||
        level_index >= save.worlds[world_index].level_offsets.size()) {
        return fail(error, "level progress target is outside the save record");
    }
    auto& level = save.worlds[world_index].levels[level_index];
    const auto record = static_cast<std::size_t>(
        save.worlds[world_index].level_offsets[level_index]);
    if (!range_fits(record, 5 + level.marker_positions.size() * 2u, save.bytes.size())) {
        return fail(error, "level progress record is truncated");
    }

    std::size_t new_special_collectibles = 0;
    std::size_t new_markers = 0;
    for (const auto& processed : processed_markers) {
        const auto marker = std::find(
            level.marker_positions.begin(), level.marker_positions.end(), processed);
        if (marker == level.marker_positions.end()) {
            continue;
        }
        if (std::find(
                special_collectible_markers.begin(),
                special_collectible_markers.end(),
                processed) != special_collectible_markers.end()) {
            ++new_special_collectibles;
        }
        marker->first = 0;
        marker->second = 0;
        ++new_markers;
    }

    const auto remaining_special_collectibles = static_cast<std::size_t>(
        level.special_collectible_total - std::min(
            level.special_collectible_total,
            level.special_collected_count));
    new_special_collectibles = std::min(
        new_special_collectibles, remaining_special_collectibles);
    level.special_collected_count = static_cast<std::uint8_t>(
        level.special_collected_count + new_special_collectibles);
    level.processed_marker_count = static_cast<std::uint8_t>(std::min<std::size_t>(
        level.marker_positions.size(),
        static_cast<std::size_t>(level.processed_marker_count) + new_markers));
    save.bytes[record] = level.special_collected_count;
    save.bytes[record + 1] = level.special_collectible_total;
    save.bytes[record + 2] = level.flags;
    save.bytes[record + 3] = level.processed_marker_count;
    save.bytes[record + 4] = static_cast<std::uint8_t>(level.marker_positions.size());
    for (std::size_t marker = 0; marker < level.marker_positions.size(); ++marker) {
        save.bytes[record + 5 + marker * 2] = level.marker_positions[marker].first;
        save.bytes[record + 5 + marker * 2 + 1] = level.marker_positions[marker].second;
    }

    return true;
}

bool apply_level_progress(
    GameSaveRecord& save,
    std::size_t world_index,
    std::size_t level_index,
    std::span<const std::pair<std::uint8_t, std::uint8_t>> processed_markers,
    std::span<const std::pair<std::uint8_t, std::uint8_t>> special_collectible_markers,
    std::size_t diamonds_collected,
    std::string& error) {
    std::size_t previous_special_collectibles = 0;
    if (world_index < save.worlds.size() &&
        level_index < save.worlds[world_index].levels.size()) {
        previous_special_collectibles =
            save.worlds[world_index].levels[level_index].special_collected_count;
    }
    if (!apply_level_markers(
            save,
            world_index,
            level_index,
            processed_markers,
            special_collectible_markers,
            error)) {
        return false;
    }
    auto& level = save.worlds[world_index].levels[level_index];
    level.flags = static_cast<std::uint8_t>(level.flags | 2u);
    const auto record = static_cast<std::size_t>(
        save.worlds[world_index].level_offsets[level_index]);
    save.bytes[record + 2] = level.flags;
    const auto new_special_collectibles = static_cast<std::size_t>(
        level.special_collected_count) -
        previous_special_collectibles;
    if (!range_fits(6, 2, save.bytes.size())) {
        return fail(error, "save record is missing the global collected counter");
    }
    const auto new_diamond_total = std::min<std::size_t>(
        0xffffu, read_u16_le(save.bytes, 4) + diamonds_collected);
    const auto new_special_total = std::min<std::size_t>(
        0xffffu, read_u16_le(save.bytes, 6) + new_special_collectibles);
    write_u16_le(save.bytes, 4, new_diamond_total);
    write_u16_le(save.bytes, 6, new_special_total);
    save.diamonds_collected = static_cast<std::uint16_t>(new_diamond_total);
    save.special_collectibles_collected = static_cast<std::uint16_t>(new_special_total);
    return true;
}

SaveSystem::SaveSystem(std::filesystem::path root) : root_(std::move(root)) {}

const std::filesystem::path& SaveSystem::root() const {
    return root_;
}

std::optional<std::vector<std::uint8_t>> SaveSystem::load(
    std::string_view name,
    std::string& error) const {
    error.clear();
    const auto path = root_ / std::filesystem::path(std::string(name));
    std::error_code filesystem_error;
    const bool exists = std::filesystem::exists(path, filesystem_error);
    if (filesystem_error) {
        error = "save file existence could not be checked";
        return std::nullopt;
    }
    if (!exists) {
        return std::nullopt;
    }
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream) {
        error = "save file exists but could not be opened";
        return std::nullopt;
    }
    const auto size = stream.tellg();
    if (size <= 0 || size > static_cast<std::streamoff>(kRecordCapacity)) {
        error = "save file size is outside the original record capacity";
        return std::nullopt;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    stream.seekg(0, std::ios::beg);
    stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!stream) {
        error = "save file could not be read completely";
        return std::nullopt;
    }
    return bytes;
}

bool SaveSystem::store(
    std::string_view name,
    const GameSaveRecord& record,
    std::string& error) const {
    if (record.used_size == 0 || record.used_size > record.bytes.size() ||
        record.used_size > kRecordCapacity) {
        return fail(error, "save record has an invalid used prefix");
    }
    return store_bytes(
        name,
        std::span<const std::uint8_t>(record.bytes.data(), record.used_size),
        error);
}

bool SaveSystem::store_bytes(
    std::string_view name,
    std::span<const std::uint8_t> bytes,
    std::string& error) const {
    error.clear();
    if (bytes.empty() || bytes.size() > kRecordCapacity) {
        return fail(error, "save data size is outside the supported capacity");
    }
    std::error_code filesystem_error;
    std::filesystem::create_directories(root_, filesystem_error);
    if (filesystem_error) {
        return fail(error, "save directory could not be created");
    }
    const auto path = root_ / std::filesystem::path(std::string(name));
    static std::atomic<unsigned long> next_temp_id{0};
    const auto temp_prefix = path.native() + L".tmp-" +
        std::to_wstring(GetCurrentProcessId()) + L"-";
    std::filesystem::path temp_path;
    HANDLE temp_file;
    do {
        temp_path = temp_prefix + std::to_wstring(
            next_temp_id.fetch_add(1, std::memory_order_relaxed));
        temp_file = CreateFileW(temp_path.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (temp_file != INVALID_HANDLE_VALUE) {
            break;
        }
        if (GetLastError() != ERROR_FILE_EXISTS) {
            return fail(error, "temporary save file could not be created");
        }
    } while (true);

    // The destination stays untouched until the full record is flushed and closed.
    const auto length = static_cast<DWORD>(bytes.size());
    DWORD written = 0;
    const bool write_ok = WriteFile(temp_file, bytes.data(), length, &written, nullptr) &&
        written == length;
    const bool flush_ok = write_ok && FlushFileBuffers(temp_file);
    const bool close_ok = CloseHandle(temp_file) != 0;
    if (!write_ok || !flush_ok || !close_ok) {
        DeleteFileW(temp_path.c_str());
        return fail(error, "temporary save file could not be fully written and closed");
    }
    if (!MoveFileExW(temp_path.c_str(), path.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp_path.c_str());
        return fail(error, "save file could not be replaced");
    }
    return true;
}

}  // namespace dr
