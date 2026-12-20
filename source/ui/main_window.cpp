#include "main_window.h"

#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>

#include "../ble/ble.h"
#include "../core/logfile.h"
#include "../core/session.h"
#include "../core/simulator.h"
#include "../resources/resource.h"
#include "dashboard.h"
#include "device_picker.h"
#include "format.h"

namespace um::ui {
namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t kMainClass[] = L"UsbMeterMain";
constexpr wchar_t kTitle[] = L"USB BLE Power Meter";
constexpr wchar_t kSettingsKey[] = L"Software\\UsbMeter";

constexpr UINT kBleEvent = WM_APP + 1;  // lparam: BleEvent*
constexpr UINT kDropEditor = WM_APP + 2;  // lparam: the finished text box
constexpr wchar_t kLogFiles[] = L"USB meter logs (*.umlog)\0*.umlog\0All files (*.*)\0*.*\0";
constexpr LONGLONG kLargestLog = 256 * 1024 * 1024;
constexpr UINT_PTR kDemoTimer = 1;
constexpr UINT_PTR kNoDataTimer = 2;
constexpr int kDemoHistory = 1200;  // seconds of simulated data at start

struct BleEvent {
    enum class Kind { Connected, Data, Disconnected } kind;
    std::vector<std::uint8_t> data;
    std::wstring error;
};

DWORD read_setting(const wchar_t* name, DWORD fallback) {
    DWORD value = 0;
    DWORD size = sizeof(value);
    const LSTATUS status =
        RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &value, &size);
    return status == ERROR_SUCCESS ? value : fallback;
}

void write_setting(const wchar_t* name, DWORD value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_DWORD, &value, sizeof(value));
}

// The chart layout is stored as text.
std::optional<std::string> read_text_setting(const wchar_t* name) {
    wchar_t value[2048]{};
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_SZ, nullptr, value, &size) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    std::string text;
    for (const wchar_t* c = value; *c; ++c) text += static_cast<char>(*c < 128 ? *c : '?');
    return text;
}

void write_text_setting(const wchar_t* name, const std::string& value) {
    const std::wstring text(value.begin(), value.end());
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_SZ, text.c_str(),
                    static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)));
}

// The presets, a name and its filters on each line.
std::vector<FilterPreset> read_presets() {
    std::vector<FilterPreset> presets;
    std::wstring all(8192, L'\0');
    DWORD size = static_cast<DWORD>(all.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"Presets", RRF_RT_REG_SZ, nullptr, all.data(), &size) !=
        ERROR_SUCCESS) {
        return presets;
    }
    all.resize(size / sizeof(wchar_t));
    while (!all.empty() && all.back() == L'\0') all.pop_back();
    for (std::size_t at = 0; at < all.size() && presets.size() < kMaxPresets;) {
        std::size_t end = all.find(L'\n', at);
        if (end == std::wstring::npos) end = all.size();
        const std::wstring line = all.substr(at, end - at);
        at = end + 1;
        const std::size_t tab = line.find(L'\t');
        if (tab == std::wstring::npos) continue;
        std::string text;
        for (const wchar_t c : line.substr(tab + 1)) text += static_cast<char>(c < 128 ? c : '?');
        if (const auto chain = parse_chain(text)) presets.push_back({line.substr(0, tab), *chain});
    }
    return presets;
}

void write_presets(const std::vector<FilterPreset>& presets) {
    std::wstring all;
    for (const FilterPreset& preset : presets) {
        const std::string chain = serialize(preset.chain);
        std::wstring name = preset.name;
        for (wchar_t& c : name) c = c < 32 ? L' ' : c;
        all += name + L'\t' + std::wstring(chain.begin(), chain.end()) + L'\n';
    }
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"Presets", REG_SZ, all.c_str(),
                    static_cast<DWORD>((all.size() + 1) * sizeof(wchar_t)));
}

// A menu that returns the chosen command, or 0.
class Menu {
public:
    Menu() : menu_(CreatePopupMenu()) {}
    ~Menu() {
        if (menu_) DestroyMenu(menu_);
    }
    Menu(const Menu&) = delete;
    Menu& operator=(const Menu&) = delete;

    void item(int command, const std::wstring& label, bool enabled = true, bool checked = false) {
        AppendMenuW(menu_, MF_STRING | (enabled ? 0 : MF_GRAYED) | (checked ? MF_CHECKED : 0),
                    static_cast<UINT_PTR>(command), label.c_str());
    }
    void line() { AppendMenuW(menu_, MF_SEPARATOR, 0, nullptr); }
    void submenu(Menu& child, const wchar_t* label) {
        AppendMenuW(menu_, MF_POPUP, reinterpret_cast<UINT_PTR>(child.menu_), label);
        child.menu_ = nullptr;  // destroyed together with this menu
    }
    int show(HWND owner, POINT at) {
        return TrackPopupMenu(menu_, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN, at.x, at.y, 0, owner,
                              nullptr);
    }

private:
    HMENU menu_;
};

bool write_file(const std::wstring& path, const std::string& content) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr) &&
                    FlushFileBuffers(file);
    CloseHandle(file);
    return ok && written == content.size();
}

// Writes beside the file first, so that a failure leaves the old one whole.
bool replace_file(const std::wstring& path, const std::string& content) {
    const std::wstring part = path + L".part";
    if (write_file(part, content) &&
        MoveFileExW(part.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return true;
    }
    DeleteFileW(part.c_str());
    return false;
}

std::optional<std::string> read_file(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return std::nullopt;
    std::optional<std::string> content;
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) && size.QuadPart <= kLargestLog) {
        std::string text(static_cast<std::size_t>(size.QuadPart), '\0');
        DWORD read = 0;
        if (ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &read, nullptr) && read == text.size()) {
            content = std::move(text);
        }
    }
    CloseHandle(file);
    return content;
}

