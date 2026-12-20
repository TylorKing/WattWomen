#include "logfile.h"

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <vector>

#include "filters.h"
#include "session.h"

namespace um {
namespace {

constexpr std::string_view kFirstLine = "umlog 1";
// Earlier versions had one filter with a time of four choices.
constexpr int kSmoothingChoices = 4;
constexpr int kEarlierFilters = static_cast<int>(Filter::Kalman) + 1;

// What a meter and a PC clock produce lies well inside these. Anything outside is
// damage, and the charts could not draw it.
constexpr double kLatest = 4'102'444'800.0;  // seconds since 1970: the year 2100
constexpr double kLargest = 1e12;            // any measurement
constexpr int kLargestWindow = 100'000;      // DIPs

// All false for NaN and infinity, apart from a measurement the meter does not give.
bool is_time(double t) { return std::abs(t) <= kLatest; }
bool is_length(double seconds) { return seconds >= 0 && seconds <= kLatest; }
bool is_measured(double v) { return std::isnan(v) || std::abs(v) <= kLargest; }

template <typename T>
void put(std::string& out, T value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    out.append(buffer, result.ptr);
}

template <typename... T>
void line(std::string& out, std::string_view key, T... values) {
    out += key;
    char separator = '\t';
    ((out += separator, put(out, values)), ...);
    out += '\n';
}

// Text goes last on its line; line breaks and tabs would end it early.
std::string one_line(std::string_view text) {
    std::string out;
    for (const char c : text) out += static_cast<unsigned char>(c) < 32 ? ' ' : c;
    return out;
}

// Takes the next field, up to a tab or the end.
std::string_view field(std::string_view& rest) {
    const std::size_t tab = rest.find('\t');
    const std::string_view first = rest.substr(0, tab);
    rest = tab == std::string_view::npos ? std::string_view{} : rest.substr(tab + 1);
    return first;
}

template <typename T>
bool get(std::string_view& rest, T& value) {
    const std::string_view text = field(rest);
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    return !text.empty() && result.ec == std::errc() && result.ptr == text.data() + text.size();
}

bool get(std::string_view& rest, bool& value) {
    int number = 0;
    if (!get(rest, number) || number < 0 || number > 1) return false;
    value = number != 0;
    return true;
}

template <typename... T>
bool get_all(std::string_view& rest, T&... values) {
    return (get(rest, values) && ...);
}

bool in(int value, int count) { return value >= 0 && value < count; }

bool read_text(std::string_view rest, std::string& text) {
    if (rest.size() > Annotations::kLongestText) return false;
    text = one_line(rest);
    return true;
}

bool read_view(std::string_view key, std::string_view rest, ViewState& view) {
    if (key == "charts") {
        const auto charts = ChartLayout::parse(rest);
        if (charts) view.charts = *charts;
        return charts.has_value();
    }
    if (key == "choices") {
        int filter = 0, smoothing = 0;
        if (!get_all(rest, view.time_base, filter, smoothing, view.dark) ||
            !in(view.time_base, ChartLayout::kTimeChoices) || !in(filter, kEarlierFilters) ||
            !in(smoothing, kSmoothingChoices)) {
            return false;
        }
        view.filters = legacy_chain(filter, smoothing);
        return true;
    }
    if (key == "filters") {
        const auto chain = parse_chain(rest);
        if (chain) view.filters = *chain;
        return chain.has_value();
    }
    if (key == "chartfilter") {
        int chart = 0;
        if (!get(rest, chart) || !in(chart, static_cast<int>(view.charts.size()))) return false;
        const auto chain = parse_chain(rest);
        if (chain) view.charts.filters(static_cast<std::size_t>(chart)) = *chain;
        return chain.has_value();
    }
    if (key == "time") {
        return get_all(rest, view.span, view.live, view.from) && is_length(view.span) && is_time(view.from);
    }
    if (key == "charttime") {
        int chart = 0;
        TimeView time;
        if (!get_all(rest, chart, time.span, time.live, time.from)) return false;
        if (!in(chart, static_cast<int>(view.charts.size()))) return false;
        TimeView& own = view.charts.time(static_cast<std::size_t>(chart));
        if (!own.own() || !is_length(time.span) || !is_time(time.from)) return false;
        time.choice = own.choice;
        own = time;
        return true;
    }
    if (key == "chartpos") {
        int chart = 0;
        TimeView position;
        if (!get_all(rest, chart, position.live, position.from)) return false;
        if (!in(chart, static_cast<int>(view.charts.size())) || !is_time(position.from)) return false;
        TimeView& time = view.charts.time(static_cast<std::size_t>(chart));
        if (time.own()) return false;
        time.live = position.live, time.from = position.from;
        return true;
    }
    if (key == "sync") {
        return get_all(rest, view.sync, view.active) && in(view.active, static_cast<int>(ChartLayout::kMaxCharts));
    }
    if (key == "selection") {
        Range range;
        if (!get_all(rest, range.from, range.to) || !is_time(range.from) || !is_time(range.to) || range.to < range.from) {
            return false;
        }
        view.selection = range;
        return true;
    }
    if (key == "shown") {
        return get_all(rest, view.scope, view.marked_chart, view.marked_metric, view.results_tab) && in(view.scope, 3) &&
               in(view.results_tab, 2);
    }
    if (key == "window") {
        return get_all(rest, view.width, view.height, view.maximized) && in(view.width, kLargestWindow) &&
               in(view.height, kLargestWindow);
    }
    return true;  // added by a later version
}

bool read_reading(std::string_view rest, History& history) {
    Reading r;
    int type = 0, minutes = 0, seconds = 0;
    std::int64_t micros = 0;
    if (!get_all(rest, type, micros) || type < 1 || type > 3) return false;
    if (micros < 0 || !is_time(static_cast<double>(micros) / 1e6)) return false;
    for (double& value : r.values) {
        if (!get(rest, value) || !is_measured(value)) return false;
    }
    if (!get_all(rest, r.duration.hours, minutes, seconds, r.frequency, r.power_factor, r.checksum_ok)) return false;
    if (!is_measured(r.frequency) || !is_measured(r.power_factor)) return false;
    // The meter sends hours in two bytes, minutes and seconds in one each.
    if (r.duration.hours > 0xFFFF || !in(minutes, 256) || !in(seconds, 256)) return false;
    r.type = static_cast<DeviceType>(type);
    r.duration.minutes = static_cast<std::uint8_t>(minutes);
    r.duration.seconds = static_cast<std::uint8_t>(seconds);
    r.time = std::chrono::system_clock::time_point(
        std::chrono::duration_cast<std::chrono::system_clock::duration>(std::chrono::microseconds(micros)));
    history.push_back(r);
    if (history.size() > Session::kMaxHistory) history.pop_front();
    return true;
}

}  // namespace

bool ViewState::operator==(const ViewState& o) const {
    const bool selections = selection.has_value() == o.selection.has_value() &&
                            (!selection || (selection->from == o.selection->from && selection->to == o.selection->to));
    return charts == o.charts && time_base == o.time_base && filters == o.filters &&
           dark == o.dark && span == o.span && live == o.live && from == o.from && selections && scope == o.scope &&
           marked_chart == o.marked_chart && marked_metric == o.marked_metric && results_tab == o.results_tab &&
           sync == o.sync && active == o.active && width == o.width && height == o.height && maximized == o.maximized;
}

std::string write_log(const ViewState& view, const History& history, const Annotations& annotations) {
    std::string out;
    out.reserve(1024 + history.size() * 110);
    out += kFirstLine;
    out += "\n[view]\ncharts\t" + view.charts.serialize() + '\n';
    // The two numbers were the filter of earlier versions, which skip the lines after.
    line(out, "choices", view.time_base, 0, 1, static_cast<int>(view.dark));
    out += "filters\t" + serialize(view.filters) + '\n';
    line(out, "time", view.span, static_cast<int>(view.live), view.from);
    for (std::size_t i = 0; i < view.charts.size(); ++i) {
        const TimeView& time = view.charts.time(i);
        if (time.own()) line(out, "charttime", i, time.span, static_cast<int>(time.live), time.from);
        // Out of step, a chart on the common time base has its own place in it.
        if (!time.own() && !view.sync) line(out, "chartpos", i, static_cast<int>(time.live), time.from);
        if (const auto& own = view.charts.filters(i)) {
            out += "chartfilter\t" + std::to_string(i) + '\t' + serialize(*own) + '\n';
        }
    }
    if (view.selection) line(out, "selection", view.selection->from, view.selection->to);
    line(out, "shown", view.scope, view.marked_chart, view.marked_metric, view.results_tab);
    line(out, "window", view.width, view.height, static_cast<int>(view.maximized));
    line(out, "sync", static_cast<int>(view.sync), view.active);

    // time, chart, metric, level, text
    out += "[notes]\n";
    for (const Note& n : annotations.notes()) {
        put(out, n.time);
        out += '\t';
        put(out, n.chart);
        out += '\t';
        put(out, static_cast<int>(n.metric));
        out += '\t';
        put(out, n.level);
        out += '\t' + one_line(n.text) + '\n';
    }
    // from, to, name
    out += "[sections]\n";
    for (const Section& s : annotations.sections()) {
        put(out, s.from);
        out += '\t';
        put(out, s.to);
        out += '\t' + one_line(s.name) + '\n';
    }
    // type, microseconds since 1970, voltage, current, power, energy, capacity,
    // resistance, temperature, D-, D+, hours, minutes, seconds, frequency,
    // power factor, checksum
    out += "[readings]\n";
    for (const Reading& r : history) {
        put(out, static_cast<int>(r.type));
        out += '\t';
        put(out, static_cast<std::int64_t>(
                     std::chrono::duration_cast<std::chrono::microseconds>(r.time.time_since_epoch()).count()));
        for (const double value : r.values) {
            out += '\t';
            put(out, value);
        }
        out += '\t';
        put(out, r.duration.hours);
        out += '\t';
        put(out, static_cast<int>(r.duration.minutes));
        out += '\t';
        put(out, static_cast<int>(r.duration.seconds));
        out += '\t';
        put(out, r.frequency);
        out += '\t';
        put(out, r.power_factor);
        out += r.checksum_ok ? "\t1\n" : "\t0\n";
    }
    out += "[end]\n";
    return out;
}

std::optional<Document> read_log(std::string_view text, std::string* problem) {
    const auto fail = [problem](std::string why) -> std::optional<Document> {
        if (problem) *problem = std::move(why);
        return std::nullopt;
    };
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);

