// Modal "choose your meter" window, the equivalent of the browser's Bluetooth chooser.
#pragma once

#include <windows.h>

#include <optional>

#include "../ble/ble.h"
#include "theme.h"

namespace um::ui {

// Scans while open. Returns nothing if the user cancels.
std::optional<ble::Advertisement> pick_device(HWND owner, const Theme& theme);

}  // namespace um::ui