std::optional<std::wstring> open_dialog(HWND owner) {
    wchar_t path[MAX_PATH]{};
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = kLogFiles;
    dialog.lpstrFile = path;
    dialog.nMaxFile = MAX_PATH;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&dialog)) return std::nullopt;
    return std::wstring(path);
}

std::wstring name_of(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::optional<std::wstring> save_dialog(HWND owner, const wchar_t* filter, const std::wstring& name,
                                        const wchar_t* extension) {
    wchar_t path[MAX_PATH]{};
    wcscpy_s(path, name.c_str());
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter;
    dialog.lpstrFile = path;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrDefExt = extension;
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) return std::nullopt;
    return std::wstring(path);
}

// "meter-20261219-1405.csv"
std::wstring file_name(const wchar_t* extension) {
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t name[64]{};
    swprintf_s(name, L"meter-%04u%02u%02u-%02u%02u.%s", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, extension);
    return name;
}

bool copy_to_clipboard(HWND owner, const std::wstring& text) {
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory) return false;
    if (void* target = GlobalLock(memory)) {
        memcpy(target, text.c_str(), bytes);
        GlobalUnlock(memory);
        if (OpenClipboard(owner)) {
            EmptyClipboard();
            const bool placed = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
            CloseClipboard();
            if (placed) return true;  // the clipboard owns the memory now
        }
    }
    GlobalFree(memory);
    return false;
}

class App {
public:
    explicit App(const Options& options) : options_(options) {}

    bool create(HINSTANCE instance, int show);
    HWND window() const { return window_; }
    void command(int command);

    static LRESULT CALLBACK proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

private:
    LRESULT on_message(UINT message, WPARAM wparam, LPARAM lparam);

    POINT screen_point(float x, float y) const;
    POINT below(int command) const;  // where a key's menu opens
    void step_menu(bool add);
    void preset_menu();
    void chart_time_menu();
    void meter_menu();
    void file_menu();
    void context_menu(const Target& target, POINT at);
    void sync_editor();             // shows or removes the text box
    void finish_editor(bool keep);  // takes what was typed, or drops it
    static LRESULT CALLBACK editor_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                        DWORD_PTR data);

    // The log as a document.
    void new_document();
    bool unsaved() const;
    std::string layout_key() const;  // what of the view counts as a change
    bool confirm_discard();          // false: the user wants to keep what is there
    bool save(bool choose_name);
    void open();
    bool load(const std::wstring& path);
    ViewState view_state() const;
    void restore_window(const ViewState& view);
    void update_cursor();

    void load_settings();
    void save_settings();
    void apply_theme();
    void refresh();  // repaint and bring the window title up to date
    void paint();
    Model model() const;

    void toggle_connection();
    void stop();
    void start_session();  // a fresh recording for a new connection
    void on_ble(const BleEvent& event);
    void on_bytes(const std::vector<std::uint8_t>& bytes);
    void start_demo(DeviceType type);
    void save_csv(int command);
    void save_image();
    void error(const std::wstring& message);

    float to_dip(int pixels) const { return pixels * 96.0f / dpi_; }
    int px(int dip) const { return MulDiv(dip, static_cast<int>(dpi_), 96); }

    Options options_;
    UINT dpi_ = 96;
    HWND window_ = nullptr;

    ComPtr<ID2D1Factory> d2d_;
    ComPtr<ID2D1HwndRenderTarget> target_;
    Dashboard dashboard_;
    Session session_;
    FrameAssembler assembler_;
    ReportGate gate_;
    std::unique_ptr<ble::Client> client_;
    std::unique_ptr<Simulator> simulator_;
    Link link_ = Link::Idle;
    std::wstring device_name_;
    bool silent_ = false;  // connected, but nothing received yet

    HWND editor_ = nullptr;  // the text box of a note or section
    HFONT editor_font_ = nullptr;
    HBRUSH editor_brush_ = nullptr;

    std::wstring path_;  // the log's file, if it has one
    std::uint64_t recorded_ = 0, saved_recorded_ = 0;  // readings from a meter
    std::uint64_t saved_notes_ = 0;
    std::string saved_layout_;
};

bool App::create(HINSTANCE instance, int show) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf()))) return false;

    WNDCLASSEXW cls{sizeof(cls)};
    cls.style = CS_DBLCLKS;
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    cls.hIconSm = cls.hIcon;
    cls.lpfnWndProc = proc;
    cls.lpszClassName = kMainClass;
    if (!RegisterClassExW(&cls)) return false;
    if (!CreateWindowExW(0, kMainClass, kTitle, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
                         CW_USEDEFAULT, nullptr, nullptr, instance, this)) {
        return false;
    }
    dpi_ = GetDpiForWindow(window_);
    const HMENU system = GetSystemMenu(window_, FALSE);
    AppendMenuW(system, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(system, MF_STRING, id::kTheme, L"Dark colours");
    load_settings();
    apply_theme();

    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;
    const int w = std::min<int>(px(1340), work.right - work.left);
    const int h = std::min<int>(px(900), work.bottom - work.top);
    SetWindowPos(window_, nullptr, (work.left + work.right - w) / 2, (work.top + work.bottom - h) / 2, w, h,
                 SWP_NOZORDER);

    auto post = [target = window_](BleEvent event) {
        auto copy = std::make_unique<BleEvent>(std::move(event));
        if (PostMessageW(target, kBleEvent, 0, reinterpret_cast<LPARAM>(copy.get()))) copy.release();
    };
    client_ = std::make_unique<ble::Client>(ble::ClientEvents{
        .connected = [post] { post({.kind = BleEvent::Kind::Connected}); },
        .data = [post](std::vector<std::uint8_t> d) { post({.kind = BleEvent::Kind::Data, .data = std::move(d)}); },
        .disconnected = [post](std::wstring e) { post({.kind = BleEvent::Kind::Disconnected, .error = std::move(e)}); },
    });

    if (options_.demo && options_.file.empty()) start_demo(*options_.demo);
    refresh();
    ShowWindow(window_, show);
    if (!options_.file.empty()) load(options_.file);
    return true;
}

