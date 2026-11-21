#include "skel/win/win_shell.hpp"
#include "text/bitmap_font.hpp"
#include "render/win_renderer.hpp"
#include "skel/win/win_midi_backend.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

#include <windowsx.h>

namespace dr::win {

namespace {

constexpr UINT kMidiVoiceCommand = 1000;
constexpr UINT kLanguageCommand = 1100;
constexpr UINT kSoundCommand = 1200;
constexpr UINT kFontCommand = 2000;
#ifdef _DEBUG
constexpr UINT kDebugFontStatusCommand = 1303;
constexpr UINT kDebugFontTuneCommand = 1310;
constexpr UINT kDebugFontResetCommand = 1318;
#endif
constexpr std::array kMidiVoiceNames{L"3110c Firmware", L"Lloyd Bank"};

UINT external_font_command_count() {
    return static_cast<UINT>(std::min<std::size_t>(
        external_font_families().size(), 0xefff - kFontCommand));
}

std::wstring font_menu_label(const std::wstring& name) {
    std::wstring label;
    for (const auto c : name) {
        if (c == L'&') label.push_back(c);
        label.push_back(c);
    }
    return label;
}

std::string format_last_error(const char* prefix) {
    const DWORD error = GetLastError();
    LPWSTR raw = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER |
                        FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;

    const DWORD size = FormatMessageW(
        flags,
        nullptr,
        error,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&raw),
        0,
        nullptr);

    std::string message = prefix;
    message += " (error ";
    message += std::to_string(error);
    message += ")";

    if (size != 0 && raw != nullptr) {
        const int utf8_size =
            WideCharToMultiByte(CP_UTF8, 0, raw, -1, nullptr, 0, nullptr, nullptr);
        if (utf8_size > 1) {
            std::string utf8(static_cast<std::size_t>(utf8_size - 1), '\0');
            WideCharToMultiByte(
                CP_UTF8, 0, raw, -1, utf8.data(), utf8_size, nullptr, nullptr);
            message += ": ";
            message += utf8;
        }
        LocalFree(raw);
    }

    return message;
}

std::wstring widen_utf8(std::string_view value) {
    const auto length = static_cast<int>(value.size());
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                         value.data(), length, nullptr, 0);
    if (size <= 0) {
        return L"\uFFFD";
    }
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                        value.data(), length, result.data(), size);
    return result;
}

using MenuHandle = std::unique_ptr<std::remove_pointer_t<HMENU>, decltype(&DestroyMenu)>;

MenuHandle own_menu(HMENU menu) {
    if (menu == nullptr) {
        throw std::runtime_error(format_last_error("Could not create Windows settings menu"));
    }
    return MenuHandle{menu, DestroyMenu};
}

void append_menu_item(HMENU menu, UINT flags, UINT_PTR item, const wchar_t* label) {
    if (!AppendMenuW(menu, flags, item, label)) {
        throw std::runtime_error(format_last_error("Could not add Windows settings menu item"));
    }
}

void append_submenu(HMENU menu, MenuHandle& submenu, const wchar_t* label, bool enabled = true) {
    append_menu_item(menu, MF_POPUP | (enabled ? MF_ENABLED : MF_GRAYED),
                     reinterpret_cast<UINT_PTR>(submenu.get()), label);
    static_cast<void>(submenu.release());
}

}  // namespace

WinShell::WinShell(
    HINSTANCE instance,
    int show_command,
    std::filesystem::path resource_root,
    std::string locale)
    : instance_(instance),
      show_command_(show_command),
      runtime_(
          resource_root,
          std::make_unique<WinMidiBackend>(resource_root),
          std::move(locale)),
      last_tick_(std::chrono::steady_clock::now()) {}

WinShell::~WinShell() {
    if (ui_font_ != nullptr) {
        DeleteObject(ui_font_);
    }
}

int WinShell::run() {
    register_class();
    create_window();

    MSG message{};
    while (true) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                return static_cast<int>(message.wParam);
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }

        if (!update_frame()) {
            continue;
        }
        InvalidateRect(window_, nullptr, FALSE);
        Sleep(16);
    }
}

LRESULT CALLBACK WinShell::WindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* self = reinterpret_cast<WinShell*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        self = static_cast<WinShell*>(create->lpCreateParams);
        self->window_ = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    if (self != nullptr) {
        return self->handle_message(hwnd, message, wparam, lparam);
    }

    return DefWindowProcW(hwnd, message, wparam, lparam);
}

