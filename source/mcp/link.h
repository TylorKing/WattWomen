// Where the MCP server's packets come from: Bluetooth, or the simulator.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace um::mcp {

struct Device {
    std::string name;     // UTF-8, as advertised: any nearby device can choose it
    std::string address;  // "AA:BB:CC:DD:EE:FF"
    std::uint64_t id = 0;
    bool random_address = false;
    int rssi = 0;  // dBm, 0 if unknown
};

// Both are called on background threads.
struct Sink {
    std::function<void(const std::vector<std::uint8_t>&)> data;
    std::function<void(std::string error)> lost;  // the link broke by itself
};

class Link {
public:
    virtual ~Link() = default;
    // Meters seen within `seconds`. Throws std::runtime_error if it cannot look.
    virtual std::vector<Device> scan(double seconds) = 0;
    virtual void open(const Device& device, Sink sink) = 0;  // returns at once
    virtual void close() = 0;
};

std::unique_ptr<Link> make_ble_link();
std::unique_ptr<Link> make_demo_link();

}  // namespace um::mcp
