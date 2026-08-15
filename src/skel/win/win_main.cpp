#include "skel/win/win_shell.hpp"

#include <exception>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <windows.h>
#include <objbase.h>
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

std::string user_locale_name() {
    wchar_t locale_name[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(locale_name, LOCALE_NAME_MAX_LENGTH) == 0) {
        return "xx";
    }
    std::string result;
    for (const auto character : std::wstring_view(locale_name)) {
        if (character > 0x7F) {
            return "xx";
        }
        result.push_back(static_cast<char>(character));
    }
    return result;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_command) {
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool uninitialize_com = SUCCEEDED(com_result);
    try {
        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) {
            throw std::runtime_error("Could not initialize Windows imaging services");
        }
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        dr::win::WinShell shell(
            instance,
            show_command,
            locate_resources(),
            user_locale_name());
        const int result = shell.run();
        if (uninitialize_com) {
            CoUninitialize();
        }
        return result;
    } catch (const std::exception& ex) {
        if (uninitialize_com) {
            CoUninitialize();
        }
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
        if (uninitialize_com) {
            CoUninitialize();
        }
        MessageBoxW(nullptr,
                    L"Unknown non-standard exception during startup.",
                    L"Diamond Rush Port",
                    MB_ICONERROR | MB_OK);
        return 1;
    }
}
