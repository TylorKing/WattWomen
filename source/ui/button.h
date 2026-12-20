// Real Win32 buttons (keyboard and screen reader support) drawn in the theme colours.
#pragma once

#include <windows.h>

#include "theme.h"

namespace um::ui {

HWND create_button(HWND parent, int id, const wchar_t* text);
// Handles WM_DRAWITEM for a button made by create_button().
void draw_button(const DRAWITEMSTRUCT& item, const Theme& theme, HFONT font, bool primary);

// The Segoe UI font at a given point size and DPI. The caller deletes it.
HFONT make_font(int point_size, UINT dpi, int weight = FW_NORMAL);

}  // namespace um::ui
