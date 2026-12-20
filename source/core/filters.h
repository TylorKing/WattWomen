// Filters for the chart traces, one after another. The log, the statistics and
// the CSV stay raw. No Windows dependency.
//
// A filter works on one unbroken run of readings at a time: a gap in the log or
// a missing value starts it afresh, and a missing value stays missing.
#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "analysis.h"

namespace um {

// The numbers are those of the saved settings and files: add at the end only.
enum class Filter {
    Off,
    Average,        // moving average
    Exponential,    // exponential moving average
    SavitzkyGolay,  // local polynomial fit, centred
    Fir,            // windowed-sinc low-pass, centred
    Fft,            // low-pass on overlapping blocks
    Kalman,         // random walk plus noise
    Spikes,         // replaces readings far from the median of their neighbours
    Count,
};

// One step of a chain: a filter with its parameters. What value[i] means, by
// kind; a choice is stored as 0 or 1.
//   Spikes         window s; threshold in deviations (0 = plain median)
//   Average        window s; position (0 trailing, 1 centred)
//   Exponential    time constant s
//   SavitzkyGolay  window s; order (0 = 2, 1 = 4)
//   Fir            cut-off period s; transition width %; window (0 Hamming, 1 Blackman)
//   Fft            cut-off period s; roll-off width %
//   Kalman         mode (0 auto, 1 manual); responsiveness; step detection in deviations
struct FilterStep {
    static constexpr std::size_t kValues = 3;
    Filter kind = Filter::Average;
    bool on = true;
    std::array<double, kValues> value{};
    bool operator==(const FilterStep&) const = default;
};

struct ValueRange {
    double low = 0, high = 0, standard = 0;
    bool choice = false;  // whole numbers from low to high
};
std::size_t value_count(Filter kind);
ValueRange value_range(Filter kind, std::size_t index);
// A step with the standard values.
FilterStep make_step(Filter kind);

using FilterChain = std::vector<FilterStep>;  // applied from first to last
constexpr std::size_t kMaxSteps = 4;

// Brings the values into their ranges and drops what is no filter.
void sanitize(FilterChain& chain);
// "7:5:3;3!:20:0": the steps, each with its kind, ! if it is off, and its values.
std::string serialize(const FilterChain& chain);
std::optional<FilterChain> parse_chain(std::string_view text);
// The chain that does what the single filter of earlier versions did.
// `smoothing` was 0 to 3 for 5, 10, 30 and 60 s.
FilterChain legacy_chain(int filter, int smoothing);

struct KalmanTuning {
    double ratio = 100;  // how far the true value moves per second, in units of the noise variance
    double noise = 0;    // variance of the measurement noise
    double seconds = 0;  // moving average of about the same strength
};

// The maximum-likelihood settings for the newest readings, as they come out of
// the steps in `before`.
KalmanTuning tune_kalman(const History& history, Metric metric, const FilterChain& before = {});

// One value for each reading of `span`, after all steps that are on.
std::vector<double> filter_values(const History& history, Metric metric, Span span, const FilterChain& chain);

// How late the trace of a step is, in seconds; 0 for the centred filters.
// `tuning` matters only for the Kalman filter in auto mode.
double filter_lag(const FilterStep& step, const KalmanTuning& tuning = {});

// What the chain makes of a load step from 0 to 1 at reading `at`, one reading a
// second. `tunings` has the tuning of each step's Kalman filter in auto mode.
std::vector<double> step_response(const FilterChain& chain, const std::vector<KalmanTuning>& tunings,
                                  std::size_t readings, std::size_t at);

}  // namespace um
