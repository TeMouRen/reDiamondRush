#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <string>

#include <windows.h>

#include "core/runtime.hpp"
#include "render/win_renderer.hpp"

namespace dr::win {

class WinShell {
public:
    WinShell(
        HINSTANCE instance,
        int show_command,
        std::filesystem::path resource_root,
        std::string locale);
    ~WinShell();
    int run();

private:
    static constexpr const wchar_t* kClassName = L"DiamondRushPortWindow";

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

    LRESULT handle_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    void create_window();
    void attach_settings_menu();
    void refresh_settings_checks() const;
    void refresh_font_checks() const;
#ifdef _DEBUG
    void refresh_debug_font_menu() const;
#endif
    [[nodiscard]] bool handle_settings_command(UINT command);
    void release_gameplay_keys();
    void recreate_ui_font();
    void register_class() const;
    [[nodiscard]] bool update_frame();
    void paint();
    [[nodiscard]] bool handle_asset_browser_key(WPARAM key);
    void normalize_asset_browser_selection();
    [[nodiscard]] std::wstring asset_browser_title() const;

    HINSTANCE instance_;
    int show_command_;
    HWND window_ = nullptr;
    HFONT ui_font_ = nullptr;
    HMENU settings_menu_ = nullptr;
    HMENU language_menu_ = nullptr;
    HMENU midi_voice_menu_ = nullptr;
    HMENU font_menu_ = nullptr;
#ifdef _DEBUG
    HMENU font_tuning_menu_ = nullptr;
    bool debug_wide_view_ = false;
    bool debug_wide_view_clicked_ = false;
#endif
    Runtime runtime_;
    render::FramePainter painter_;
    std::chrono::steady_clock::time_point last_tick_;
    bool asset_browser_active_ = false;
    bool asset_browser_compositions_ = false;
    std::size_t asset_pack_index_ = 0;
    std::size_t asset_entry_index_ = 0;
    std::size_t asset_palette_index_ = 0;
    std::size_t asset_item_index_ = 0;
};

}  // namespace dr::win
