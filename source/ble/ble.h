// Bluetooth LE access to a meter through the Windows Runtime APIs.
// All callbacks arrive on background threads; the UI has to marshal them.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace um::ble {

struct Advertisement {
    std::uint64_t address = 0;
    bool random_address = false;
    std::wstring name;               // may be empty
    bool has_meter_service = false;  // advertises service 0xFFE0
    int rssi = 0;                    // dBm, 0 if unknown
    bool connected = false;          // already connected to this PC, so not advertising
};

// Atorch meters offer service FFE0 and are named like "UD18-BLE" or "B50_SPP"
// (the "SPP" names are used over Bluetooth LE too).
inline bool looks_like_meter(const Advertisement& a) {
    if (a.has_meter_service) return true;
    for (const wchar_t* suffix : {L"-BLE", L"_BLE", L"-SPP", L"_SPP"}) {
        if (a.name.ends_with(suffix)) return true;
    }
    return false;
}

// Reports nearby Bluetooth LE devices, and those another program on this PC is
// already connected to (they stop advertising).
class Scanner {
public:
    using FoundHandler = std::function<void(const Advertisement&)>;
    // Called if scanning stops because of a problem (radio off, no adapter...).
    using FailedHandler = std::function<void(std::wstring)>;

    Scanner(FoundHandler found, FailedHandler failed);
    ~Scanner();
    Scanner(const Scanner&) = delete;
    Scanner& operator=(const Scanner&) = delete;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

struct ClientEvents {
    std::function<void()> connected;  // notifications are running
    std::function<void(std::vector<std::uint8_t>)> data;
    // The link is gone. `error` is empty after a normal disconnect.
    std::function<void(std::wstring error)> disconnected;
};

// One connection to one meter. All methods return immediately.
class Client {
public:
    explicit Client(ClientEvents events);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    void connect(std::uint64_t address, bool random_address);
    // Also cancels a connection attempt. `disconnected` is raised when done.
    void disconnect();
    void send(std::vector<std::uint8_t> packet);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace um::ble
