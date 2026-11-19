#include "skel/win/win_shell.hpp"

#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

#include "core/resource_locator.hpp"
#include "render/bitmap_font.hpp"
#include "skel/win/win_replay.hpp"

namespace {

struct StartupOptions {
    std::optional<std::filesystem::path> resource_root;
    std::filesystem::path replay_script;
    std::filesystem::path replay_output;
};

StartupOptions parse_command_line(bool& replay_requested) {
    int argument_count = 0;
    const std::unique_ptr<wchar_t*, decltype(&LocalFree)> arguments(
        CommandLineToArgvW(GetCommandLineW(), &argument_count), LocalFree);
    if (!arguments) {
        throw std::runtime_error("Could not parse the command line");
    }

    for (int index = 1; index < argument_count; ++index) {
        const std::wstring_view argument(arguments.get()[index]);
        replay_requested |= argument == L"--replay" || argument.starts_with(L"--replay=") ||
            argument == L"--replay-out" || argument.starts_with(L"--replay-out=");
    }
    StartupOptions result;
    for (int index = 1; index < argument_count; ++index) {
        const std::wstring_view argument(arguments.get()[index]);
        const auto equals = argument.find(L'=');
        const auto flag = argument.substr(0, equals);
        if (flag != L"--resources" && flag != L"--replay" && flag != L"--replay-out") {
            if (replay_requested) {
                throw std::runtime_error("Unknown replay option");
            }
            continue;
        }
        const auto value = equals != std::wstring_view::npos ? argument.substr(equals + 1)
            : ++index < argument_count ? std::wstring_view(arguments.get()[index])
            : std::wstring_view{};
        if (value.empty() || (equals == std::wstring_view::npos && value.starts_with(L"--"))) {
            throw std::runtime_error("--resources, --replay and --replay-out require a path");
        }
        if (flag == L"--resources") result.resource_root = value;
        if (flag == L"--replay") result.replay_script = value;
        if (flag == L"--replay-out") result.replay_output = value;
    }
    if (replay_requested && result.replay_script.empty()) {
        throw std::runtime_error("--replay-out requires --replay");
    }
    return result;
}

std::filesystem::path locate_resources(const StartupOptions& startup) {
    auto options = dr::default_resource_search_options();
    options.command_line_root = startup.resource_root;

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
    bool replay_requested = false;
    try {
        const auto startup = parse_command_line(replay_requested);
        if (FAILED(com_result) && com_result != RPC_E_CHANGED_MODE) {
            throw std::runtime_error("Could not initialize Windows imaging services");
        }
        const int result = [&] {
            const auto root = locate_resources(startup);
            const auto cjk_font = root.empty()
                ? std::filesystem::path{}
                : root / "NokiaPureS40HANS_Rg.ttf";
            const dr::win::PrivateFallbackFontRegistration private_font(cjk_font);
            if (replay_requested) {
                return dr::win::run_replay(root, startup.replay_script, startup.replay_output);
            }
            SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            dr::win::WinShell shell(instance, show_command, root, user_locale_name());
            return shell.run();
        }();
        if (uninitialize_com) {
            CoUninitialize();
        }
        return result;
    } catch (const std::exception& ex) {
        if (uninitialize_com) {
            CoUninitialize();
        }
        if (replay_requested) {
            dr::win::report_replay_error(ex.what());
            return 1;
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
        if (replay_requested) {
            dr::win::report_replay_error("Unknown startup error");
            return 1;
        }
        MessageBoxW(nullptr,
                    L"Unknown non-standard exception during startup.",
                    L"Diamond Rush Port",
                    MB_ICONERROR | MB_OK);
        return 1;
    }
}