LRESULT WinShell::handle_message(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
#ifdef _DEBUG
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        if (message == WM_LBUTTONDBLCLK && debug_wide_view_clicked_) {
            // The switch moved on the first down; ignore the paired double-click
            // even if that point now lies over the board.
            debug_wide_view_clicked_ = false;
            return 0;
        }
        debug_wide_view_clicked_ = false;
        const auto& frame = runtime_.frame();
        if (asset_browser_active_ || frame.menu.screen != ScreenState::Game) {
            return 0;
        }
        RECT client{};
        GetClientRect(hwnd, &client);
        const POINT mouse{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        const bool wide_view = render::debug_wide_view_active(frame, debug_wide_view_);
        const auto wide_view_toggle = render::debug_wide_view_toggle_bounds(client, wide_view);
        const auto teleport_toggle = render::debug_teleport_toggle_bounds(client, wide_view);
        const bool hit_wide_view = PtInRect(&wide_view_toggle, mouse);
        if (hit_wide_view || PtInRect(&teleport_toggle, mouse)) {
            // A double-click's second down is WM_LBUTTONDBLCLK. Treat a
            // double-click on the switch as one toggle, not two.
            if (message == WM_LBUTTONDOWN) {
                if (hit_wide_view) {
                    debug_wide_view_ = !debug_wide_view_;
                    debug_wide_view_clicked_ = true;
                } else {
                    runtime_.debug_set_teleport_enabled(!frame.menu.debug_teleport_enabled);
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        if (message == WM_LBUTTONDBLCLK && frame.menu.debug_teleport_enabled) {
            const auto canvas_mouse = wide_view ? std::optional{mouse}
                : render::canvas_point(client, mouse);
            const auto view = render::game_board_view(client, frame, wide_view);
            if (canvas_mouse && view && PtInRect(&view->board, *canvas_mouse)) {
                const int world_pixel_x =
                    canvas_mouse->x - view->board.left + view->camera_pixel_x;
                const int world_pixel_y =
                    canvas_mouse->y - view->board.top + view->camera_pixel_y;
                if (world_pixel_x >= 0 && world_pixel_y >= 0) {
                    const int x = world_pixel_x / render::GameBoardView::kTileSize;
                    const int y = world_pixel_y / render::GameBoardView::kTileSize;
                    if (runtime_.debug_teleport_player(x, y)) {
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
            }
        }
        return 0;
    }
#endif
    case WM_KEYDOWN:
        if ((lparam & (1LL << 30)) == 0) {
            if (!handle_asset_browser_key(wparam)) {
                runtime_.on_key_down(static_cast<int>(wparam));
            }
        }
        return 0;
    case WM_KEYUP:
        if (!asset_browser_active_) {
            runtime_.on_key_up(static_cast<int>(wparam));
        }
        return 0;
    case WM_KILLFOCUS:
        release_gameplay_keys();
        return 0;
    case WM_ENTERMENULOOP:
#ifdef _DEBUG
        refresh_debug_font_menu();
#endif
        release_gameplay_keys();
        return 0;
    case WM_EXITMENULOOP:
        last_tick_ = std::chrono::steady_clock::now();
        return 0;
    case WM_COMMAND:
        if (lparam == 0 && HIWORD(wparam) == 0 && handle_settings_command(LOWORD(wparam))) {
            return 0;
        }
        break;
    case WM_GETMINMAXINFO: {
        auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
        const UINT dpi = GetDpiForWindow(hwnd);
        RECT minimum_client{0, 0, 240,
#ifdef _DEBUG
            384
#else
            320
#endif
        };
        AdjustWindowRectExForDpi(
            &minimum_client, WS_OVERLAPPEDWINDOW, TRUE, 0, dpi);
        limits->ptMinTrackSize.x = minimum_client.right - minimum_client.left;
        limits->ptMinTrackSize.y = minimum_client.bottom - minimum_client.top;
        return 0;
    }
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_DPICHANGED: {
        const auto* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        recreate_ui_font();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_PAINT:
        paint();
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void WinShell::create_window() {
    constexpr DWORD window_style = WS_OVERLAPPEDWINDOW;
    RECT initial_client{0, 0, 960, 640};
    AdjustWindowRectExForDpi(
        &initial_client, window_style, TRUE, 0, GetDpiForSystem());
    window_ = CreateWindowExW(
        0,
        kClassName,
        runtime_.window_title().c_str(),
        window_style,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        initial_client.right - initial_client.left,
        initial_client.bottom - initial_client.top,
        nullptr,
        nullptr,
        instance_,
        this);

    if (window_ == nullptr) {
        throw std::runtime_error(format_last_error("CreateWindowExW failed"));
    }

    attach_settings_menu();
    recreate_ui_font();

    ShowWindow(window_, show_command_);
    UpdateWindow(window_);
}

void WinShell::attach_settings_menu() {
    auto bar = own_menu(CreateMenu());
    auto settings = own_menu(CreatePopupMenu());
    auto languages = own_menu(CreatePopupMenu());
    auto voices = own_menu(CreatePopupMenu());

    const auto& options = runtime_.frame().available_languages;
    for (std::size_t i = 0; i < options.size(); ++i) {
        const auto name = widen_utf8(options[i].display_name);
        append_menu_item(languages.get(), MF_STRING, kLanguageCommand + i, name.c_str());
    }
    for (std::size_t i = 0; i < kMidiVoiceNames.size(); ++i) {
        append_menu_item(voices.get(), MF_STRING, kMidiVoiceCommand + i, kMidiVoiceNames[i]);
    }

    settings_menu_ = settings.get();
    language_menu_ = languages.get();
    midi_voice_menu_ = voices.get();
    append_submenu(settings.get(), languages, L"&Language", !options.empty());
    append_submenu(settings.get(), voices, L"&MIDI Voice");
    append_menu_item(settings.get(), MF_STRING, kSoundCommand, L"&Sound");
    auto fonts = own_menu(CreatePopupMenu());
    if (external_font_command_count() > 0) {
        font_menu_ = fonts.get();
        append_menu_item(font_menu_, MF_STRING, kFontCommand, L"System default (Microsoft YaHei UI)");
        for (UINT i = 0; i < external_font_command_count(); ++i) {
            const auto label = font_menu_label(external_font_families()[i]);
            append_menu_item(font_menu_, MF_STRING, kFontCommand + i + 1, label.c_str());
        }
    }
#ifdef _DEBUG
    font_tuning_menu_ = fonts.get();
    if (font_menu_) append_menu_item(fonts.get(), MF_SEPARATOR, 0, L"");
    for (UINT command = kDebugFontTuneCommand; command < kDebugFontResetCommand; ++command) {
        append_menu_item(fonts.get(), MF_STRING, command, L"");
    }
    append_menu_item(fonts.get(), MF_STRING, kDebugFontResetCommand, L"Reset tuning");
    append_menu_item(fonts.get(), MF_SEPARATOR, 0, L"");
    append_menu_item(fonts.get(), MF_STRING | MF_DISABLED | MF_GRAYED,
                     kDebugFontStatusCommand, L"Resolved face: (not rendered yet)");
    if (!font_menu_) append_submenu(settings.get(), fonts, L"Font &tuning");
#endif
    append_submenu(bar.get(), settings, L"&Settings");
    if (font_menu_) append_submenu(bar.get(), fonts, L"&Font");
    refresh_settings_checks();
    if (!SetMenu(window_, bar.get())) {
        throw std::runtime_error(format_last_error("Could not attach Windows settings menu"));
    }
    // The window owns the menu bar and all its submenus after SetMenu.
    static_cast<void>(bar.release());
}

void WinShell::refresh_settings_checks() const {
    const auto& frame = runtime_.frame();
    CheckMenuItem(settings_menu_, kSoundCommand,
                  MF_BYCOMMAND | (frame.menu.sound_enabled ? MF_CHECKED : MF_UNCHECKED));
    if (!frame.available_languages.empty()) {
        CheckMenuRadioItem(language_menu_, kLanguageCommand,
                           kLanguageCommand + static_cast<UINT>(frame.available_languages.size() - 1),
                           kLanguageCommand + static_cast<UINT>(frame.menu.language_index), MF_BYCOMMAND);
    }
    CheckMenuRadioItem(midi_voice_menu_, kMidiVoiceCommand,
                       kMidiVoiceCommand + static_cast<UINT>(kMidiVoiceNames.size() - 1),
                       kMidiVoiceCommand + frame.menu.midi_voice, MF_BYCOMMAND);
    refresh_font_checks();
}

void WinShell::refresh_font_checks() const {
    if (font_menu_) {
        CheckMenuRadioItem(font_menu_, kFontCommand, kFontCommand + external_font_command_count(),
            kFontCommand + static_cast<UINT>(fallback_font_index()), MF_BYCOMMAND);
    }
#ifdef _DEBUG
    refresh_debug_font_menu();
#endif
}

#ifdef _DEBUG
void WinShell::refresh_debug_font_menu() const {
    std::wstring status = L"Resolved face: ";
    const auto face = debug_last_resolved_font_face();
    status += face.empty() ? L"(not rendered yet)" : std::wstring(face);
    ModifyMenuW(font_tuning_menu_, kDebugFontStatusCommand,
        MF_BYCOMMAND | MF_STRING | MF_DISABLED | MF_GRAYED,
        kDebugFontStatusCommand, status.c_str());
    const auto tuning = debug_font_tuning();
    const std::array<std::wstring, 8> labels{
        L"Size: " + std::to_wstring(tuning.size) + L" logical [-]",
        L"Size: " + std::to_wstring(tuning.size) + L" logical [+]",
        L"Weight: " + std::to_wstring(tuning.weight) + L" [-]",
        L"Weight: " + std::to_wstring(tuning.weight) + L" [+]",
        L"X offset: " + std::to_wstring(tuning.offset_x) + L" logical [-]",
        L"X offset: " + std::to_wstring(tuning.offset_x) + L" logical [+]",
        L"Y offset: " + std::to_wstring(tuning.offset_y) + L" logical [-]",
        L"Y offset: " + std::to_wstring(tuning.offset_y) + L" logical [+]",
    };
    for (std::size_t index = 0; index < labels.size(); ++index) {
        ModifyMenuW(font_tuning_menu_, kDebugFontTuneCommand + static_cast<UINT>(index),
            MF_BYCOMMAND | MF_STRING, kDebugFontTuneCommand + static_cast<UINT>(index),
            labels[index].c_str());
    }
}
#endif

bool WinShell::handle_settings_command(UINT command) {
    if (font_menu_ && command >= kFontCommand && command - kFontCommand <= external_font_command_count()) {
        select_fallback_font(command - kFontCommand);
        refresh_font_checks();
        InvalidateRect(window_, nullptr, FALSE);
        return true;
    }
#ifdef _DEBUG
    if (command >= kDebugFontTuneCommand && command < kDebugFontResetCommand) {
        const UINT adjustment = command - kDebugFontTuneCommand;
        const auto field = static_cast<DebugFontTuningField>(adjustment / 2);
        adjust_debug_font_tuning(field, (adjustment % 2) == 0 ? -1 : 1);
        refresh_debug_font_menu();
        InvalidateRect(window_, nullptr, FALSE);
        return true;
    }
    if (command == kDebugFontResetCommand) {
        reset_debug_font_tuning();
        refresh_debug_font_menu();
        InvalidateRect(window_, nullptr, FALSE);
        return true;
    }
#endif
    if (command == kSoundCommand) {
        runtime_.set_host_sound_enabled(!runtime_.frame().menu.sound_enabled);
    } else if (command >= kLanguageCommand &&
        command - kLanguageCommand < runtime_.frame().available_languages.size()) {
        static_cast<void>(runtime_.set_host_language(command - kLanguageCommand));
    } else if (command >= kMidiVoiceCommand && command - kMidiVoiceCommand < kMidiVoiceNames.size()) {
        static_cast<void>(runtime_.set_host_midi_voice(
            static_cast<std::uint8_t>(command - kMidiVoiceCommand)));
    } else {
        return false;
    }
    refresh_settings_checks();
    InvalidateRect(window_, nullptr, FALSE);
    return true;
}

void WinShell::release_gameplay_keys() {
    constexpr std::array<int, 10> keys{VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN, VK_SPACE, VK_RETURN,
                                      VK_BACK, 'X', 'Z', VK_ESCAPE};
    for (const int key : keys) {
        runtime_.on_key_up(key);
    }
}

void WinShell::recreate_ui_font() {
    HFONT font = CreateFontW(
        -MulDiv(18, static_cast<int>(GetDpiForWindow(window_)), 96),
        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (font != nullptr) {
        if (ui_font_ != nullptr) {
            DeleteObject(ui_font_);
        }
        ui_font_ = font;
    }
}

void WinShell::register_class() const {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
#ifdef _DEBUG
    wc.style |= CS_DBLCLKS;
#endif
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = instance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kClassName;

    if (RegisterClassExW(&wc) == 0) {
        throw std::runtime_error(format_last_error("RegisterClassExW failed"));
    }
}

bool WinShell::update_frame() {
    const auto now = std::chrono::steady_clock::now();
    const std::chrono::duration<double> delta = now - last_tick_;
    last_tick_ = now;

    if (!asset_browser_active_) {
        runtime_.tick(delta.count());
    }
    if (runtime_.frame().menu.exit_requested) {
        DestroyWindow(window_);
        return false;
    }
    const auto title = asset_browser_active_ ? asset_browser_title() : runtime_.window_title();
    SetWindowTextW(window_, title.c_str());
    return true;
}

bool WinShell::handle_asset_browser_key(WPARAM key) {
    if (key == VK_F2) {
        asset_browser_active_ = !asset_browser_active_;
        release_gameplay_keys();
        normalize_asset_browser_selection();
        return true;
    }
    if (!asset_browser_active_) {
        return false;
    }
    if (key == VK_ESCAPE) {
        asset_browser_active_ = false;
        return true;
    }

    const auto& packs = runtime_.frame().sprite_packs;
    if (packs.empty()) {
        return true;
    }
    if (key == VK_PRIOR || key == VK_NEXT) {
        const int direction = key == VK_PRIOR ? -1 : 1;
        asset_pack_index_ = static_cast<std::size_t>(
            (static_cast<int>(asset_pack_index_) + direction + static_cast<int>(packs.size())) %
            static_cast<int>(packs.size()));
        asset_entry_index_ = 0;
        asset_palette_index_ = 0;
        asset_item_index_ = 0;
    } else if (key == VK_OEM_4 || key == VK_OEM_6) {
        const auto entry_count = packs[asset_pack_index_].entries.size();
        if (entry_count != 0) {
            const int direction = key == VK_OEM_4 ? -1 : 1;
            asset_entry_index_ = static_cast<std::size_t>(
                (static_cast<int>(asset_entry_index_) + direction +
                 static_cast<int>(entry_count)) % static_cast<int>(entry_count));
            asset_palette_index_ = 0;
            asset_item_index_ = 0;
        }
    } else if (key == VK_TAB) {
        asset_browser_compositions_ = !asset_browser_compositions_;
        asset_item_index_ = 0;
    } else if (key == VK_UP || key == VK_DOWN) {
        const auto& entry = packs[asset_pack_index_].entries[asset_entry_index_];
        if (entry.blob && entry.blob->palette_count != 0) {
            const int direction = key == VK_UP ? -1 : 1;
            asset_palette_index_ = static_cast<std::size_t>(
                (static_cast<int>(asset_palette_index_) + direction +
                 entry.blob->palette_count) % entry.blob->palette_count);
        }
    } else if (key == VK_LEFT || key == VK_RIGHT) {
        const auto& entry = packs[asset_pack_index_].entries[asset_entry_index_];
        if (entry.blob) {
            const auto item_count = asset_browser_compositions_
                ? entry.blob->compositions.size()
                : entry.blob->modules_by_palette[asset_palette_index_].size();
            if (item_count != 0) {
                const int direction = key == VK_LEFT ? -1 : 1;
                asset_item_index_ = static_cast<std::size_t>(
                    (static_cast<int>(asset_item_index_) + direction +
                     static_cast<int>(item_count)) % static_cast<int>(item_count));
            }
        }
    } else if (key == VK_HOME) {
        asset_item_index_ = 0;
    }
    normalize_asset_browser_selection();
    return true;
}

void WinShell::normalize_asset_browser_selection() {
    const auto& packs = runtime_.frame().sprite_packs;
    if (packs.empty()) {
        asset_pack_index_ = 0;
        asset_entry_index_ = 0;
        asset_palette_index_ = 0;
        asset_item_index_ = 0;
        return;
    }
    asset_pack_index_ %= packs.size();
    const auto& pack = packs[asset_pack_index_];
    if (pack.entries.empty()) {
        asset_entry_index_ = 0;
        return;
    }
    asset_entry_index_ %= pack.entries.size();
    const auto& entry = pack.entries[asset_entry_index_];
    if (!entry.blob || entry.blob->modules_by_palette.empty()) {
        asset_palette_index_ = 0;
        asset_item_index_ = 0;
        return;
    }
    asset_palette_index_ %= entry.blob->modules_by_palette.size();
    const auto item_count = asset_browser_compositions_
        ? entry.blob->compositions.size()
        : entry.blob->modules_by_palette[asset_palette_index_].size();
    asset_item_index_ = item_count == 0 ? 0 : asset_item_index_ % item_count;
}

std::wstring WinShell::asset_browser_title() const {
    return render::asset_browser_title(runtime_.frame(), {
        asset_browser_active_, asset_browser_compositions_, asset_pack_index_,
        asset_entry_index_, asset_palette_index_, asset_item_index_});
}

void WinShell::paint() {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(window_, &ps);
    RECT client{};
    GetClientRect(window_, &client);
#ifdef _DEBUG
    const bool debug_wide_view = debug_wide_view_;
#else
    constexpr bool debug_wide_view = false;
#endif
    painter_.paint_frame(hdc, client, ui_font_, runtime_.frame(), {
        asset_browser_active_, asset_browser_compositions_, asset_pack_index_,
        asset_entry_index_, asset_palette_index_, asset_item_index_}, false, debug_wide_view);
    EndPaint(window_, &ps);
}

}  // namespace dr::win
