#include "charts.h"

#include <algorithm>

namespace um {

ChartLayout ChartLayout::standard() {
    ChartLayout layout;
    layout.charts_ = {{Metric::Voltage, Metric::Current}, {Metric::Power}};
    layout.times_.resize(layout.charts_.size());
    layout.filters_.resize(layout.charts_.size());
    return layout;
}

bool ChartLayout::contains(std::size_t chart, Metric metric) const {
    return chart < charts_.size() && std::find(charts_[chart].begin(), charts_[chart].end(), metric) != charts_[chart].end();
}

bool ChartLayout::add(std::size_t chart, Metric metric) {
    if (chart >= charts_.size() || contains(chart, metric)) return false;
    charts_[chart].push_back(metric);
    return true;
}

bool ChartLayout::add_new(Metric metric) {
    if (full()) return false;
    charts_.push_back({metric});
    times_.emplace_back();
    filters_.emplace_back();
    return true;
}

bool ChartLayout::remove(std::size_t chart, Metric metric) {
    if (!contains(chart, metric)) return false;
    std::erase(charts_[chart], metric);
    if (charts_[chart].empty()) close(chart);
    return true;
}

bool ChartLayout::close(std::size_t chart) {
    if (chart >= charts_.size()) return false;
    charts_.erase(charts_.begin() + static_cast<std::ptrdiff_t>(chart));
    times_.erase(times_.begin() + static_cast<std::ptrdiff_t>(chart));
    filters_.erase(filters_.begin() + static_cast<std::ptrdiff_t>(chart));
    return true;
}

bool ChartLayout::move(std::size_t from, Metric metric, std::size_t to) {
    if (!contains(from, metric) || to > charts_.size() || from == to) return false;
    if (to == charts_.size()) {
        if (charts_[from].size() == 1) {
            // Alone on its chart: the chart itself goes to the end.
            if (from + 1 == charts_.size()) return false;
            const TimeView time = times_[from];
            const std::optional<FilterChain> filters = filters_[from];
            close(from);
            add_new(metric);
            times_.back() = time;
            filters_.back() = filters;
            return true;
        }
        if (!add_new(metric)) return false;
    } else {
        add(to, metric);
    }
    // Appending never shifts `from`, so it still names the source chart.
    remove(from, metric);
    return true;
}

std::string ChartLayout::serialize() const {
    std::string text;
    for (std::size_t c = 0; c < charts_.size(); ++c) {
        if (c) text += ';';
        for (std::size_t i = 0; i < charts_[c].size(); ++i) {
            if (i) text += ',';
            text += std::to_string(static_cast<int>(charts_[c][i]));
        }
        if (times_[c].own()) text += '@' + std::to_string(times_[c].choice);
    }
    return text;
}

std::optional<ChartLayout> ChartLayout::parse(std::string_view text) {
    ChartLayout layout;
    if (text.empty()) return layout;
    Chart chart;
    int number = -1;
    TimeView time;
    for (std::size_t i = 0; i <= text.size(); ++i) {
        const char c = i < text.size() ? text[i] : ';';
        if (c == '@') {
            // One digit, then the end of the chart.
            if (i + 1 >= text.size() || text[i + 1] < '0' || text[i + 1] >= '0' + kTimeChoices) return std::nullopt;
            if (i + 2 < text.size() && text[i + 2] != ';') return std::nullopt;
            time.choice = text[++i] - '0';
        } else if (c >= '0' && c <= '9') {
            number = (number < 0 ? 0 : number * 10) + (c - '0');
            if (number >= static_cast<int>(kMetricCount)) return std::nullopt;
        } else if (c == ',' || c == ';') {
            const auto metric = static_cast<Metric>(number);
            if (number < 0 || std::find(chart.begin(), chart.end(), metric) != chart.end()) return std::nullopt;
            chart.push_back(metric);
            number = -1;
            if (c == ';') {
                if (layout.full()) return std::nullopt;
                layout.charts_.push_back(std::move(chart));
                layout.times_.push_back(time);
                layout.filters_.emplace_back();
                chart.clear();
                time = {};
            }
        } else {
            return std::nullopt;
        }
    }
    return layout;
}

std::string ChartLayout::serialize_filters() const {
    std::string text;
    for (std::size_t c = 0; c < charts_.size(); ++c) {
        if (c) text += '|';
        text += filters_[c] ? um::serialize(*filters_[c]) : "-";
    }
    return text;
}

bool ChartLayout::parse_filters(std::string_view text) {
    std::vector<std::optional<FilterChain>> parsed;
    while (parsed.size() < charts_.size()) {
        const std::size_t bar = text.find('|');
        const std::string_view part = text.substr(0, bar);
        if (part == "-") {
            parsed.emplace_back();
        } else {
            std::optional<FilterChain> chain = parse_chain(part);
            if (!chain) return false;
            parsed.push_back(std::move(chain));
        }
        if (bar == std::string_view::npos) break;
        text.remove_prefix(bar + 1);
        if (parsed.size() == charts_.size()) return false;  // more charts than these
    }
    if (parsed.size() != charts_.size()) return false;
    filters_ = std::move(parsed);
    return true;
}

}  // namespace um
