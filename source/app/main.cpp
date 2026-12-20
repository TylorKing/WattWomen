// Entry point. Options:
//   --demo[=usb|dc|ac]   simulated meter, no Bluetooth needed
//   --theme=light|dark   override the remembered theme
//   <file>.umlog         open a saved log
#include <windows.h>
#include <commctrl.h>
#include <objbase.h>
#include <shellapi.h>

#include <exception>
#include <string_view>

#include "../ui/main_window.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    // The same rule as the linker's /DEPENDENTLOADFLAG, for DLLs loaded later on.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    um::ui::Options options;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            const std::wstring_view a = argv[i];
            if (a == L"--demo" || a == L"--demo=usb") options.demo = um::DeviceType::USB;
            if (a == L"--demo=dc") options.demo = um::DeviceType::DC;
            if (a == L"--demo=ac") options.demo = um::DeviceType::AC;
            if (a == L"--theme=light") options.dark = false;
            if (a == L"--theme=dark") options.dark = true;
            if (!a.starts_with(L"--")) options.file = a;
        }
        LocalFree(argv);
    }

    // Single-threaded apartment: needed by the file dialogs and WIC on this thread.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);

    int result = 1;
    try {
        result = um::ui::run_app(instance, show, options);
    } catch (const std::exception& e) {
        MessageBoxA(nullptr, e.what(), "USB BLE Power Meter", MB_OK | MB_ICONERROR);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
