#include "skel/win/win_shell.hpp"

#include <exception>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <windows.h>
#include <shellapi.h>

#include "core/resource_locator.hpp"

namespace {

std::optional<std::filesystem::path> command_line_resource_root() {
    int argument_count = 0;
    wchar_t** arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
    if (arguments == nullptr) {
        throw std::runtime_error("Could not parse the command line");
    }

    std::optional<std::filesystem::path> result;
    for (int index = 1; index < argument_count; ++index) {
        const std::wstring_view argument(arguments[index]);
        if (argument == L"--resources") {
            if (++index >= argument_count) {
                LocalFree(arguments);
                throw std::runtime_error("--resources requires a directory");
            }
            result = arguments[index];
            break;
        }
        constexpr std::wstring_view prefix = L"--resources=";
        if (argument.starts_with(prefix)) {
            result = argument.substr(prefix.size());
            break;
        }
    }
    LocalFree(arguments);
    return result;
}

std::filesystem::path locate_resources() {
    auto options = dr::default_resource_search_options();
    options.command_line_root = command_line_resource_root();

    const auto root = dr::locate_resource_root(options);
    return root.value_or(std::filesystem::path{});
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_command) {
    try {
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        dr::win::WinShell shell(instance, show_command, locate_resources());
        return shell.run();
    } catch (const std::exception& ex) {
        const int wide_size =
            MultiByteToWideChar(CP_UTF8, 0, ex.what(), -1, nullptr, 0);
        std::wstring message;
        if (wide_size > 1) {
            message.resize(static_cast<std::size_t>(wide_size));
            MultiByteToWideChar(
                CP_UTF8, 0, ex.what(), -1, message.data(), wide_size);
            message.resize(static_cast<std::size_t>(wide_size - 1));
        } else {
            message = L"Unknown startup error.";
        }

        MessageBoxW(nullptr, message.c_str(), L"Diamond Rush Port", MB_ICONERROR | MB_OK);
        return 1;
    } catch (...) {
        MessageBoxW(nullptr,
                    L"Unknown non-standard exception during startup.",
                    L"Diamond Rush Port",
                    MB_ICONERROR | MB_OK);
        return 1;
    }
}
