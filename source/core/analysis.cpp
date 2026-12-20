#include "analysis.h"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <format>

namespace um {
namespace {

std::string format_time(double seconds) {
    const auto t = static_cast<std::time_t>(std::floor(seconds));
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", local.tm_year + 1900, local.tm_mon + 1,
                       local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
}

// Shortest form; averages are rounded so that they stay readable.
std::string number(double v) {
    return std::isnan(v) ? std::string() : std::format("{}", std::round(v * 10000.0) / 10000.0);
}

// One CSV line: a single reading or the average of several.
struct Row {
    double time = 0;
    std::size_t samples = 0;
    std::array<double, kMetricCount + 2> sum{};  // metrics, frequency, power factor
    std::array<std::size_t, kMetricCount + 2> count{};
    Duration duration;

    void add(const Reading& r) {
        if (!samples) time = seconds_of(r);
        ++samples;
        duration = r.duration;
        for (std::size_t i = 0; i < kMetricCount + 2; ++i) {
            const double v = i < kMetricCount ? r.values[i] : (i == kMetricCount ? r.frequency : r.power_factor);
            if (std::isnan(v)) continue;
            sum[i] += v;
            ++count[i];
        }
    }
    double value(std::size_t i) const {
        return count[i] ? sum[i] / static_cast<double>(count[i]) : std::numeric_limits<double>::quiet_NaN();
    }
};

}  // namespace

double seconds_of(const Reading& r) {
    return std::chrono::duration<double>(r.time.time_since_epoch()).count();
}

Span select(const History& history, Range range) {
    const auto first = std::lower_bound(history.begin(), history.end(), range.from,
                                        [](const Reading& r, double t) { return seconds_of(r) < t; });
    const auto last = std::upper_bound(first, history.end(), range.to,
                                       [](double t, const Reading& r) { return t < seconds_of(r); });
    return {static_cast<std::size_t>(first - history.begin()), static_cast<std::size_t>(last - history.begin())};
}

Summary summarize(const History& history, Metric metric, Range range) {
    Summary s;
    double squares = 0;  // Welford's running sum of squared differences
    const Span span = select(history, range);
    for (std::size_t i = span.first; i < span.last; ++i) {
        const double v = history[i].value(metric);
        if (std::isnan(v)) continue;
        s.min = s.count ? std::min(s.min, v) : v;
        s.max = s.count ? std::max(s.max, v) : v;
        ++s.count;
        const double before = v - s.mean;
        s.mean += before / static_cast<double>(s.count);
        squares += before * (v - s.mean);
    }
    if (s.count) s.deviation = std::sqrt(squares / static_cast<double>(s.count));
    return s;
}

Totals integrate(const History& history, Range range) {
    Totals t;
    const Span span = select(history, range);
    t.samples = span.size();
    for (std::size_t i = span.first + 1; i < span.last; ++i) {
        const Reading& a = history[i - 1];
        const Reading& b = history[i];
        const double dt = seconds_of(b) - seconds_of(a);
        if (dt <= 0 || dt > kGapSeconds) continue;
        t.seconds += dt;
        const double amps = (a.value(Metric::Current) + b.value(Metric::Current)) / 2;
        const double watts = (a.value(Metric::Power) + b.value(Metric::Power)) / 2;
        if (!std::isnan(amps)) t.charge_mah += amps * dt / 3.6;
        if (!std::isnan(watts)) t.energy_wh += watts * dt / 3600.0;
    }
    return t;
}

std::vector<double> moving_average(const History& history, Metric metric, Span span, double window) {
    std::vector<double> out;
    out.reserve(span.size());
    if (window <= 0) {
        for (std::size_t i = span.first; i < span.last; ++i) out.push_back(history[i].value(metric));
        return out;
    }
    double sum = 0;
    std::size_t count = 0;
    const auto change = [&](std::size_t i, int sign) {
        const double v = history[i].value(metric);
        if (std::isnan(v)) return;
        sum += sign * v;
        count += static_cast<std::size_t>(sign);
    };
    // Start early enough that the first results are complete averages too.
    std::size_t tail = span.first;
    if (span.first < span.last) {
        const double start = seconds_of(history[span.first]) - window;
        while (tail > 0 && seconds_of(history[tail - 1]) > start) --tail;
    }
    for (std::size_t i = tail; i < span.first; ++i) change(i, 1);
    for (std::size_t i = span.first; i < span.last; ++i) {
        change(i, 1);
        while (tail < i && seconds_of(history[tail]) <= seconds_of(history[i]) - window) change(tail++, -1);
        out.push_back(count ? sum / static_cast<double>(count) : std::numeric_limits<double>::quiet_NaN());
    }
    return out;
}

std::string to_csv(const History& history, const CsvOptions& options) {
    const Span span = select(history, options.range);
    bool ac = false, dc = false, usb = false;
    for (std::size_t i = span.first; i < span.last; ++i) {
        ac |= history[i].type == DeviceType::AC;
        dc |= history[i].type == DeviceType::DC;
        usb |= history[i].type == DeviceType::USB;
    }

    // Columns depend on what the meter can measure, never on the values, so a
    // reading of zero does not make a column disappear.
    struct Column {
        const char* name;
        bool present;
        std::size_t index;
    };
    const auto metric = [](Metric m) { return static_cast<std::size_t>(m); };
    const Column columns[] = {
        {"voltage", true, metric(Metric::Voltage)},
        {"current", true, metric(Metric::Current)},
        {"power", true, metric(Metric::Power)},
        {"resistance", true, metric(Metric::Resistance)},
        {"capacity", usb || dc, metric(Metric::Capacity)},
        {"energy", usb || ac, metric(Metric::Energy)},
        {"data1", usb, metric(Metric::UsbMinus)},
        {"data2", usb, metric(Metric::UsbPlus)},
        {"frequency", ac, kMetricCount},
        {"power_factor", ac, kMetricCount + 1},
        {"temp", true, metric(Metric::Temperature)},
    };
    const bool averaged = options.interval > 0;

    std::string csv = "time,elapsed_s";
    for (const Column& c : columns) {
        if (c.present) csv += std::string(",") + c.name;
    }
    csv += averaged ? ",duration,samples\r\n" : ",duration\r\n";

    const double start = span.size() ? seconds_of(history[span.first]) : 0;
    const auto write = [&](const Row& row) {
        csv += format_time(row.time) + ',' + number(row.time - start);
        for (const Column& c : columns) {
            if (c.present) csv += ',' + number(row.value(c.index));
        }
        csv += ',' + format_duration(row.duration);
        if (averaged) csv += std::format(",{}", row.samples);
        csv += "\r\n";
    };

    Row row;
    double bin = 0;
    for (std::size_t i = span.first; i < span.last; ++i) {
        const double this_bin = averaged ? std::floor((seconds_of(history[i]) - start) / options.interval) : 0;
        if (row.samples && (!averaged || this_bin != bin)) {
            write(row);
            row = {};
        }
        bin = this_bin;
        row.add(history[i]);
    }
    if (row.samples) write(row);
    return csv;
}

std::string table_cell(std::string_view text) {
    std::string cell;
    for (const char c : text) cell += static_cast<unsigned char>(c) < 32 ? ' ' : c;
    const std::size_t first = cell.find_first_not_of(' ');
    if (first != std::string::npos && std::string_view("=+-@").find(cell[first]) != std::string_view::npos) {
        cell.insert(0, 1, '\'');
    }
    return cell;
}

std::string format_duration(const Duration& d) {
    return std::format("{:03}:{:02}:{:02}", d.hours, d.minutes, d.seconds);
}

double nested_from(const Range& lead, double from, double span) {
    // A window that starts with the lead, and one that ends with it.
    const double start = lead.from, end = lead.to - span;
    return std::clamp(from, std::min(start, end), std::max(start, end));
}

}  // namespace um
