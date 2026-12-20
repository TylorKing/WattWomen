#include "device_picker.h"

#include <uxtheme.h>

#include <format>
#include <memory>
#include <string>
#include <vector>

#include "button.h"

namespace um::ui {
namespace {

constexpr wchar_t kClassName[] = L"UsbMeterDevicePicker";
constexpr UINT kFound = WM_APP + 1;   // lparam: ble::Advertisement*
constexpr UINT kFailed = WM_APP + 2;  // lparam: std::wstring*
constexpr int kList = 101;
constexpr int kShowAll = 102;

struct Picker {
    HWND window = nullptr;
    HWND hint = nullptr;
    HWND list = nullptr;
    HWND show_all = nullptr;
    HWND connect = nullptr;
    HWND cancel = nullptr;
    HFONT font = nullptr;
    HBRUSH background = nullptr;
    HBRUSH surface = nullptr;
    Theme theme;
    UINT dpi = 96;
    std::vector<ble::Advertisement> found;  // every device seen
    std::vector<std::uint64_t> listed;      // addresses in list order
    std::optional<ble::Advertisement> result;
    std::unique_ptr<ble::Scanner> scanner;
    bool done = false;

    int px(int dip) const { return MulDiv(dip, static_cast<int>(dpi), 96); }
};

std::wstring label(const ble::Advertisement& a) {
    std::wstring address;
    for (int shift = 40; shift >= 0; shift -= 8) {
        if (!address.empty()) address += L':';
        address += std::format(L"{:02X}", (a.address >> shift) & 0xFF);
    }
    const std::wstring state = a.connected ? std::wstring(L"already connected to this PC")
                                           : std::format(L"{} dBm", a.rssi);
    return std::format(L"{}    {}    {}", a.name.empty() ? L"(no name)" : a.name, address, state);
}

const ble::Advertisement* find(const Picker& p, std::uint64_t address) {
    for (const auto& a : p.found) {
        if (a.address == address) return &a;
    }
    return nullptr;
}

// Adds or refreshes the list line for one device.
void show(Picker& p, const ble::Advertisement& a) {
    const bool wanted = ble::looks_like_meter(a) || SendMessageW(p.show_all, BM_GETCHECK, 0, 0) == BST_CHECKED;
    std::size_t index = 0;
    while (index < p.listed.size() && p.listed[index] != a.address) ++index;
    const bool present = index < p.listed.size();
    if (!wanted) return;

    const std::wstring text = label(a);
    const auto selected = SendMessageW(p.list, LB_GETCURSEL, 0, 0);
    const auto top = SendMessageW(p.list, LB_GETTOPINDEX, 0, 0);
    if (present) {
        std::wstring old(static_cast<std::size_t>(SendMessageW(p.list, LB_GETTEXTLEN, index, 0)) + 1, L'\0');
        SendMessageW(p.list, LB_GETTEXT, index, reinterpret_cast<LPARAM>(old.data()));
        if (text == old.c_str()) return;
        SendMessageW(p.list, LB_DELETESTRING, index, 0);
        SendMessageW(p.list, LB_INSERTSTRING, index, reinterpret_cast<LPARAM>(text.c_str()));
    } else {
        p.listed.push_back(a.address);
        SendMessageW(p.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
    SendMessageW(p.list, LB_SETTOPINDEX, top, 0);
    if (selected != LB_ERR) {
        SendMessageW(p.list, LB_SETCURSEL, selected, 0);
    } else if (ble::looks_like_meter(a)) {
        // Preselect the first meter so that Enter connects to it.
        SendMessageW(p.list, LB_SETCURSEL, index, 0);
        EnableWindow(p.connect, TRUE);
    }
}

void refill(Picker& p) {
    SendMessageW(p.list, LB_RESETCONTENT, 0, 0);
    p.listed.clear();
    EnableWindow(p.connect, FALSE);
    for (const auto& a : p.found) show(p, a);
}

void remember(Picker& p, const ble::Advertisement& a) {
    for (auto& known : p.found) {
        if (known.address != a.address) continue;
        // Name and service list often arrive in separate packets.
        if (!a.name.empty()) known.name = a.name;
        known.has_meter_service |= a.has_meter_service;
        known.connected |= a.connected;
        // Avoid redrawing the list for every tiny signal change.
        if (!a.connected && std::abs(known.rssi - a.rssi) >= 8) known.rssi = a.rssi;
        show(p, known);
        return;
    }
    p.found.push_back(a);
    show(p, a);
}

void accept(Picker& p) {
    const auto index = SendMessageW(p.list, LB_GETCURSEL, 0, 0);
    if (index == LB_ERR || static_cast<std::size_t>(index) >= p.listed.size()) return;
    if (const auto* a = find(p, p.listed[static_cast<std::size_t>(index)])) p.result = *a;
    p.done = true;
}

void layout(Picker& p) {
    RECT r{};
    GetClientRect(p.window, &r);
    const int m = p.px(12);
    const int button_h = p.px(32);
    const int button_w = p.px(96);
    const int bottom = r.bottom - m - button_h;
    MoveWindow(p.hint, m, m, r.right - 2 * m, p.px(40), TRUE);
    MoveWindow(p.list, m, m + p.px(46), r.right - 2 * m, bottom - m - p.px(46) - m, TRUE);
    MoveWindow(p.show_all, m, bottom, r.right - 3 * m - 2 * button_w - p.px(8), button_h, TRUE);
    MoveWindow(p.connect, r.right - m - 2 * button_w - p.px(8), bottom, button_w, button_h, TRUE);
    MoveWindow(p.cancel, r.right - m - button_w, bottom, button_w, button_h, TRUE);
}

LRESULT CALLBACK picker_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    Picker* p = reinterpret_cast<Picker*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        p = static_cast<Picker*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        p->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(p));
    }
    if (!p) return DefWindowProcW(window, message, wparam, lparam);

