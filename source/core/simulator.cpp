#include "simulator.h"

#include <cmath>

namespace um {
namespace {

void put(std::array<std::uint8_t, kReportLength>& p, std::size_t offset, std::size_t length, double value) {
    auto v = static_cast<std::uint32_t>(std::llround(value));
    for (std::size_t i = length; i-- > 0;) {
        p[offset + i] = static_cast<std::uint8_t>(v & 0xFF);
        v >>= 8;
    }
}

}  // namespace

std::array<std::uint8_t, kReportLength> Simulator::next() {
    const double t = seconds_;
    const bool ac = type_ == DeviceType::AC;
    const double volts = ac ? 230.0 + 2.0 * std::sin(t / 17.0)
                            : (type_ == DeviceType::DC ? 12.4 - t / 4000.0 : 5.08 + 0.06 * std::sin(t / 9.0));
    const double amps = 1.15 + 0.55 * std::sin(t / 23.0) + 0.08 * std::sin(t / 3.0);
    capacity_mah_ += amps * 1000.0 / 3600.0;
    energy_wh_ += volts * amps / 3600.0;
    const double temperature = 24.0 + 6.0 * (1.0 - std::exp(-t / 120.0));

    std::array<std::uint8_t, kReportLength> p{};
    p[0] = 0xFF;
    p[1] = 0x55;
    p[2] = 0x01;
    p[3] = static_cast<std::uint8_t>(type_);

    std::size_t duration_offset = 26;
    switch (type_) {
        case DeviceType::USB:
            put(p, 4, 3, volts * 100);
            put(p, 7, 3, amps * 100);
            put(p, 10, 3, capacity_mah_);
            put(p, 13, 4, energy_wh_ * 100);
            put(p, 17, 2, 60);   // D-
            put(p, 19, 2, 270);  // D+
            put(p, 21, 2, temperature);
            duration_offset = 23;
            break;
        case DeviceType::DC:
            put(p, 4, 3, volts * 10);
            put(p, 7, 3, amps * 1000);
            put(p, 10, 3, capacity_mah_ / 10);
            put(p, 24, 2, temperature);
            break;
        case DeviceType::AC:
            put(p, 4, 3, volts * 10);
            put(p, 7, 3, amps * 1000);
            put(p, 10, 3, volts * amps * 0.95 * 10);
            put(p, 13, 4, energy_wh_ * 100);
            put(p, 20, 2, 500);  // 50.0 Hz
            put(p, 22, 2, 950);  // power factor 0.95
            put(p, 24, 2, temperature);
            break;
    }
    put(p, duration_offset, 2, seconds_ / 3600);
    put(p, duration_offset + 2, 1, seconds_ / 60 % 60);
    put(p, duration_offset + 3, 1, seconds_ % 60);
    p.back() = checksum(p);
    ++seconds_;
    return p;
}

}  // namespace um
