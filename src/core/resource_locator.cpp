#include "core/resource_locator.hpp"

#include <cstdlib>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

namespace dr {

namespace {

std::filesystem::path normalized(const std::filesystem::path& path) {
    std::error_code error;
    auto result = std::filesystem::weakly_canonical(path, error);
    return error ? path.lexically_normal() : result;
}

std::optional<std::filesystem::path> valid_root(const std::filesystem::path& path) {
    if (path.empty() || !is_resource_root(path)) {
        return std::nullopt;
    }
    return normalized(path);
}

}  // namespace

std::optional<std::filesystem::path> resource_root_from_environment() {
#if defined(_MSC_VER)
    wchar_t* value = nullptr;
    std::size_t value_size = 0;
    if (_wdupenv_s(&value, &value_size, L"DIAMOND_RUSH_RESOURCES") != 0 ||
        value == nullptr) {
        return std::nullopt;
    }
    const std::filesystem::path path(value);
    std::free(value);
    return path;
#else
    if (const char* value = std::getenv("DIAMOND_RUSH_RESOURCES")) {
        return std::filesystem::path(value);
    }
    return std::nullopt;
#endif
}

std::filesystem::path current_executable_directory() {
#if defined(_WIN32)
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(
        nullptr,
        buffer.data(),
        static_cast<DWORD>(buffer.size()));
    if (length != 0 && length < buffer.size()) {
        return std::filesystem::path(
            buffer.data(), buffer.data() + length).parent_path();
    }
    throw std::runtime_error("Could not determine the executable directory");
#else
    return std::filesystem::current_path();
#endif
}

ResourceSearchOptions default_resource_search_options() {
    ResourceSearchOptions options;
    options.environment_root = resource_root_from_environment();
    options.executable_directory = current_executable_directory();
#if !defined(NDEBUG)
    options.allow_development_fallback = true;
#endif
    return options;
}

bool is_resource_root(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::is_regular_file(path / "mc", error) &&
           std::filesystem::is_regular_file(path / "lang.xx", error);
}

std::optional<std::filesystem::path> locate_resource_root(
    const ResourceSearchOptions& options) {
    if (options.command_line_root) {
        return valid_root(*options.command_line_root);
    }

    if (options.environment_root) {
        return valid_root(*options.environment_root);
    }

    if (const auto packaged = valid_root(options.executable_directory / "resources")) {
        return packaged;
    }

    if (!options.allow_development_fallback) {
        return std::nullopt;
    }

    auto cursor = normalized(options.executable_directory).parent_path();
    while (!cursor.empty()) {
        if (const auto development = valid_root(cursor / "resources")) {
            return development;
        }
        const auto parent = cursor.parent_path();
        if (parent == cursor) {
            break;
        }
        cursor = parent;
    }

    return std::nullopt;
}

}  // namespace dr
