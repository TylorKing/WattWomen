#include "theme.h"

#include <dwmapi.h>

namespace um::ui {
namespace {

constexpr COLORREF hex(unsigned rgb) { return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF); }

}  // namespace

// Series order follows um::Metric: voltage, current, power, energy, capacity,
// resistance, temperature, USB D-, USB D+.
Theme make_theme(bool dark) {
    Theme t;
    t.dark = dark;
    if (dark) {
        t.background = hex(0x171c23);
        t.surface = hex(0x222a34);
        t.surface_hover = hex(0x303b48);
        t.text = hex(0xe8edf3);
        t.muted = hex(0x97a6b8);
        t.border = hex(0x3a4654);
        t.grid = hex(0x2e3844);
        t.accent = hex(0x5aa2ee);
        t.good = hex(0x4fd18b);
        t.alert = hex(0xff7a66);
        t.custom = hex(0xff9a3c);
        t.note = hex(0x4a411a);
        t.note_edge = hex(0xc9aa3a);
        t.section = hex(0x8fa0b5);
        t.series = {hex(0xe3ad2b), hex(0x3cc6dd), hex(0xef76ac), hex(0xb594f5), hex(0x7da4f7),
                    hex(0xaebacb), hex(0xe89255), hex(0x86c86a), hex(0xc9c24e)};
    } else {
        t.background = hex(0xe9eef3);
        t.surface = hex(0xffffff);
        t.surface_hover = hex(0xe4ecf7);
        t.text = hex(0x16212c);
        t.muted = hex(0x566575);
        t.border = hex(0xc8d2dc);
        t.grid = hex(0xe3ebf2);
        t.accent = hex(0x1f5fbf);
        t.good = hex(0x1d9b56);
        t.alert = hex(0xc0392b);
        t.custom = hex(0xc75000);
        t.note = hex(0xfff2ae);
        t.note_edge = hex(0xa88600);
        t.section = hex(0x54657a);
        t.series = {hex(0x8f6000), hex(0x00708a), hex(0xa8326a), hex(0x6a3fb5), hex(0x2456b8),
                    hex(0x4b5d73), hex(0x8a4b1f), hex(0x35701a), hex(0x6e6100)};
    }
    return t;
}

void apply_title_bar(HWND window, const Theme& theme) {
    const BOOL dark = theme.dark;
    DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
}

}  // namespace um::ui