    Document document;
    std::string_view part;
    std::size_t number = 0;
    bool complete = false;
    while (!text.empty() && !complete) {
        const std::size_t end = text.find('\n');
        std::string_view row = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (!row.empty() && row.back() == '\r') row.remove_suffix(1);
        ++number;
        if (number == 1) {
            if (row != kFirstLine) return fail("This is not a log of this program, or it is from a newer version.");
            continue;
        }
        if (row.empty()) continue;
        if (row.front() == '[') {
            part = row;
            complete = row == "[end]";
            continue;
        }

        bool good = true;
        std::string_view rest = row;
        if (part == "[view]") {
            const std::string_view key = field(rest);
            good = read_view(key, rest, document.view);
        } else if (part == "[notes]") {
            Note note;
            int metric = 0;
            good = get_all(rest, note.time, note.chart, metric, note.level) && is_time(note.time) &&
                   in(metric, static_cast<int>(kMetricCount)) &&
                   document.annotations.notes().size() < Annotations::kMost && read_text(rest, note.text);
            if (good) {
                note.metric = static_cast<Metric>(metric);
                document.annotations.add_note(std::move(note));
            }
        } else if (part == "[sections]") {
            Range range;
            std::string name;
            good = get_all(rest, range.from, range.to) && is_time(range.from) && is_time(range.to) &&
                   read_text(rest, name) && document.annotations.add_section(range, name).has_value();
        } else if (part == "[readings]") {
            good = read_reading(rest, document.history);
        }
        if (!good) return fail("Line " + std::to_string(number) + " is damaged.");
    }
    if (!number) return fail("The file is empty.");
    if (!complete) return fail("The file is incomplete: its end is missing.");
    return document;
}

}  // namespace um
