// Atorch BLE meter protocol: packet parsing, stream reassembly and commands.
// Portable C++ with no Windows dependency, so it can be unit tested on its own.
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace um {

constexpr std::size_t kReportLength = 36;
constexpr std::size_t kReplyLength = 8;
constexpr std::size_t kCommandLength = 10;

enum class DeviceType : std::uint8_t { AC = 0x01, DC = 0x02, USB = 0x03 };

// Every measurement that is shown in the table, the graph and the CSV.
enum class Metric : std::size_t {
    Voltage,      // V
    Current,      // A
    Power,        // W
    Energy,       // Wh
    Capacity,     // mAh
    Resistance,   // ohm
    Temperature,  // degrees Celsius
    UsbMinus,     // V on D-
    UsbPlus,      // V on D+
    Count
};
constexpr std::size_t kMetricCount = static_cast<std::size_t>(Metric::Count);

struct Duration {
    std::uint32_t hours = 0;
    std::uint8_t minutes = 0;
    std::uint8_t seconds = 0;
};

// One decoded report packet. A measurement the meter does not provide is NaN.
struct Reading {
    DeviceType type = DeviceType::USB;
    std::array<double, kMetricCount> values{};
    Duration duration;
    double frequency = 0;     // Hz, AC meters only (NaN otherwise)
    double power_factor = 0;  // AC meters only (NaN otherwise)
    bool checksum_ok = false;
    std::chrono::system_clock::time_point time;

    double value(Metric m) const { return values[static_cast<std::size_t>(m)]; }
};

enum class ParseError { None, BadHeader, BadLength, NotAReport, UnknownDevice };

// Decodes one complete report packet.
std::optional<Reading> parse_report(std::span<const std::uint8_t> data, ParseError* error = nullptr);

// (sum of bytes from the message type up to the last byte) XOR 0x44.
std::uint8_t checksum(std::span<const std::uint8_t> frame);

const char* device_type_name(DeviceType type);

enum class Command {
    ResetEnergy,
    ResetCapacity,
    ResetRuntime,
    ResetAll,
    Plus,
    Minus,
    Setup,
    Enter,
    UsbPlus,
    UsbMinus
};

std::array<std::uint8_t, kCommandLength> command_packet(Command command);

// Tells damaged reports from good ones. Not every meter is known to follow the
// checksum rule, so a wrong checksum only counts against a meter that has
// already sent a right one.
class ReportGate {
public:
    bool accept(const Reading& r) {
        proven_ = proven_ || r.checksum_ok;
        return r.checksum_ok || !proven_;
    }
    void reset() { proven_ = false; }  // for a new connection

private:
    bool proven_ = false;
};

// Turns the BLE notification stream back into frames. A meter normally sends one
// packet per notification, but with a small MTU a packet arrives in pieces.
class FrameAssembler {
public:
    // Feeds received bytes and returns every report packet that is now complete.
    std::vector<std::vector<std::uint8_t>> push(std::span<const std::uint8_t> bytes);
    void clear() { buffer_.clear(); }
    std::size_t pending() const { return buffer_.size(); }

private:
    std::vector<std::uint8_t> buffer_;
};

}  // namespace um