    switch (message) {
        case kFound: {
            std::unique_ptr<ble::Advertisement> a(reinterpret_cast<ble::Advertisement*>(lparam));
            remember(*p, *a);
            return 0;
        }
        case kFailed: {
            std::unique_ptr<std::wstring> error(reinterpret_cast<std::wstring*>(lparam));
            SetWindowTextW(p->hint, error->c_str());
            return 0;
        }
        case WM_COMMAND:
            switch (LOWORD(wparam)) {
                case IDOK: accept(*p); return 0;
                case IDCANCEL: p->done = true; return 0;
                case kShowAll: refill(*p); return 0;
                case kList:
                    if (HIWORD(wparam) == LBN_SELCHANGE) EnableWindow(p->connect, TRUE);
                    if (HIWORD(wparam) == LBN_DBLCLK) accept(*p);
                    return 0;
            }
            break;
        case DM_GETDEFID:
            return MAKELRESULT(IDOK, DC_HASDEFID);
        case WM_DRAWITEM: {
            const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
            draw_button(item, p->theme, p->font, item.CtlID == IDOK);
            return TRUE;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            SetTextColor(reinterpret_cast<HDC>(wparam), p->theme.text);
            SetBkColor(reinterpret_cast<HDC>(wparam), p->theme.background);
            return reinterpret_cast<LRESULT>(p->background);
        case WM_CTLCOLORLISTBOX:
            SetTextColor(reinterpret_cast<HDC>(wparam), p->theme.text);
            SetBkColor(reinterpret_cast<HDC>(wparam), p->theme.surface);
            return reinterpret_cast<LRESULT>(p->surface);
        case WM_ERASEBKGND: {
            RECT r{};
            GetClientRect(window, &r);
            FillRect(reinterpret_cast<HDC>(wparam), &r, p->background);
            return 1;
        }
        case WM_SIZE:
            if (p->cancel) layout(*p);
            return 0;
        case WM_CLOSE:
            p->done = true;
            return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

std::optional<ble::Advertisement> pick_device(HWND owner, const Theme& theme) {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW cls{sizeof(cls)};
    cls.lpfnWndProc = picker_proc;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpszClassName = kClassName;
    RegisterClassExW(&cls);  // fails harmlessly when already registered

    Picker p;
    p.theme = theme;
    p.dpi = GetDpiForWindow(owner);
    p.font = make_font(10, p.dpi);
    p.background = CreateSolidBrush(theme.background);
    p.surface = CreateSolidBrush(theme.surface);

    RECT parent{};
    GetWindowRect(owner, &parent);
    const int w = p.px(520);
    const int h = p.px(400);
    CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"Connect to a meter",
                    WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, (parent.left + parent.right - w) / 2,
                    (parent.top + parent.bottom - h) / 2, w, h, owner, nullptr, instance, &p);
    apply_title_bar(p.window, theme);

    const auto child = [&](const wchar_t* type, const wchar_t* text, DWORD style, int id) {
        HWND c = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, p.window,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(p.font), TRUE);
        return c;
    };
    p.hint = child(L"STATIC", L"Scanning for meters\u2026 Power the meter and keep it close to this PC.", 0, 0);
    p.list = child(L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | WS_BORDER | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, kList);
    p.show_all = child(L"BUTTON", L"Show all Bluetooth LE devices", WS_TABSTOP | BS_AUTOCHECKBOX, kShowAll);
    p.connect = create_button(p.window, IDOK, L"Connect");
    p.cancel = create_button(p.window, IDCANCEL, L"Cancel");
    EnableWindow(p.connect, FALSE);
    if (theme.dark) {
        SetWindowTheme(p.list, L"DarkMode_Explorer", nullptr);
        SetWindowTheme(p.show_all, L"", L"");  // the themed check box ignores the text colour
    }
    layout(p);

    p.scanner = std::make_unique<ble::Scanner>(
        [target = p.window](const ble::Advertisement& a) {
            auto copy = std::make_unique<ble::Advertisement>(a);
            if (PostMessageW(target, kFound, 0, reinterpret_cast<LPARAM>(copy.get()))) copy.release();
        },
        [target = p.window](std::wstring error) {
            auto copy = std::make_unique<std::wstring>(std::move(error));
            if (PostMessageW(target, kFailed, 0, reinterpret_cast<LPARAM>(copy.get()))) copy.release();
        });

    EnableWindow(owner, FALSE);
    ShowWindow(p.window, SW_SHOW);
    SetFocus(p.list);

    MSG msg{};
    while (!p.done) {
        const BOOL got = GetMessageW(&msg, nullptr, 0, 0);
        if (got <= 0) {
            PostQuitMessage(static_cast<int>(msg.wParam));  // let the main loop see it
            break;
        }
        if (!IsDialogMessageW(p.window, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    p.scanner.reset();
    // Free events that were posted before the scanner stopped.
    while (PeekMessageW(&msg, p.window, kFound, kFailed, PM_REMOVE)) {
        if (msg.message == kFound) delete reinterpret_cast<ble::Advertisement*>(msg.lParam);
        if (msg.message == kFailed) delete reinterpret_cast<std::wstring*>(msg.lParam);
    }
    EnableWindow(owner, TRUE);
    DestroyWindow(p.window);
    SetForegroundWindow(owner);
    DeleteObject(p.font);
    DeleteObject(p.background);
    DeleteObject(p.surface);
    return p.result;
}

}  // namespace um::ui
