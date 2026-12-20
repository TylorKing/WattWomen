#include "protocol.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace um {
namespace {

constexpr std::uint8_t kHeader1 = 0xFF;
constexpr std::uint8_t kHeader2 = 0x55;
constexpr std::uint8_t kMsgReport = 0x01;
constexpr std::uint8_t kMsgReply = 0x02;
constexpr std::uint8_t kMsgCommand = 0x11;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Big-endian unsigned integer of `length` bytes.
std::uint32_t be(std::span<const std::uint8_t> d, std::size_t offset, std::size_t length) {
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < length; ++i) v = (v << 8) | d[offset + i];
    return v;
}

double round2(double v) { return std::round(v * 100.0) / 100.0; }

bool report_header_at(const std::vector<std::uint8_t>& b, std::size_t i) {
    return i + 3 < b.size() && b[i] == kHeader1 && b[i + 1] == kHeader2 && b[i + 2] == kMsgReport &&
           b[i + 3] >= 0x01 && b[i + 3] <= 0x03;
}

}  // namespace

std::uint8_t checksum(std::span<const std::uint8_t> frame) {
    unsigned sum = 0;
    for (std::size_t i = 2; i + 1 < frame.size(); ++i) sum += frame[i];
    return static_cast<std::uint8_t>((sum & 0xFF) ^ 0x44);
}

std::optional<Reading> parse_report(std::span<const std::uint8_t> d, ParseError* error) {
    const auto fail = [error](ParseError e) -> std::optional<Reading> {
        if (error) *error = e;
        return std::nullopt;
    };
    if (d.size() < 2 || d[0] != kHeader1 || d[1] != kHeader2) return fail(ParseError::BadHeader);
    if (d.size() != kReportLength) return fail(ParseError::BadLength);
    if (d[2] != kMsgReport) return fail(ParseError::NotAReport);
    if (d[3] < 0x01 || d[3] > 0x03) return fail(ParseError::UnknownDevice);

    Reading r;
    r.type = static_cast<DeviceType>(d[3]);
    r.values.fill(kNaN);
    r.frequency = kNaN;
    r.power_factor = kNaN;

    const auto set = [&r](Metric m, double v) { r.values[static_cast<std::size_t>(m)] = v; };

    std::size_t duration_offset = 0;
    switch (r.type) {
        case DeviceType::USB:
            set(Metric::Voltage, be(d, 4, 3) / 100.0);
            set(Metric::Current, be(d, 7, 3) / 100.0);
            set(Metric::Capacity, be(d, 10, 3));
            set(Metric::Energy, be(d, 13, 4) / 100.0);
            set(Metric::UsbMinus, be(d, 17, 2) / 100.0);
            set(Metric::UsbPlus, be(d, 19, 2) / 100.0);
            set(Metric::Temperature, be(d, 21, 2));
            duration_offset = 23;
            break;
        case DeviceType::DC:
            // Layout verified by the original project on a DL24 electronic load:
            // capacity has 10 mAh resolution and there is no energy counter.
            set(Metric::Voltage, be(d, 4, 3) / 10.0);
            set(Metric::Current, be(d, 7, 3) / 1000.0);
            set(Metric::Capacity, be(d, 10, 3) * 10.0);
            set(Metric::Temperature, be(d, 24, 2));
            duration_offset = 26;
            break;
        case DeviceType::AC:
            // From the NiceLabs protocol description; not tested on hardware.
            set(Metric::Voltage, be(d, 4, 3) / 10.0);
            set(Metric::Current, be(d, 7, 3) / 1000.0);
            set(Metric::Power, be(d, 10, 3) / 10.0);
            set(Metric::Energy, be(d, 13, 4) / 100.0);
            r.frequency = be(d, 20, 2) / 10.0;
            r.power_factor = be(d, 22, 2) / 1000.0;
            set(Metric::Temperature, be(d, 24, 2));
            duration_offset = 26;
            break;
    }

    r.duration.hours = be(d, duration_offset, 2);
    r.duration.minutes = d[duration_offset + 2];
    r.duration.seconds = d[duration_offset + 3];

    const double volts = r.value(Metric::Voltage);
    const double amps = r.value(Metric::Current);
    if (r.type != DeviceType::AC) set(Metric::Power, round2(volts * amps));
    if (amps > 0) set(Metric::Resistance, round2(volts / amps));

    // The documented sum starts at the message type. A B50 meter starts it at the
    // device type instead, so both forms are accepted.
    r.checksum_ok = d[kReportLength - 1] == checksum(d) || d[kReportLength - 1] == checksum(d.subspan(1));
    r.time = std::chrono::system_clock::now();
    if (error) *error = ParseError::None;
    return r;
}

const char* device_type_name(DeviceType type) {
    switch (type) {
        case DeviceType::AC: return "AC meter";
        case DeviceType::DC: return "DC meter";
        case DeviceType::USB: return "USB meter";
    }
    return "Unknown meter";
}

std::array<std::uint8_t, kCommandLength> command_packet(Command command) {
    std::uint8_t device = 0x01;
    std::uint8_t code = 0;
    switch (command) {
        case Command::ResetEnergy: code = 0x01; break;
        case Command::ResetCapacity: code = 0x02; break;
        case Command::ResetRuntime: code = 0x03; break;
        case Command::ResetAll: code = 0x05; break;
        case Command::Plus: code = 0x11; break;
        case Command::Minus: code = 0x12; break;
        case Command::Setup: code = 0x31; break;
        case Command::Enter: code = 0x32; break;
        case Command::UsbPlus: device = 0x03; code = 0x33; break;
        case Command::UsbMinus: device = 0x03; code = 0x34; break;
    }
    std::array<std::uint8_t, kCommandLength> p{kHeader1, kHeader2, kMsgCommand, device, code, 0, 0, 0, 0, 0};
    p.back() = checksum(p);
    return p;
}

std::vector<std::vector<std::uint8_t>> FrameAssembler::push(std::span<const std::uint8_t> bytes) {
    std::vector<std::vector<std::uint8_t>> reports;
    buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());

    const auto drop = [this](std::size_t n) {
        buffer_.erase(buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(n));
    };

    for (;;) {
        // Resynchronise on the next FF 55 header.
        std::size_t start = 0;
        while (start < buffer_.size() &&
               !(buffer_[start] == kHeader1 && (start + 1 == buffer_.size() || buffer_[start + 1] == kHeader2))) {
            ++start;
        }
        drop(start);
        if (buffer_.size() < 3) break;

        const std::uint8_t type = buffer_[2];
        if (type == kMsgReport) {
            // A second report header inside the first one means a piece was lost.
            std::size_t next = 1;
            const std::size_t limit = std::min(buffer_.size(), kReportLength);
            while (next < limit && !report_header_at(buffer_, next)) ++next;
            if (next < limit) {
                drop(next);
                continue;
            }
            if (buffer_.size() < kReportLength) break;
            reports.emplace_back(buffer_.begin(), buffer_.begin() + kReportLength);
            drop(kReportLength);
        } else if (type == kMsgReply || type == kMsgCommand) {
            // Not used by the app: skip, but never past the start of the next frame.
            const std::size_t length = type == kMsgReply ? kReplyLength : kCommandLength;
            std::size_t next = 2;
            while (next < buffer_.size() && next < length && buffer_[next] != kHeader1) ++next;
            if (next == buffer_.size() && next < length) break;
            drop(next);
        } else {
            drop(2);
        }
    }
    return reports;
}

}  // namespace um
