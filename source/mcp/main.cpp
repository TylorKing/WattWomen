// UsbMeterMcp: the meter as tools for an AI, over standard input and output
// (Model Context Protocol, one JSON message a line).
//   --demo   simulated meter, no Bluetooth needed
#include <fcntl.h>
#include <io.h>
#include <windows.h>

#include <winrt/Windows.Foundation.h>

#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>

#include "server.h"

int main(int argc, char** argv) {
    // As in the app: DLLs only from the Windows system folder.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    // The messages are lines of UTF-8 and must pass through unchanged.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    winrt::init_apartment(winrt::apartment_type::multi_threaded);

    const bool demo = argc > 1 && std::string_view(argv[1]) == "--demo";
    um::mcp::Server server(demo ? um::mcp::make_demo_link() : um::mcp::make_ble_link());

    for (std::string line; std::getline(std::cin, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        if (const auto reply = server.handle(line)) std::cout << *reply << '\n' << std::flush;
    }
    return 0;
}
