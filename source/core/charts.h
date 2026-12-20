// Which channels are drawn in which chart. A chart holds any number of channels,
// and a channel can be on several charts. No Windows dependency.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "filters.h"
#include "protocol.h"

namespace um {

// The time one chart shows, if it does not follow the window.
struct TimeView {
    int choice = -1;   // the chosen time base; -1 follows the window
    double span = 0;   // seconds shown (zooming changes it); 0 = the whole log
    bool live = true;  // the right edge follows new readings
    double from = 0;   // left edge when not live
    bool own() const { return choice >= 0; }
    bool operator==(const TimeView&) const = default;
};

class ChartLayout {
public:
    static constexpr std::size_t kMaxCharts = 5;
    static constexpr int kTimeChoices = 6;
    using Chart = std::vector<Metric>;  // in the order they were added, never empty

    // Voltage and current together, power below.
    static ChartLayout standard();

    const std::vector<Chart>& charts() const { return charts_; }
    std::size_t size() const { return charts_.size(); }
    bool full() const { return charts_.size() >= kMaxCharts; }
    bool contains(std::size_t chart, Metric metric) const;
    // Each chart's time goes where the chart goes. `chart` must exist.
    TimeView& time(std::size_t chart) { return times_[chart]; }
    const TimeView& time(std::size_t chart) const { return times_[chart]; }
    // Each chart's filters too; without a value it follows all charts.
    std::optional<FilterChain>& filters(std::size_t chart) { return filters_[chart]; }
    const std::optional<FilterChain>& filters(std::size_t chart) const { return filters_[chart]; }

    // Each of these returns true if the layout changed.
    bool add(std::size_t chart, Metric metric);
    bool add_new(Metric metric);
    // A chart that loses its last channel disappears.
    bool remove(std::size_t chart, Metric metric);
    bool close(std::size_t chart);
    // Takes a channel from one chart to another; `to == size()` opens a new chart.
    bool move(std::size_t from, Metric metric, std::size_t to);

    // "0,1;2@1": chart by chart, channels as their Metric numbers, then @ and
    // the time base of a chart that has its own.
    std::string serialize() const;
    static std::optional<ChartLayout> parse(std::string_view text);
    // The filters, "-|7:5:3|": chart by chart, - for one that follows all
    // charts. Parsing changes nothing if the text does not fit these charts.
    std::string serialize_filters() const;
    bool parse_filters(std::string_view text);

    bool operator==(const ChartLayout&) const = default;

private:
    std::vector<Chart> charts_;
    std::vector<TimeView> times_;  // one for each chart
    std::vector<std::optional<FilterChain>> filters_;  // likewise
};

}  // namespace um