// Demo mode neither reads nor writes settings, so it always looks the same.
void App::load_settings() {
    Settings& s = dashboard_.settings();
    if (!options_.demo) {
        s.dark = read_setting(L"Dark", s.dark) != 0;
        s.time_base = static_cast<int>(read_setting(L"TimeBase", static_cast<DWORD>(s.time_base)));
        if (const auto text = read_text_setting(L"Filters")) {
            if (const auto chain = parse_chain(*text)) s.filters = *chain;
        } else {
            // Earlier versions: one filter and its time, before that only a
            // moving average, 0 = off and then 5 to 60 s.
            const DWORD averaging = read_setting(L"Averaging", 0);
            s.filters = legacy_chain(static_cast<int>(read_setting(L"Filter", averaging ? 1 : 0)),
                                     static_cast<int>(read_setting(L"Smoothing", averaging ? averaging - 1 : 1)));
        }
        s.presets = read_presets();
        s.csv_interval = static_cast<int>(read_setting(L"CsvInterval", static_cast<DWORD>(s.csv_interval)));
        s.sync = read_setting(L"Sync", s.sync) != 0;
        if (const auto text = read_text_setting(L"Charts")) {
            if (const auto charts = ChartLayout::parse(*text)) s.charts = *charts;
        }
        if (const auto text = read_text_setting(L"ChartFilters")) s.charts.parse_filters(*text);
    }
    if (options_.dark) s.dark = *options_.dark;
    dashboard_.apply_settings();
}

void App::save_settings() {
    if (options_.demo) return;
    const Settings& s = dashboard_.settings();
    if (!options_.dark) write_setting(L"Dark", s.dark);
    write_setting(L"TimeBase", static_cast<DWORD>(s.time_base));
    write_text_setting(L"Filters", serialize(s.filters));
    write_text_setting(L"ChartFilters", s.charts.serialize_filters());
    write_presets(s.presets);
    write_setting(L"CsvInterval", static_cast<DWORD>(s.csv_interval));
    write_setting(L"Sync", s.sync);
    write_text_setting(L"Charts", s.charts.serialize());
}

void App::apply_theme() {
    dashboard_.apply_colours();
    apply_title_bar(window_, dashboard_.theme());
    CheckMenuItem(GetSystemMenu(window_, FALSE), id::kTheme,
                  dashboard_.theme().dark ? MF_CHECKED : MF_UNCHECKED);
    InvalidateRect(window_, nullptr, FALSE);
}

Model App::model() const {
    return Model{.session = session_,
                 .link = link_,
                 .device = device_name_,
                 .silent = silent_,
                 .can_send = link_ == Link::Connected && !simulator_,
                 .file = name_of(path_)};
}

void App::refresh() {
    // The title shows the state in the taskbar too.
    std::wstring title = kTitle;
    if (link_ == Link::Connecting) title = L"Connecting to " + device_name_ + L" - " + title;
    if (link_ == Link::Connected) title = device_name_ + L" - " + title;
    if (session_.paused()) title = L"Paused - " + title;
    // A bullet marks what is not saved yet.
    if (!path_.empty()) {
        title = name_of(path_) + (unsaved() ? L" \u2022 - " : L" - ") + title;
    } else if (unsaved()) {
        title = L"\u2022 " + title;
    }
    wchar_t current[256]{};
    GetWindowTextW(window_, current, 256);
    if (title != current) SetWindowTextW(window_, title.c_str());
    InvalidateRect(window_, nullptr, FALSE);
}

void App::paint() {
    PAINTSTRUCT ps{};
    BeginPaint(window_, &ps);
    RECT r{};
    GetClientRect(window_, &r);
    const D2D1_SIZE_U size = D2D1::SizeU(r.right, r.bottom);
    if (!target_) {
        D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties();
        properties.dpiX = properties.dpiY = static_cast<float>(dpi_);
        d2d_->CreateHwndRenderTarget(properties, D2D1::HwndRenderTargetProperties(window_, size), &target_);
    }
    if (target_ && size.width && size.height) {
        target_->BeginDraw();
        dashboard_.draw(target_.Get(), target_->GetSize(), model());
        if (target_->EndDraw() == D2DERR_RECREATE_TARGET) {
            target_.Reset();
            InvalidateRect(window_, nullptr, FALSE);
        }
    }
    EndPaint(window_, &ps);
}

void App::error(const std::wstring& message) {
    MessageBoxW(window_, message.c_str(), kTitle, MB_OK | MB_ICONWARNING);
}

void App::new_document() {
    finish_editor(false);
    session_.clear();
    dashboard_.reset_view();
    path_.clear();
    saved_recorded_ = recorded_;
    saved_notes_ = dashboard_.annotations().revision();
}

void App::start_session() {
    new_document();
    session_.set_paused(false);
    assembler_.clear();
    gate_.reset();
    silent_ = false;
}

void App::toggle_connection() {
    if (link_ != Link::Idle) {
        stop();
        return;
    }
    // A new connection starts a new log.
    if (!confirm_discard()) return;
    const auto device = pick_device(window_, dashboard_.theme());
    if (!device) return;
    device_name_ = device->name.empty() ? L"meter" : device->name;
    link_ = Link::Connecting;
    client_->connect(device->address, device->random_address);
    refresh();
}

void App::stop() {
    KillTimer(window_, kNoDataTimer);
    silent_ = false;
    if (simulator_) {
        KillTimer(window_, kDemoTimer);
        simulator_.reset();
    } else {
        client_->disconnect();
    }
    link_ = Link::Idle;
    refresh();
}

void App::on_ble(const BleEvent& event) {
    switch (event.kind) {
        case BleEvent::Kind::Connected:
            // Ignore an event that was already queued when the user cancelled.
            if (link_ != Link::Connecting) return;
            link_ = Link::Connected;
            start_session();
            SetTimer(window_, kNoDataTimer, 5000, nullptr);
            break;
        case BleEvent::Kind::Data:
            if (link_ == Link::Connected && !simulator_) on_bytes(event.data);
            return;
        case BleEvent::Kind::Disconnected:
            // After Disconnect or Cancel the state is Idle already.
            if (link_ == Link::Idle || simulator_) return;
            link_ = Link::Idle;
            silent_ = false;
            KillTimer(window_, kNoDataTimer);
            refresh();
            if (!event.error.empty()) error(event.error);
            return;
    }
    refresh();
}

