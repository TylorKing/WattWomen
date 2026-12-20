#include <chrono>
#include <condition_variable>
#include <format>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>

#include "../ble/ble.h"
#include "../core/simulator.h"
#include "../ui/format.h"
#include "link.h"

namespace um::mcp {
namespace {

std::string address_text(std::uint64_t address) {
    std::string text;
    for (int shift = 40; shift >= 0; shift -= 8) {
        if (!text.empty()) text += ':';
        text += std::format("{:02X}", (address >> shift) & 0xFF);
    }
    return text;
}

class BleLink : public Link {
public:
    BleLink()
        : client_({.connected = [] {},
                   .data =
                       [this](std::vector<std::uint8_t> bytes) {
                           if (const Sink s = sink(); s.data) s.data(bytes);
                       },
                   // Without an error it is the answer to close().
                   .disconnected =
                       [this](std::wstring error) {
                           if (error.empty()) return;
                           if (const Sink s = sink(); s.lost) s.lost(ui::to_utf8(error));
                       }}) {}

    std::vector<Device> scan(double seconds) override {
        std::mutex mutex;
        std::map<std::uint64_t, ble::Advertisement> seen;
        std::wstring problem;
        {
            ble::Scanner scanner(
                [&](const ble::Advertisement& a) {
                    std::scoped_lock lock(mutex);
                    auto& known = seen[a.address];
                    // Name and service list often arrive in separate packets.
                    const std::wstring name = a.name.empty() ? known.name : a.name;
                    const bool service = known.has_meter_service || a.has_meter_service;
                    known = a;
                    known.name = name;
                    known.has_meter_service = service;
                },
                [&](std::wstring error) {
                    std::scoped_lock lock(mutex);
                    problem = std::move(error);
                });
            std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
        }  // no handler runs after this
        std::vector<Device> devices;
        for (const auto& [address, a] : seen) {
            if (!ble::looks_like_meter(a)) continue;
            devices.push_back({ui::to_utf8(a.name), address_text(address), address, a.random_address, a.rssi});
        }
        if (devices.empty() && !problem.empty()) throw std::runtime_error(ui::to_utf8(problem));
        return devices;
    }

    void open(const Device& device, Sink sink) override {
        {
            std::scoped_lock lock(mutex_);
            sink_ = std::move(sink);
        }
        client_.connect(device.id, device.random_address);
    }

    void close() override { client_.disconnect(); }

private:
    Sink sink() {
        std::scoped_lock lock(mutex_);
        return sink_;
    }

    std::mutex mutex_;
    Sink sink_;
    ble::Client client_;  // last, so that its threads stop first
};

// One simulated USB meter, a packet a second.
class DemoLink : public Link {
public:
    ~DemoLink() override { close(); }

    std::vector<Device> scan(double) override { return {{"Demo meter", "00:00:00:00:00:00", 0, false, 0}}; }

    void open(const Device&, Sink sink) override {
        close();
        stop_ = false;
        thread_ = std::thread([this, sink = std::move(sink)] {
            Simulator simulator(DeviceType::USB);
            std::unique_lock lock(mutex_);
            do {
                const auto packet = simulator.next();
                lock.unlock();
                sink.data({packet.begin(), packet.end()});
                lock.lock();
            } while (!wake_.wait_for(lock, std::chrono::seconds(1), [this] { return stop_; }));
        });
    }

    void close() override {
        {
            std::scoped_lock lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

private:
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    std::thread thread_;
};

}  // namespace

std::unique_ptr<Link> make_ble_link() { return std::make_unique<BleLink>(); }
std::unique_ptr<Link> make_demo_link() { return std::make_unique<DemoLink>(); }

}  // namespace um::mcp
