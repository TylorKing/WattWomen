// Calculations over a recorded history: ranges, statistics, charge and energy,
// averaging and CSV export. No Windows dependency.
#pragma once

#include <deque>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include "protocol.h"

namespace um {

using History = std::deque<Reading>;  // oldest first

// A pause or disconnection longer than this is a gap: nothing is drawn or
// integrated across it.
constexpr double kGapSeconds = 5.0;

// Times are seconds since the epoch. Both ends are included.
struct Range {
    double from = -std::numeric_limits<double>::infinity();
    double to = std::numeric_limits<double>::infinity();
};

double seconds_of(const Reading& r);

// Indices [first, last) of the readings inside the range.
struct Span {
    std::size_t first = 0;
    std::size_t last = 0;
    std::size_t size() const { return last - first; }
};
Span select(const History& history, Range range);

struct Summary {
    std::size_t count = 0;
    double min = 0;
    double max = 0;
    double mean = 0;
    double deviation = 0;  // standard deviation
};
// Readings where the metric is not available are ignored.
Summary summarize(const History& history, Metric metric, Range range);

struct Totals {
    std::size_t samples = 0;
    double seconds = 0;     // time covered, gaps excluded
    double charge_mah = 0;  // current integrated over that time
    double energy_wh = 0;   // power integrated over that time
};
Totals integrate(const History& history, Range range);

// For each reading of `span`: the mean of the readings in the `window` seconds
// ending at it. A window of 0 returns the values unchanged.
std::vector<double> moving_average(const History& history, Metric metric, Span span, double window);

struct CsvOptions {
    Range range;
    double interval = 0;  // seconds; 0 writes every reading, otherwise averages
};
std::string to_csv(const History& history, const CsvOptions& options = {});

// Text from the user or a file as one cell of a tab-separated table: on one
// line, and not taken for a formula when pasted into a spreadsheet.
std::string table_cell(std::string_view text);

// "001:49:30"
std::string format_duration(const Duration& d);

// Where a window `span` seconds long has to start so that it and `lead` lie one
// inside the other, moving from `from` as little as possible. This is how charts
// with different time bases stay in step.
double nested_from(const Range& lead, double from, double span);

}  // namespace um