void App::on_bytes(const std::vector<std::uint8_t>& bytes) {
    for (const auto& packet : assembler_.push(bytes)) {
        const auto reading = parse_report(packet);
        if (!reading || !gate_.accept(*reading)) continue;
        silent_ = false;
        KillTimer(window_, kNoDataTimer);
        if (session_.add(*reading)) {
            ++recorded_;
            refresh();
        }
    }
}

void App::start_demo(DeviceType type) {
    start_session();
    simulator_ = std::make_unique<Simulator>(type);
    device_name_ = L"Demo meter";
    link_ = Link::Connected;
    // Fill in the past so that there is something to look at.
    const auto now = std::chrono::system_clock::now();
    for (int i = kDemoHistory; i > 0; --i) {
        if (auto reading = parse_report(simulator_->next())) {
            reading->time = now - std::chrono::seconds(i);
            session_.add(*reading);
        }
    }
    SetTimer(window_, kDemoTimer, 1000, nullptr);
}

void App::save_csv(int command) {
    if (!session_.last()) {
        error(L"There is nothing to export yet. Connect a meter first.");
        return;
    }
    // Take the snapshot now: readings keep arriving while the dialog is open.
    const std::string csv = to_csv(session_.history(), dashboard_.export_options(command, session_));
    const auto path =
        save_dialog(window_, L"CSV files (*.csv)\0*.csv\0All files (*.*)\0*.*\0", file_name(L"csv"), L"csv");
    if (!path) return;
    if (!write_file(*path, csv)) {
        error(L"Could not write " + *path);
        return;
    }
    dashboard_.set_notice(L"Saved " + *path);
}

