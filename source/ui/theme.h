// Colours of the data-logger window: light by default, with a dark variant.
#pragma once

#include <windows.h>
#include <d2d1.h>

#include <array>

#include "../core/protocol.h"

namespace um::ui {

struct Theme {
    bool dark = false;
    COLORREF background{};  // window
    COLORREF surface{};     // panels and keys
    COLORREF surface_hover{};
    COLORREF text{};
    COLORREF muted{};
    COLORREF border{};
    COLORREF grid{};
    COLORREF accent{};  // selected keys, selection, drop targets
    COLORREF good{};    // connected
    COLORREF alert{};   // paused
    COLORREF custom{};  // a chart with its own time base
    COLORREF note{};       // the paper of a note
    COLORREF note_edge{};
    COLORREF section{};    // sections and their names
    std::array<COLORREF, kMetricCount> series{};  // one per um::Metric
};

Theme make_theme(bool dark);
// Matches the title bar to the content.
void apply_title_bar(HWND window, const Theme& theme);

inline D2D1_COLOR_F d2d(COLORREF c, float alpha = 1.0f) {
    return D2D1::ColorF(GetRValue(c) / 255.0f, GetGValue(c) / 255.0f, GetBValue(c) / 255.0f, alpha);
}

}  // namespace um::ui
