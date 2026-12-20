// Synthetic meter used by demo mode and the tests. It produces raw report
// packets so that demo data runs through the same decoder as real data.
#pragma once

#include <array>
#include <cstdint>

#include "protocol.h"

namespace um {

class Simulator {
public:
    explicit Simulator(DeviceType type) : type_(type) {}

    // The packet for the next one-second step.
    std::array<std::uint8_t, kReportLength> next();

private:
    DeviceType type_;
    std::uint32_t seconds_ = 0;
    double capacity_mah_ = 0;
    double energy_wh_ = 0;
};

}  // namespace um
