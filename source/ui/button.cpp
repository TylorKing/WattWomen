#include "button.h"

#include <commctrl.h>

namespace um::ui {
namespace {

constexpr wchar_t kHoverProperty[] = L"um.hover";

LRESULT CALLBACK hover_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR) {
    switch (message) {
        case WM_MOUSEMOVE:
            if (!GetPropW(window, kHoverProperty)) {
                SetPropW(window, kHoverProperty, reinterpret_cast<HANDLE>(1));
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
                TrackMouseEvent(&track);
                InvalidateRect(window, nullptr, FALSE);
            }
            break;
        case WM_MOUSELEAVE:
            RemovePropW(window, kHoverProperty);
            InvalidateRect(window, nullptr, FALSE);
            break;
        case WM_NCDESTROY:
            RemovePropW(window, kHoverProperty);
            RemoveWindowSubclass(window, hover_proc, id);
            break;
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

}  // namespace

HWND create_button(HWND parent, int id, const wchar_t* text) {
    HWND button = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 0, 0,
                                  parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                  GetModuleHandleW(nullptr), nullptr);
    SetWindowSubclass(button, hover_proc, 1, 0);
    return button;
}

void draw_button(const DRAWITEMSTRUCT& item, const Theme& theme, HFONT font, bool primary) {
    HDC dc = item.hDC;
    RECT rect = item.rcItem;
    const bool hover = GetPropW(item.hwndItem, kHoverProperty) != nullptr;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;

    COLORREF fill = hover || pressed ? theme.surface_hover : theme.surface;
    COLORREF text = disabled ? theme.muted : theme.text;
    COLORREF outline = theme.border;
    if (primary && !disabled) {
        fill = theme.accent;
        text = theme.dark ? RGB(0x0b, 0x17, 0x22) : RGB(0xff, 0xff, 0xff);
        outline = hover || pressed ? theme.text : theme.accent;
    }

    HBRUSH backdrop = CreateSolidBrush(theme.background);
    FillRect(dc, &rect, backdrop);
    DeleteObject(backdrop);

    const int radius = MulDiv(8, static_cast<int>(GetDpiForWindow(item.hwndItem)), 96);
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, outline);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, radius, radius);

    wchar_t label[64]{};
    GetWindowTextW(item.hwndItem, label, 64);
    HGDIOBJ old_font = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    DrawTextW(dc, label, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    if ((item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT)) {
        RECT focus = rect;
        InflateRect(&focus, -3, -3);
        SetTextColor(dc, theme.text);
        SetBkColor(dc, fill);
        DrawFocusRect(dc, &focus);
    }

    SelectObject(dc, old_font);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

HFONT make_font(int point_size, UINT dpi, int weight) {
    return CreateFontW(-MulDiv(point_size, static_cast<int>(dpi), 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH,
                       L"Segoe UI");
}

}  // namespace um::ui