void App::save_image() {
    if (!session_.last()) {
        error(L"There is nothing to export yet. Connect a meter first.");
        return;
    }
    const Session snapshot = session_;
    const auto path = save_dialog(window_, L"PNG images (*.png)\0*.png\0", file_name(L"png"), L"png");
    if (!path) return;

    // The charts and their statistics, at 144 DPI or more.
    const Model picture = model();
    const Model frozen{.session = snapshot, .link = picture.link, .device = picture.device};
    const D2D1_SIZE_F size = dashboard_.report_size(frozen);
    const float dpi = std::max(144.0f, static_cast<float>(dpi_));
    const auto width = static_cast<UINT>(std::lround(size.width * dpi / 96));
    const auto height = static_cast<UINT>(std::lround(size.height * dpi / 96));

    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmap> bitmap;
    ComPtr<ID2D1RenderTarget> target;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (SUCCEEDED(hr)) {
        hr = wic->CreateBitmap(width, height, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnDemand, &bitmap);
    }
    if (SUCCEEDED(hr)) {
        auto properties = D2D1::RenderTargetProperties();
        properties.dpiX = properties.dpiY = dpi;
        hr = d2d_->CreateWicBitmapRenderTarget(bitmap.Get(), properties, &target);
    }
    if (SUCCEEDED(hr)) {
        target->BeginDraw();
        dashboard_.draw_report(target.Get(), frozen);
        hr = target->EndDraw();
    }
    if (SUCCEEDED(hr)) hr = wic->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(path->c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->WriteSource(bitmap.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (FAILED(hr)) {
        error(L"Could not write " + *path);
        return;
    }
    dashboard_.set_notice(L"Saved " + *path);
}

std::string App::layout_key() const {
    const Settings& s = dashboard_.settings();
    return s.charts.serialize() + '/' + std::to_string(s.time_base) + '/' + serialize(s.filters) + '/' +
           s.charts.serialize_filters() + '/' + std::to_string(s.sync);
}

bool App::unsaved() const {
    if (recorded_ != saved_recorded_) return true;
    const Annotations& notes = dashboard_.annotations();
    if (path_.empty()) return !notes.empty() && notes.revision() != saved_notes_;
    return notes.revision() != saved_notes_ || layout_key() != saved_layout_;
}

bool App::confirm_discard() {
    finish_editor(true);
    if (!unsaved()) return true;
    const std::wstring what = path_.empty() ? std::wstring(L"this log") : name_of(path_);
    const int answer = MessageBoxW(window_,
                                   (L"Save " + what + L" first?\n\nReadings and notes that are not saved get lost.").c_str(),
                                   kTitle, MB_YESNOCANCEL | MB_ICONWARNING);
    if (answer == IDYES) return save(false);
    return answer == IDNO;
}

ViewState App::view_state() const {
    ViewState view = dashboard_.view_state();
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (GetWindowPlacement(window_, &placement)) {
        const RECT& r = placement.rcNormalPosition;
        view.width = MulDiv(r.right - r.left, 96, static_cast<int>(dpi_));
        view.height = MulDiv(r.bottom - r.top, 96, static_cast<int>(dpi_));
        view.maximized = IsZoomed(window_) != FALSE;
    }
    return view;
}

// The saved size, as far as this screen has room for it.
void App::restore_window(const ViewState& view) {
    if (view.width <= 0 || view.height <= 0) return;
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;
    if (view.maximized) {
        ShowWindow(window_, SW_MAXIMIZE);
        return;
    }
    if (IsZoomed(window_)) ShowWindow(window_, SW_RESTORE);
    const int w = std::min<int>(px(view.width), work.right - work.left);
    const int h = std::min<int>(px(view.height), work.bottom - work.top);
    RECT now{};
    GetWindowRect(window_, &now);
    const int x = std::clamp<int>(now.left, work.left, work.right - w);
    const int y = std::clamp<int>(now.top, work.top, work.bottom - h);
    SetWindowPos(window_, nullptr, x, y, w, h, SWP_NOZORDER);
}

bool App::save(bool choose_name) {
    finish_editor(true);
    if (!session_.last()) {
        error(L"There is nothing to save yet. Connect a meter first.");
        return false;
    }
    // Take the snapshot now: readings keep arriving while the dialog is open.
    const std::string content = write_log(view_state(), session_.history(), dashboard_.annotations());
    const std::uint64_t recorded = recorded_;
    const std::uint64_t notes = dashboard_.annotations().revision();
    const std::string layout = layout_key();

    std::wstring path = path_;
    if (choose_name || path.empty()) {
        const auto chosen = save_dialog(window_, kLogFiles, path.empty() ? file_name(L"umlog") : name_of(path), L"umlog");
        if (!chosen) return false;
        path = *chosen;
    }
    if (!replace_file(path, content)) {
        error(L"Could not write " + path);
        return false;
    }
    path_ = path;
    saved_recorded_ = recorded;
    saved_notes_ = notes;
    saved_layout_ = layout;
    dashboard_.set_notice(L"Saved " + path);
    refresh();
    return true;
}

bool App::load(const std::wstring& path) {
    const auto content = read_file(path);
    std::string problem;
    auto document = content ? read_log(*content, &problem) : std::nullopt;
    if (!document) {
        if (!content) problem = "It cannot be read, or it is too large.";
        error(L"Could not open " + path + L"\n\n" + from_utf8(problem));
        return false;
    }
    if (link_ != Link::Idle) stop();
    new_document();
    session_.restore(std::move(document->history));
    dashboard_.restore(document->view);
    dashboard_.annotations() = document->annotations;
    if (options_.dark) dashboard_.settings().dark = *options_.dark;
    apply_theme();
    restore_window(document->view);
    path_ = path;
    saved_notes_ = dashboard_.annotations().revision();
    saved_layout_ = layout_key();
    refresh();
    return true;
}

void App::open() {
    if (!confirm_discard()) return;
    if (const auto path = open_dialog(window_)) load(*path);
}

// ---------------------------------------------------------------- the text box

void App::sync_editor() {
    const auto& editing = dashboard_.editing();
    if (!editing) {
        finish_editor(false);
        return;
    }
    if (editor_) return;
    const D2D1_RECT_F& box = editing->box;
    const auto pixels = [this](float v) { return static_cast<int>(std::lround(v * dpi_ / 96)); };
    editor_ = CreateWindowExW(0, L"EDIT", editing->text.c_str(), WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL,
                              pixels(box.left), pixels(box.top), pixels(box.right - box.left),
                              pixels(box.bottom - box.top), window_, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!editor_) {
        dashboard_.cancel_edit();
        return;
    }
    if (editor_font_) DeleteObject(editor_font_);
    editor_font_ = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                               CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    SendMessageW(editor_, WM_SETFONT, reinterpret_cast<WPARAM>(editor_font_), FALSE);
    SendMessageW(editor_, EM_SETLIMITTEXT, 60, 0);
    SendMessageW(editor_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(6), px(6)));
    SendMessageW(editor_, EM_SETSEL, 0, -1);
    SetWindowSubclass(editor_, editor_proc, 1, reinterpret_cast<DWORD_PTR>(this));
    SetFocus(editor_);
}

void App::finish_editor(bool keep) {
    // Taken first: what follows moves the focus, which leads here again.
    const HWND editor = std::exchange(editor_, nullptr);
    if (!editor) return;
    wchar_t text[128]{};
    GetWindowTextW(editor, text, 128);
    if (keep) {
        dashboard_.commit_edit(text);
        save_settings();  // a preset or a filter value may have changed
    } else {
        dashboard_.cancel_edit();
    }
    if (GetFocus() == editor) SetFocus(window_);
    ShowWindow(editor, SW_HIDE);
    // Destroyed later: this may be running inside one of its own messages.
    PostMessageW(window_, kDropEditor, 0, reinterpret_cast<LPARAM>(editor));
    refresh();
    UpdateWindow(window_);  // a new note moves the places of the others
}

LRESULT CALLBACK App::editor_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id,
                                  DWORD_PTR data) {
    App* app = reinterpret_cast<App*>(data);
    switch (message) {
        case WM_KEYDOWN:
            if (wparam == VK_RETURN || wparam == VK_ESCAPE) {
                app->finish_editor(wparam == VK_RETURN);
                return 0;
            }
            break;
        case WM_CHAR:
            if (wparam == L'\r' || wparam == VK_ESCAPE) return 0;  // no beep
            break;
        case WM_KILLFOCUS:
            if (app->editor_ == window) app->finish_editor(true);
            break;
        case WM_NCDESTROY:
            RemoveWindowSubclass(window, editor_proc, id);
            break;
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

POINT App::screen_point(float x, float y) const {
    POINT p{static_cast<LONG>(std::lround(x * dpi_ / 96)), static_cast<LONG>(std::lround(y * dpi_ / 96))};
    ClientToScreen(window_, &p);
    return p;
}

POINT App::below(int command) const {
    const auto r = dashboard_.rect_of(command);
    return r ? screen_point(r->left, r->bottom + 2) : screen_point(0, 52);
}

// The filters, to add one or to replace the one of a step.
void App::step_menu(bool add) {
    constexpr Filter kinds[] = {Filter::Spikes, Filter::Average, Filter::Exponential, Filter::SavitzkyGolay,
                                Filter::Fir,    Filter::Fft,     Filter::Kalman};
    const int step = dashboard_.menu_step();
    const FilterChain& chain = dashboard_.panel_chain();
    Menu menu;
    for (const Filter kind : kinds) {
        const bool now = !add && static_cast<std::size_t>(step) < chain.size() && chain[step].kind == kind;
        menu.item((add ? id::kAddStepFirst : id::kSetKindFirst) + static_cast<int>(kind), filter_name(kind), true, now);
    }
    const auto r = add ? dashboard_.rect_of(id::kStepAdd) : dashboard_.rect_of(id::kStepKind, step);
    command(menu.show(window_, r ? screen_point(r->left, r->bottom + 2) : screen_point(0, 52)));
}

void App::preset_menu() {
    const std::vector<std::wstring> names = dashboard_.preset_names();
    const std::size_t built_in = built_in_presets().size();
    Menu menu;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i == built_in) menu.line();
        menu.item(id::kPresetFirst + static_cast<int>(i), names[i]);
    }
    Menu gone;
    if (names.size() > built_in) {
        for (std::size_t i = built_in; i < names.size(); ++i) {
            gone.item(id::kPresetDeleteFirst + static_cast<int>(i - built_in), names[i]);
        }
        menu.line();
        menu.submenu(gone, L"Delete");
    }
    command(menu.show(window_, below(id::kPresetMenu)));
}

