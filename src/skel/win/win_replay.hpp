#pragma once

#include <filesystem>

namespace dr::win {

int run_replay(const std::filesystem::path& resources,
               const std::filesystem::path& script,
               std::filesystem::path output);
void report_replay_error(const char* message) noexcept;

}  // namespace dr::win
