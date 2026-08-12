#pragma once

#include <filesystem>
#include <optional>

namespace dr {

struct ResourceSearchOptions {
    std::optional<std::filesystem::path> command_line_root;
    std::optional<std::filesystem::path> environment_root;
    std::filesystem::path executable_directory;
    bool allow_development_fallback = false;
};

[[nodiscard]] bool is_resource_root(const std::filesystem::path& path);

[[nodiscard]] std::optional<std::filesystem::path> resource_root_from_environment();

[[nodiscard]] std::filesystem::path current_executable_directory();

[[nodiscard]] ResourceSearchOptions default_resource_search_options();

[[nodiscard]] std::optional<std::filesystem::path> locate_resource_root(
    const ResourceSearchOptions& options);

}  // namespace dr