void App::chart_time_menu() {
    constexpr const wchar_t* names[] = {L"30 s", L"1 min", L"5 min", L"15 min", L"1 h", L"All"};
    static_assert(std::size(names) == ChartLayout::kTimeChoices);
    const Settings& s = dashboard_.settings();
    const int chart = dashboard_.menu_chart();
    if (chart < 0 || chart >= static_cast<int>(s.charts.size())) return;
    const int first = id::kChartTimeFirst + chart * 10;
    const int own = s.charts.time(static_cast<std::size_t>(chart)).choice;
    Menu menu;
    menu.item(first + id::kFollow, std::wstring(L"Same as all charts (") + names[s.time_base] + L")", true, own < 0);
    menu.line();
    for (int i = 0; i < static_cast<int>(std::size(names)); ++i) menu.item(first + i, names[i], true, own == i);
    const auto r = dashboard_.rect_of(id::kChartTimeMenu, chart);
    command(menu.show(window_, r ? screen_point(r->left, r->bottom + 2) : screen_point(0, 52)));
}

void App::meter_menu() {
    const bool can = model().can_send;
    Menu menu;
    const auto entry = [&](Command c, const wchar_t* label) {
        menu.item(id::kMeterFirst + static_cast<int>(c), label, can);
    };
    entry(Command::ResetEnergy, L"Reset the meter's Wh");
    entry(Command::ResetCapacity, L"Reset the meter's mAh");
    entry(Command::ResetRuntime, L"Reset the meter's time");
    entry(Command::ResetAll, L"Reset all counters");
    menu.line();
    entry(Command::Setup, L"Press Setup");
    entry(Command::Enter, L"Press Enter");
    entry(Command::Plus, L"Press +");
    entry(Command::Minus, L"Press \u2212");
    entry(Command::UsbPlus, L"Press + (USB meter)");
    entry(Command::UsbMinus, L"Press \u2212 (USB meter)");
    command(menu.show(window_, below(id::kMeterMenu)));
}

void App::file_menu() {
    const bool data = session_.last() != nullptr;
    Menu menu;
    menu.item(id::kNew, L"New\tCtrl+N");
    menu.item(id::kOpen, L"Open\u2026\tCtrl+O");
    menu.item(id::kSave, L"Save\tCtrl+S", data);
    menu.item(id::kSaveAs, L"Save as\u2026\tCtrl+Shift+S", data);
    menu.line();
    Menu csv;
    csv.item(id::kSaveCsv, L"Selection\u2026", data && dashboard_.selection().has_value());
    csv.item(id::kSaveCsvWindow, L"Visible window\u2026", data);
    csv.item(id::kSaveCsvAll, L"Whole log\u2026", data);
    csv.line();
    constexpr const wchar_t* names[] = {L"Every reading", L"10 s averages", L"1 min averages", L"10 min averages"};
    Menu rows;
    for (int i = 0; i < static_cast<int>(std::size(names)); ++i) {
        rows.item(id::kIntervalFirst + i, names[i], true, dashboard_.settings().csv_interval == i);
    }
    csv.submenu(rows, L"Rows");
    menu.submenu(csv, L"Export CSV");
    menu.item(id::kSaveImage, L"Export charts as PNG\u2026", data);
    menu.item(id::kCopyStats, L"Copy statistics", data);
    command(menu.show(window_, below(id::kFileMenu)));
}

