#pragma once

#include <windows.h>

#include <optional>
#include <string>

#include "../core/protocol.h"

namespace um::ui {

struct Options {
    std::optional<bool> dark;        // override the remembered theme
    std::optional<DeviceType> demo;  // simulate a meter instead of using Bluetooth
    std::wstring file;               // a saved log to open
};

// Creates the main window and runs the message loop until it is closed.
int run_app(HINSTANCE instance, int show, const Options& options);

}  // namespace um::ui
