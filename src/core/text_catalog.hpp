#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dr {

class TextCatalog final {
public:
    TextCatalog(std::string file_name, std::vector<std::string> entries);

    [[nodiscard]] static std::optional<TextCatalog> load(
        const std::filesystem::path& resource_root,
        std::string_view locale,
        std::string& error);
    [[nodiscard]] static std::optional<TextCatalog> load_exact(
        const std::filesystem::path& resource_root,
        std::string_view locale,
        std::string& error);
    [[nodiscard]] static std::vector<std::string> available_locales(
        const std::filesystem::path& resource_root);

    [[nodiscard]] const std::string& file_name() const noexcept;
    [[nodiscard]] const std::vector<std::string>& entries() const noexcept;
    [[nodiscard]] std::string_view text(std::size_t index) const noexcept;

private:
    std::string file_name_;
    std::vector<std::string> entries_;
};

} // namespace dr