// The right-click and keyboard way to do what dragging does.
void App::context_menu(const Target& target, POINT at) {
    const bool note = target.command == id::kNoteItem || target.command == id::kNoteRow;
    const bool section = target.command == id::kSectionTag || target.command == id::kSectionRow;
    if (note || section || target.command == id::kPlot) {
        constexpr int kEdit = 1, kDelete = 2, kSelect = 3, kCopy = 4, kWrite = 5, kMake = 6;
        const Annotations& written = dashboard_.annotations();
        auto place = static_cast<std::size_t>(std::max(target.metric, 0));
        std::optional<std::size_t> inside;
        double time = 0;
        Menu menu;
        if (target.command == id::kPlot) {
            if (!session_.last()) return;
            time = dashboard_.to_time(target.chart, target.rect.left);
            menu.item(kWrite, L"Add note here");
            const auto selection = dashboard_.selection();
            menu.item(kMake, L"Add section from selection", selection && written.free_part(*selection).has_value());
            inside = written.section_at(time);
            if (inside) {
                place = *inside;
                menu.line();
                menu.item(id::kNone, L"Section \u201C" + from_utf8(written.sections()[place].name) + L"\u201D", false);
            }
        }
        if (note) {
            menu.item(kEdit, L"Edit text");
            menu.item(kDelete, L"Delete");
        } else if (section || inside) {
            menu.item(kEdit, L"Edit name");
            menu.item(kDelete, L"Delete section");
            menu.item(kSelect, L"Select this section");
            menu.item(kCopy, L"Copy its statistics");
        }
        const int chosen = menu.show(window_, at);
        if (chosen == kWrite) {
            dashboard_.begin_note(target.chart, time, target.rect.top, session_);
        } else if (chosen == kMake) {
            dashboard_.activate(id::kAddSection, session_);
        } else if (chosen == kEdit) {
            note ? dashboard_.edit_note(place) : dashboard_.edit_section(place);
        } else if (chosen == kDelete) {
            note ? dashboard_.remove_note(place) : dashboard_.remove_section(place);
        } else if (chosen == kSelect) {
            dashboard_.select_section(place, session_);
        } else if (chosen == kCopy) {
            if (copy_to_clipboard(window_, dashboard_.section_statistics(place, session_))) {
                dashboard_.set_notice(L"Statistics copied to the clipboard.");
            }
        }
        refresh();
        sync_editor();
        return;
    }
    ChartLayout& charts = dashboard_.settings().charts;
    const auto metric = static_cast<Metric>(target.metric);
    constexpr int kToggle = 1;  // + chart
    constexpr int kNew = 50, kRemove = 51, kClose = 52, kMarks = 53;
    Menu menu;
    if (target.command == id::kChip) {
        menu.item(kMarks, L"Mark mean, min and max", true, dashboard_.marks(target.chart, target.metric));
        menu.item(kRemove, L"Remove from this chart");
        menu.item(kClose, L"Close this chart");
        menu.line();
    } else if (target.command != id::kChannel) {
        return;
    }
    for (std::size_t i = 0; i < charts.size(); ++i) {
        menu.item(kToggle + static_cast<int>(i), L"Show on chart " + std::to_wstring(i + 1), true,
                  charts.contains(i, metric));
    }
    menu.item(kNew, L"Show on a new chart", !charts.full());

    const int chosen = menu.show(window_, at);
    bool changed = false;
    if (chosen == kMarks) {
        dashboard_.toggle_marks(target.chart, target.metric);
    } else if (chosen == kRemove) {
        changed = charts.remove(static_cast<std::size_t>(target.chart), metric);
    } else if (chosen == kClose) {
        changed = charts.close(static_cast<std::size_t>(target.chart));
    } else if (chosen == kNew) {
        changed = charts.add_new(metric);
    } else if (chosen >= kToggle && chosen < kNew) {
        const auto chart = static_cast<std::size_t>(chosen - kToggle);
        changed = charts.contains(chart, metric) ? charts.remove(chart, metric) : charts.add(chart, metric);
    }
    if (changed) save_settings();
    refresh();
}

void App::update_cursor() {
    LPCWSTR name = IDC_ARROW;
    switch (dashboard_.pointer()) {
        case Pointer::Hand: name = IDC_HAND; break;
        case Pointer::Cross: name = IDC_CROSS; break;
        case Pointer::Move: name = IDC_SIZEALL; break;
        case Pointer::Resize: name = IDC_SIZEWE; break;
        case Pointer::Arrow: break;
    }
    SetCursor(LoadCursorW(nullptr, name));
}

void App::command(int command) {
    if (command == id::kNone) return;
    // A shortcut while typing: the text is taken first.
    finish_editor(true);
    if (dashboard_.activate(command, session_)) {
        save_settings();
        refresh();
        sync_editor();
        return;
    }
    switch (command) {
        case id::kConnect: toggle_connection(); break;
        case id::kClear:
        case id::kNew:
            // Clears this program's log only; the meter keeps its counters.
            if (confirm_discard()) new_document();
            break;
        case id::kOpen: open(); break;
        case id::kSave: save(false); break;
        case id::kSaveAs: save(true); break;
        case id::kPause: session_.set_paused(!session_.paused()); break;
        case id::kSaveCsv:
        case id::kSaveCsvWindow:
        case id::kSaveCsvAll: save_csv(command); break;
        case id::kSaveImage: save_image(); break;
        case id::kCopyStats:
            if (copy_to_clipboard(window_, dashboard_.statistics_text(session_))) {
                dashboard_.set_notice(L"Statistics copied to the clipboard.");
            } else {
                error(L"The clipboard is in use by another program.");
            }
            break;
        case id::kTheme:
            dashboard_.settings().dark = !dashboard_.settings().dark;
            options_.dark.reset();
            apply_theme();
            save_settings();
            break;
        case id::kStepAdd: step_menu(true); break;
        case id::kStepKind: step_menu(false); break;
        case id::kPresetMenu: preset_menu(); break;
        case id::kChartTimeMenu: chart_time_menu(); break;
        case id::kMeterMenu: meter_menu(); break;
        case id::kFileMenu: file_menu(); break;
        case id::kLayoutChanged: save_settings(); break;
        case id::kContextMenu: {
            const Target target = dashboard_.focused();
            context_menu(target, screen_point(target.rect.left + 20, target.rect.top + 20));
            break;
        }
        default:
            if (command >= id::kMeterFirst && command <= id::kMeterFirst + static_cast<int>(Command::UsbMinus) &&
                link_ == Link::Connected && !simulator_) {
                const auto packet = command_packet(static_cast<Command>(command - id::kMeterFirst));
                client_->send({packet.begin(), packet.end()});
                dashboard_.set_notice(L"Command sent to the meter.");
            }
    }
    refresh();
}

LRESULT App::on_message(UINT message, WPARAM wparam, LPARAM lparam) {
    const float x = to_dip(GET_X_LPARAM(lparam));
    const float y = to_dip(GET_Y_LPARAM(lparam));
    const auto repaint = [this] { InvalidateRect(window_, nullptr, FALSE); };
    switch (message) {
        case WM_PAINT: paint(); return 0;
        case WM_ERASEBKGND: return 1;
        case WM_COMMAND:
            // Keyboard shortcuts and test automation; a control's notices have a handle.
            if (!lparam) command(LOWORD(wparam));
            return 0;
        case WM_CLOSE:
            // Not from under an open dialog (the taskbar can still ask).
            if (IsWindowEnabled(window_) && confirm_discard()) DestroyWindow(window_);
            return 0;
        case WM_CTLCOLOREDIT: {
            const Theme& theme = dashboard_.theme();
            const auto context = reinterpret_cast<HDC>(wparam);
            SetTextColor(context, theme.text);
            SetBkColor(context, theme.surface);
            if (editor_brush_) DeleteObject(editor_brush_);
            editor_brush_ = CreateSolidBrush(theme.surface);
            return reinterpret_cast<LRESULT>(editor_brush_);
        }
        case kDropEditor:
            DestroyWindow(reinterpret_cast<HWND>(lparam));
            return 0;
        case WM_LBUTTONDBLCLK:
            SetFocus(window_);
            if (dashboard_.double_click(x, y, session_)) {
                refresh();
                sync_editor();
                return 0;
            }
            [[fallthrough]];
        case WM_LBUTTONDOWN: {
            SetFocus(window_);
            const int pressed = dashboard_.mouse_down(x, y, session_);
            if (dashboard_.dragging()) SetCapture(window_);
            update_cursor();
            repaint();
            command(pressed);
            return 0;
        }
        case WM_SYSCOMMAND:
            if (wparam == static_cast<WPARAM>(id::kTheme)) {
                command(id::kTheme);
                return 0;
            }
            break;
        case WM_LBUTTONUP: {
            // Before releasing the capture, which would cancel the drag.
            const int result = dashboard_.mouse_up(x, y);
            ReleaseCapture();
            refresh();  // a note or an edge may have been moved
            command(result);
            return 0;
        }
        case WM_RBUTTONDOWN:
            SetFocus(window_);
            dashboard_.right_down(x, y);
            if (dashboard_.dragging()) SetCapture(window_);
            return 0;
        case WM_RBUTTONUP: {
            const Target target = dashboard_.right_up(x, y);
            ReleaseCapture();
            repaint();
            if (target.command != id::kNone) context_menu(target, screen_point(x, y));
            return 0;
        }
        case WM_CAPTURECHANGED:
            dashboard_.cancel_drag();
            repaint();
            return 0;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0};
            TrackMouseEvent(&track);
            dashboard_.mouse_move(x, y, session_);
            update_cursor();
            repaint();
            return 0;
        }
        case WM_SETCURSOR:
            if (LOWORD(lparam) == HTCLIENT) {
                update_cursor();
                return TRUE;
            }
            break;
        case WM_MOUSELEAVE:
            dashboard_.mouse_leave();
            repaint();
            return 0;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            POINT p{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ScreenToClient(window_, &p);
            // The wheel scrolls in time; with Ctrl (or pinching a touchpad) it zooms.
            const bool horizontal = message == WM_MOUSEHWHEEL;
            const bool zooming = !horizontal && (GET_KEYSTATE_WPARAM(wparam) & MK_CONTROL);
            const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            const std::string layout = layout_key();
            dashboard_.mouse_wheel(to_dip(p.x), to_dip(p.y), horizontal ? -delta : delta, zooming, session_);
            // Zooming out of step gives a chart its own time base, and the wheel
            // over a filter value changes it: both are remembered.
            if (layout_key() != layout) save_settings();
            repaint();
            return 0;
        }
        case WM_KEYDOWN:
            if (!(GetKeyState(VK_CONTROL) & 0x8000)) {
                const bool was_dragging = dashboard_.dragging();
                const int pressed = dashboard_.key(static_cast<UINT>(wparam), (GetKeyState(VK_SHIFT) & 0x8000) != 0,
                                                   session_);
                if (was_dragging && !dashboard_.dragging()) ReleaseCapture();
                refresh();
                command(pressed);
                sync_editor();
            }
            return 0;
        case kBleEvent: {
            const std::unique_ptr<BleEvent> event(reinterpret_cast<BleEvent*>(lparam));
            on_ble(*event);
            return 0;
        }
        case WM_TIMER:
            if (wparam == kDemoTimer && simulator_) {
                if (const auto reading = parse_report(simulator_->next())) {
                    if (session_.add(*reading)) refresh();
                }
            } else if (wparam == kNoDataTimer) {
                KillTimer(window_, kNoDataTimer);
                silent_ = true;
                refresh();
            }
            return 0;
        case WM_SIZE:
            finish_editor(true);  // its place is no longer right
            if (target_) target_->Resize(D2D1::SizeU(LOWORD(lparam), HIWORD(lparam)));
            repaint();
            return 0;
        case WM_GETMINMAXINFO: {
            auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
            info->ptMinTrackSize = {px(1120), px(700)};
            return 0;
        }
        case WM_DPICHANGED: {
            dpi_ = HIWORD(wparam);
            if (target_) target_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
            const auto* r = reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(window_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_DESTROY:
            finish_editor(false);
            if (editor_font_) DeleteObject(editor_font_);
            if (editor_brush_) DeleteObject(editor_brush_);
            client_.reset();  // disconnects and joins the worker thread
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window_, message, wparam, lparam);
}

LRESULT CALLBACK App::proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        app = static_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
        app->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    return app ? app->on_message(message, wparam, lparam) : DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

int run_app(HINSTANCE instance, int show, const Options& options) {
    App app(options);
    if (!app.create(instance, show)) {
        MessageBoxW(nullptr, L"The window could not be created.", kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    ACCEL shortcuts[] = {
        {FCONTROL | FVIRTKEY, 'D', id::kConnect},
        {FCONTROL | FVIRTKEY, 'P', id::kPause},
        {FCONTROL | FVIRTKEY, 'N', id::kNew},
        {FCONTROL | FVIRTKEY, 'O', id::kOpen},
        {FCONTROL | FVIRTKEY, 'S', id::kSave},
        {FCONTROL | FSHIFT | FVIRTKEY, 'S', id::kSaveAs},
        {FCONTROL | FVIRTKEY, 'E', id::kFileMenu},
    };
    HACCEL accelerators = CreateAcceleratorTableW(shortcuts, static_cast<int>(std::size(shortcuts)));

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (TranslateAcceleratorW(app.window(), accelerators, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DestroyAcceleratorTable(accelerators);
    return static_cast<int>(msg.wParam);
}

}  // namespace um::ui
