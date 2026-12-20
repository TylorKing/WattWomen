// Command bar, channel list, results, drag and drop, and input. The charts are
// drawn in chart_view.cpp.
#include "dashboard.h"

#include <algorithm>
#include <cmath>
#include <format>

#include "format.h"

namespace um::ui {
namespace {

constexpr float kMargin = 12.0f;
constexpr float kBar = 52.0f;
constexpr float kList = 300.0f;
constexpr float kResults = 156.0f;
constexpr float kBlockMin = 76.0f;
constexpr float kBlockMax = 101.0f;

constexpr double kTimeBases[] = {30, 60, 300, 900, 3600, 0};
const std::vector<std::wstring> kTimeBaseNames = {L"30 s", L"1 min", L"5 min", L"15 min", L"1 h", L"All"};
static_assert(std::size(kTimeBases) == ChartLayout::kTimeChoices);
constexpr double kIntervals[] = {0, 10, 60, 600};

}  // namespace

const wchar_t* metric_name(Metric m) {
    constexpr const wchar_t* names[kMetricCount] = {L"Voltage",    L"Current",     L"Power",  L"Energy", L"Capacity",
                                                    L"Resistance", L"Temperature", L"USB D\u2212", L"USB D+"};
    return names[static_cast<std::size_t>(m)];
}

const wchar_t* metric_unit(Metric m) {
    constexpr const wchar_t* units[kMetricCount] = {L"V",      L"A",      L"W", L"Wh", L"mAh",
                                                    L"\u03A9", L"\u00B0C", L"V", L"V"};
    return units[static_cast<std::size_t>(m)];
}

int metric_decimals(DeviceType type, Metric m) {
    switch (m) {
        case Metric::Voltage: return type == DeviceType::USB ? 2 : 1;
        case Metric::Current: return type == DeviceType::USB ? 2 : 3;
        case Metric::Capacity:
        case Metric::Temperature: return 0;
        default: return 2;
    }
}

std::vector<Metric> channels_of(DeviceType type) {
    std::vector<Metric> list = {Metric::Voltage, Metric::Current, Metric::Power, Metric::Temperature,
                                Metric::Resistance};
    if (type == DeviceType::USB) list.insert(list.end(), {Metric::UsbMinus, Metric::UsbPlus});
    if (type != DeviceType::AC) list.push_back(Metric::Capacity);
    if (type != DeviceType::DC) list.push_back(Metric::Energy);
    return list;
}

void Dashboard::apply_settings() {
    theme_ = make_theme(settings_.dark);
    settings_.time_base = std::clamp(settings_.time_base, 0, static_cast<int>(std::size(kTimeBases)) - 1);
    sanitize(settings_.filters);
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) {
        if (auto& own = settings_.charts.filters(i)) sanitize(*own);
    }
    for (FilterPreset& preset : settings_.presets) {
        sanitize(preset.chain);
        if (preset.name.size() > kLongestPresetName) preset.name.resize(kLongestPresetName);
    }
    std::erase_if(settings_.presets, [](const FilterPreset& p) { return p.name.empty() || p.chain.empty(); });
    if (settings_.presets.size() > kMaxPresets) settings_.presets.resize(kMaxPresets);
    settings_.csv_interval = std::clamp(settings_.csv_interval, 0, static_cast<int>(std::size(kIntervals)) - 1);
    span_ = kTimeBases[settings_.time_base];
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) {
        TimeView& time = settings_.charts.time(i);
        if (time.own()) time.span = kTimeBases[time.choice];
    }
}

Dashboard::LogState Dashboard::state_of(const History& h) {
    if (h.empty()) return {};
    return {h.size(), seconds_of(h.front()), seconds_of(h.back())};
}

const std::vector<double>& Dashboard::filtered(const History& history, Metric metric, Span span,
                                              const FilterChain& chain) {
    const LogState log = state_of(history);
    std::erase_if(filtered_, [&](const Filtered& f) { return !(f.log == log); });
    for (const Filtered& f : filtered_) {
        if (f.metric == metric && f.span.first == span.first && f.span.last == span.last && f.chain == chain) {
            return f.values;
        }
    }
    if (filtered_.size() >= 64) filtered_.clear();
    filtered_.push_back({metric, span, chain, log, filter_values(history, metric, span, chain)});
    return filtered_.back().values;
}

KalmanTuning Dashboard::tuning(const History& history, Metric metric, const FilterChain& before) {
    const LogState log = state_of(history);
    std::erase_if(tuned_, [&](const Tuned& t) { return !(t.log == log); });
    for (const Tuned& t : tuned_) {
        if (t.metric == metric && t.before == before) return t.tuning;
    }
    if (tuned_.size() >= 64) tuned_.clear();
    tuned_.push_back({metric, before, log, tune_kalman(history, metric, before)});
    return tuned_.back().tuning;
}

// What the Kalman filter chose for the channels on the charts.
std::wstring Dashboard::tuning_text(const Model& model) {
    std::wstring text;
    const FilterChain& chain = settings_.filters;
    const auto at = std::find_if(chain.begin(), chain.end(), [](const FilterStep& s) {
        return s.on && s.kind == Filter::Kalman && s.value[0] == 0;
    });
    if (at == chain.end()) return text;
    const FilterChain before(chain.begin(), at);
    std::vector<Metric> listed;
    for (const auto& chart : settings_.charts.charts()) {
        for (const Metric m : chart) {
            if (std::find(listed.begin(), listed.end(), m) != listed.end()) continue;
            listed.push_back(m);
            const double s = tuning(model.session.history(), m, before).seconds;
            text += text.empty() ? L"Kalman smoothing: " : L", ";
            text += metric_name(m);
            text += s < 2 ? std::wstring(L" none") : std::format(L" \u2248 {:.0f} s", s);
        }
    }
    return text;
}

void Dashboard::reset_view() {
    live_ = true;
    span_ = kTimeBases[settings_.time_base];
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) {
        TimeView& time = settings_.charts.time(i);
        time = time.own() ? TimeView{time.choice, kTimeBases[time.choice]} : TimeView{};
    }
    active_ = driver_ = 0;
    selection_.reset();
    if (scope_ == 1) scope_ = 0;
    notice_.clear();
    annotations_.clear();
    editing_.reset();
    lit_note_.reset();
    toolbar_chart_ = -1;
    first_section_ = first_note_ = 0;
    picked_ = 0;
    panel_scroll_ = 0;
    marked_chart_ = marked_metric_ = -1;
}

ViewState Dashboard::view_state() const {
    ViewState view;
    view.charts = settings_.charts;
    view.time_base = settings_.time_base;
    view.filters = settings_.filters;
    view.dark = settings_.dark;
    view.span = span_;
    view.live = live_;
    view.from = from_;
    view.selection = selection_;
    view.scope = scope_;
    view.marked_chart = marked_chart_;
    view.marked_metric = marked_metric_;
    view.results_tab = results_tab_;
    view.sync = settings_.sync;
    view.active = active_;
    return view;
}

void Dashboard::restore(const ViewState& view) {
    settings_.charts = view.charts;
    settings_.time_base = view.time_base;
    settings_.filters = view.filters;
    sanitize(settings_.filters);
    picked_ = 0;
    settings_.dark = view.dark;
    span_ = view.span;
    live_ = view.live;
    from_ = view.from;
    selection_ = view.selection;
    scope_ = view.scope;
    marked_chart_ = view.marked_chart;
    marked_metric_ = view.marked_metric;
    results_tab_ = view.results_tab;
    settings_.sync = view.sync;
    active_ = driver_ = view.active;
    toolbar_chart_ = -1;
    theme_ = make_theme(settings_.dark);
}

// ---------------------------------------------------------------- time window

Range Dashboard::full_range(const Session& session) const {
    const History& h = session.history();
    if (h.empty()) {
        const double now = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
        return {now - 30, now};
    }
    return {seconds_of(h.front()), seconds_of(h.back())};
}

bool Dashboard::chart_live(int chart) const {
    if (chart >= 0 && chart < static_cast<int>(settings_.charts.size())) {
        const TimeView& time = settings_.charts.time(static_cast<std::size_t>(chart));
        if (time.own() || !settings_.sync) return time.live;
    }
    return live_;
}

Range Dashboard::chart_range(int chart, const Session& session) const {
    double span = span_, from = from_;
    const bool live = chart_live(chart);
    if (chart >= 0 && chart < static_cast<int>(settings_.charts.size())) {
        const TimeView& time = settings_.charts.time(static_cast<std::size_t>(chart));
        if (time.own()) span = time.span;
        if (time.own() || !settings_.sync) from = time.from;
    }
    const Range full = full_range(session);
    // Like a recorder: a young log fills the chart from the right.
    if (span <= 0) span = std::max(30.0, full.to - full.from);
    if (live) return {full.to - span, full.to};
    return {from, from + span};
}

Range Dashboard::visible_range(const Session& session) const {
    if (!settings_.charts.size()) return chart_range(-1, session);
    Range all = chart_range(0, session);
    for (std::size_t i = 1; i < settings_.charts.size(); ++i) {
        const Range r = chart_range(static_cast<int>(i), session);
        all = {std::min(all.from, r.from), std::max(all.to, r.to)};
    }
    return all;
}

bool Dashboard::same_times(const Session& session) const {
    const Range first = chart_range(0, session);
    for (std::size_t i = 1; i < settings_.charts.size(); ++i) {
        const Range r = chart_range(static_cast<int>(i), session);
        if (r.from != first.from || r.to != first.to) return false;
    }
    return true;
}

bool Dashboard::scrolled_back() const {
    if (!settings_.charts.size()) return !live_;
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) {
        if (!chart_live(static_cast<int>(i))) return true;
    }
    return false;
}

std::optional<Range> Dashboard::selection() const { return selection_; }

int Dashboard::effective_scope() const { return scope_ == 1 && !selection_ ? 0 : scope_; }

Range Dashboard::statistics_range(const Session& session, Metric metric) const {
    if (effective_scope() == 1) return *selection_;
    if (effective_scope() == 2) return {};
    // The window of the chart it is on: the marked one, else the first.
    if (marked_metric_ == static_cast<int>(metric) && marked_chart_ >= 0) return chart_range(marked_chart_, session);
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) {
        if (settings_.charts.contains(i, metric)) return chart_range(static_cast<int>(i), session);
    }
    return chart_range(-1, session);
}

void Dashboard::update_ranges(const Session& session) {
    // Charts may have been closed or moved since they were chosen.
    const int last = std::max(0, static_cast<int>(settings_.charts.size()) - 1);
    active_ = std::clamp(active_, 0, last);
    driver_ = std::clamp(driver_, 0, last);
    keep_in_step(session);
    ranges_.clear();
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) {
        ranges_.push_back(chart_range(static_cast<int>(i), session));
    }
}

void Dashboard::set_window(int chart, double from, double span, const Session& session) {
    const Range full = full_range(session);
    const Range now = chart_range(chart, session);
    // "All" stays "All" unless the length really changes.
    const bool resized = std::abs((now.to - now.from) - span) > 1e-6;
    from = std::clamp(from, std::min(full.from, full.to - span), std::max(full.from, full.to - span));
    const bool live = from + span >= full.to - 0.5;
    TimeView* time = chart >= 0 && chart < static_cast<int>(settings_.charts.size())
                         ? &settings_.charts.time(static_cast<std::size_t>(chart))
                         : nullptr;
    // Out of step, a chart that is zoomed gets a time base of its own.
    if (time && !time->own() && !settings_.sync && resized) *time = {settings_.time_base, span};
    if (time && time->own()) {
        if (resized) time->span = span;
        time->from = from, time->live = live;
        return;
    }
    if (resized) span_ = span;
    if (time && !settings_.sync) {
        time->from = from, time->live = live;
    } else {
        from_ = from, live_ = live;
    }
}

void Dashboard::go_live() {
    live_ = true;
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) settings_.charts.time(i).live = true;
}

void Dashboard::moved(int chart, const Session& session) {
    if (chart < 0 || chart >= static_cast<int>(settings_.charts.size())) return;
    active_ = driver_ = chart;
    // Back at the newest readings with one chart means back with all of them.
    if (settings_.sync && chart_live(chart)) go_live();
    update_ranges(session);
}

// Every chart's time lies inside the leading chart's, or the other way round.
void Dashboard::keep_in_step(const Session& session) {
    const int charts = static_cast<int>(settings_.charts.size());
    if (!settings_.sync || !charts || session.history().empty()) return;
    const Range lead = chart_range(driver_, session);
    const bool common = !settings_.charts.time(static_cast<std::size_t>(driver_)).own();
    // The charts on the common time base share one place, -1; the others have theirs.
    for (int view = -1; view < charts; ++view) {
        if (view == driver_ || (view < 0 && common)) continue;
        if (view >= 0 && !settings_.charts.time(static_cast<std::size_t>(view)).own()) continue;
        const Range now = chart_range(view, session);
        const double span = now.to - now.from;
        const double from = nested_from(lead, now.from, span);
        if (std::abs(from - now.from) > 1e-6) set_window(view, from, span, session);
    }
}

void Dashboard::toggle_sync(const Session& session) {
    const int charts = static_cast<int>(settings_.charts.size());
    if (settings_.sync) {
        // Each chart keeps the place it has.
        for (int i = 0; i < charts; ++i) {
            TimeView& time = settings_.charts.time(static_cast<std::size_t>(i));
            if (!time.own()) time.from = from_, time.live = live_;
        }
        settings_.sync = false;
        return;
    }
    // Back in step around the chosen chart.
    const Range chosen = chart_range(active_, session);
    const bool live = chart_live(active_);
    settings_.sync = true;
    driver_ = active_;
    for (int i = 0; i < charts; ++i) {
        TimeView& time = settings_.charts.time(static_cast<std::size_t>(i));
        if (time.own()) continue;
        if (i == active_) from_ = chosen.from, live_ = live;
        time = {};
    }
    if (live) go_live();
    update_ranges(session);
}

void Dashboard::zoom(int chart, double factor, double anchor, const Session& session) {
    const Range now = chart_range(chart, session);
    const Range full = full_range(session);
    const double span = now.to - now.from;
    const double longest = std::max({full.to - full.from, 30.0, span});
    const double wanted = std::clamp(span * factor, 10.0, longest);
    const double ratio = std::clamp((anchor - now.from) / span, 0.0, 1.0);
    set_window(chart, anchor - ratio * wanted, wanted, session);
    moved(chart, session);
}

std::vector<int> Dashboard::keyed_views() const {
    if (pointer_) {
        const int over = chart_under_plot(pointer_->x, pointer_->y);
        if (over >= 0) return {over};
    }
    if (settings_.sync) return {active_};
    std::vector<int> views;
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) views.push_back(static_cast<int>(i));
    return views;
}

std::vector<Dashboard::Window> Dashboard::windows(const Session& session) const {
    std::vector<Window> list;
    const auto add = [&](int chart) {
        const Range r = chart_range(chart, session);
        for (Window& w : list) {
            if (std::abs(w.range.from - r.from) < 0.5 && std::abs(w.range.to - r.to) < 0.5) {
                w.charts.push_back(chart);
                return;
            }
        }
        list.push_back({r, {chart}});
    };
    const int charts = static_cast<int>(settings_.charts.size());
    if (active_ < charts) add(active_);
    for (int i = 0; i < charts; ++i) {
        if (i != active_) add(i);
    }
    for (Window& w : list) std::sort(w.charts.begin(), w.charts.end());
    return list;
}

std::wstring Dashboard::span_text(double span) const {
    for (std::size_t i = 0; i < std::size(kTimeBases); ++i) {
        if (span == kTimeBases[i]) return kTimeBaseNames[i];
    }
    return length(std::round(span));
}

CsvOptions Dashboard::export_options(int command, const Session& session) const {
    CsvOptions options;
    if (command == id::kSaveCsvWindow) {
        options.range = visible_range(session);
    } else if (command != id::kSaveCsvAll && selection_) {
        options.range = *selection_;
    }
    options.interval = kIntervals[settings_.csv_interval];
    return options;
}

std::wstring Dashboard::statistics_text(const Session& session) const {
    const History& h = session.history();
    if (h.empty()) return L"";
    const std::vector<Metric> channels = channels_of(h.back().type);
    // Charts with their own time base give their channels their own window.
    bool mixed = false;
    Range whole = statistics_range(session, channels.front());
    for (const Metric m : channels) {
        const Range r = statistics_range(session, m);
        mixed |= r.from != whole.from || r.to != whole.to;
    }
    if (mixed) whole = visible_range(session);
    const Span span = select(h, whole);
    if (!span.size()) return L"";
    const Totals totals = integrate(h, whole);
    std::wstring text = std::format(L"From {} to {} ({} readings, {})\r\n", clock_time(seconds_of(h[span.first])),
                                    clock_time(seconds_of(h[span.last - 1])), totals.samples, length(totals.seconds));
    text += std::format(L"Charge {:.3f} mAh, energy {:.5f} Wh (integrated)\r\n\r\n", totals.charge_mah,
                        totals.energy_wh);
    text += L"Channel\tUnit\tMean\tMin\tMax\tStd dev";
    text += mixed ? L"\tFrom\tTo\r\n" : L"\r\n";
    for (const Metric m : channels) {
        const Range range = statistics_range(session, m);
        const Summary s = summarize(h, m, range);
        if (!s.count) continue;
        text += std::format(L"{}\t{}\t{:.4f}\t{:.4f}\t{:.4f}\t{:.4f}", metric_name(m), metric_unit(m), s.mean, s.min,
                            s.max, s.deviation);
        if (mixed) {
            const Span own = select(h, range);
            text += std::format(L"\t{}\t{}", clock_time(seconds_of(h[own.first])),
                                clock_time(seconds_of(h[own.last - 1])));
        }
        text += L"\r\n";
    }
    if (!annotations_.sections().empty()) {
        text += L"\r\nSection\tFrom\tTo\tLength\tMean A\tmAh\tWh\r\n";
        for (const Section& s : annotations_.sections()) {
            const Totals t = integrate(h, {s.from, s.to});
            const Summary amps = summarize(h, Metric::Current, {s.from, s.to});
            text += std::format(L"{}\t{}\t{}\t{}\t{}\t{:.3f}\t{:.5f}\r\n", from_utf8(table_cell(s.name)), clock_time(s.from),
                                clock_time(s.to), length(t.seconds), amps.count ? number(amps.mean, 3) : L"",
                                t.charge_mah, t.energy_wh);
        }
    }
    if (!annotations_.notes().empty()) {
        text += L"\r\nAt\tNote\r\n";
        for (const Note& n : annotations_.notes()) {
            text += std::format(L"{}\t{}\r\n", clock_time(n.time), from_utf8(table_cell(n.text)));
        }
    }
    return text;
}

// ---------------------------------------------------------------- hit testing

void Dashboard::add_hit(D2D1_RECT_F r, int command, int chart, int metric, bool enabled) {
    if (interactive_) hits_.push_back({{command, chart, metric, r}, enabled});
}

const Dashboard::Hit* Dashboard::hit_at(float x, float y) const {
    // Later hits lie on top of earlier ones.
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
        if (contains(it->target.rect, x, y)) return &*it;
    }
    return nullptr;
}

bool Dashboard::hovered(const D2D1_RECT_F& r) const {
    return interactive_ && drag_ == Drag::None && pointer_ && contains(r, pointer_->x, pointer_->y);
}

std::optional<D2D1_RECT_F> Dashboard::rect_of(int command, int chart, int metric) const {
    for (const Hit& hit : hits_) {
        if (hit.target.command == command && hit.target.chart == chart && hit.target.metric == metric) {
            return hit.target.rect;
        }
    }
    return std::nullopt;
}

D2D1_RECT_F Dashboard::plot_rect(std::size_t chart) const { return chart < plots_.size() ? plots_[chart] : D2D1_RECT_F{}; }
D2D1_RECT_F Dashboard::chart_rect(std::size_t chart) const { return chart < boxes_.size() ? boxes_[chart] : D2D1_RECT_F{}; }

int Dashboard::drop_target(float x, float y) const {
    if (contains(remove_, x, y)) return kOnRemove;
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        if (contains(boxes_[i], x, y)) return static_cast<int>(i);
    }
    return contains(strip_, x, y) ? static_cast<int>(boxes_.size()) : -1;
}

bool Dashboard::removing() const {
    if (!moved_ || !pointer_ || (drag_ != Drag::Chip && drag_ != Drag::Channel)) return false;
    const int over = drop_target(pointer_->x, pointer_->y);
    // A box pulled off its chart goes; a channel from the list only on the field.
    return over == kOnRemove || (drag_ == Drag::Chip && over < 0);
}

bool Dashboard::leaves(int chart, Metric metric) const {
    return removing() && grabbed_.metric == static_cast<int>(metric) &&
           (drag_ == Drag::Channel || grabbed_.chart == chart);
}

std::vector<std::size_t> Dashboard::charts_with(Metric metric) const {
    std::vector<std::size_t> on;
    for (std::size_t c = 0; c < settings_.charts.size(); ++c) {
        if (settings_.charts.contains(c, metric)) on.push_back(c);
    }
    return on;
}

Target Dashboard::focused() const { return focus_; }

void Dashboard::toggle_marks(int chart, int metric) {
    if (marks(chart, metric)) {
        marked_chart_ = marked_metric_ = -1;
    } else {
        marked_chart_ = chart;
        marked_metric_ = metric;
    }
}

// ---------------------------------------------------------------- drawing

void Dashboard::key_button(D2D1_RECT_F r, const std::wstring& label, int command, bool lit, bool enabled) {
    add_hit(r, command, -1, -1, enabled);
    const bool hover = enabled && hovered(r);
    paint_.fill(r, lit ? theme_.accent : hover ? theme_.surface_hover : theme_.surface, 1.0f, 4);
    paint_.frame(r, lit ? theme_.accent : theme_.border, 1, 4);
    const COLORREF ink = lit ? (theme_.dark ? RGB(10, 20, 32) : RGB(255, 255, 255)) : theme_.text;
    paint_.text(label, r, 13, ink, Align::Center, lit ? Weight::Bold : Weight::Regular, enabled ? 1.0f : 0.4f);
}

float Dashboard::segmented(float x, float y, const std::vector<std::wstring>& labels, int first_command, int selected,
                           float cell, int disabled) {
    const float height = 30;
    const float right = x + cell * labels.size();
    paint_.fill(D2D1::RectF(x, y, right, y + height), theme_.surface);
    for (std::size_t i = 0; i < labels.size(); ++i) {
        const auto r = D2D1::RectF(x + cell * i, y, x + cell * (i + 1), y + height);
        const bool lit = static_cast<int>(i) == selected;
        const bool enabled = static_cast<int>(i) != disabled;
        add_hit(r, first_command + static_cast<int>(i), -1, -1, enabled);
        if (lit) {
            paint_.fill(r, theme_.accent);
        } else if (enabled && hovered(r)) {
            paint_.fill(r, theme_.surface_hover);
        }
        if (i) paint_.line(r.left, y, r.left, y + height, theme_.border);
        const COLORREF ink = lit ? (theme_.dark ? RGB(10, 20, 32) : RGB(255, 255, 255)) : theme_.text;
        paint_.text(labels[i], r, 12.5f, ink, Align::Center, lit ? Weight::Bold : Weight::Regular,
                    enabled ? 1.0f : 0.4f);
    }
    paint_.frame(D2D1::RectF(x, y, right, y + height), theme_.border);
    return right;
}

float Dashboard::chip_width(Metric metric) { return paint_.width(metric_name(metric), 13, Weight::Bold) + 36; }

void Dashboard::chip(float x, float y, Metric metric, float alpha) {
    const float width = chip_width(metric);
    const COLORREF ink = theme_.dark ? RGB(10, 16, 24) : RGB(255, 255, 255);
    paint_.fill(D2D1::RectF(x, y, x + width, y + 26), theme_.series[static_cast<std::size_t>(metric)], alpha, 5);
    for (int column = 0; column < 2; ++column) {
        for (int row = 0; row < 3; ++row) {
            const float cx = x + 9 + column * 5.0f;
            const float cy = y + 8 + row * 5.0f;
            paint_.fill(D2D1::RectF(cx - 1.3f, cy - 1.3f, cx + 1.3f, cy + 1.3f), ink, alpha, 1.3f);
        }
    }
    paint_.text(metric_name(metric), D2D1::RectF(x + 22, y, x + width + 4, y + 26), 13, ink, Align::Left,
                Weight::Bold, alpha);
}

void Dashboard::draw(ID2D1RenderTarget* target, D2D1_SIZE_F size, const Model& model) {
    if (!paint_.begin(target)) return;
    interactive_ = true;
    hits_.clear();
    update_ranges(model.session);
    // Indexes into the layout may have gone stale.
    if (marked_chart_ >= 0 &&
        !settings_.charts.contains(static_cast<std::size_t>(marked_chart_), static_cast<Metric>(marked_metric_))) {
        marked_chart_ = marked_metric_ = -1;
    }

    target->Clear(d2d(theme_.background));
    const float list_right = kMargin + kList;
    const float results_top = size.height - kMargin - kResults;
    draw_command_bar(model, size.width);
    draw_channels(model, D2D1::RectF(kMargin, kBar + kMargin, list_right, size.height - kMargin));
    panel_ = steps_area_ = {};
    cards_.clear();
    if (panel_open_) {
        // Beside the charts, which take the room of the results meanwhile.
        const float wide = std::clamp(std::floor(size.width * 0.34f), 390.0f, 480.0f);
        const auto area = D2D1::RectF(size.width - kMargin - wide, kBar + kMargin, size.width - kMargin,
                                      size.height - kMargin);
        draw_charts(model, D2D1::RectF(list_right + kMargin, kBar + kMargin, area.left - kMargin, area.bottom));
        list_area_ = {};
        draw_panel(model, area);
    } else {
        draw_charts(model, D2D1::RectF(list_right + kMargin, kBar + kMargin, size.width - kMargin, results_top - kMargin));
        draw_results(model, D2D1::RectF(list_right + kMargin, results_top, size.width - kMargin, size.height - kMargin));
    }
    draw_annotations(model);
    draw_drag();

    if (focus_.command != id::kNone) {
        for (const Hit& hit : hits_) {
            const Target& t = hit.target;
            if (t.command != focus_.command || t.chart != focus_.chart || t.metric != focus_.metric) continue;
            paint_.frame(D2D1::RectF(t.rect.left - 2, t.rect.top - 2, t.rect.right + 2, t.rect.bottom + 2),
                         theme_.text, 1.5f, 5);
            break;
        }
    }
}

void Dashboard::draw_command_bar(const Model& model, float width) {
    paint_.fill(D2D1::RectF(0, 0, width, kBar), theme_.surface);
    paint_.line(0, kBar - 0.5f, width, kBar - 0.5f, theme_.border);

    const bool paused = model.session.paused();
    const COLORREF lamp = paused                           ? theme_.alert
                          : model.link == Link::Connected  ? theme_.good
                          : model.link == Link::Connecting ? theme_.accent
                                                           : theme_.muted;
    paint_.target()->FillEllipse(D2D1::Ellipse(D2D1::Point2F(24, kBar / 2), 6, 6), paint_.brush(lamp));

    std::wstring name = L"No meter";
    std::wstring state;
    if (model.link != Link::Idle) name = model.device;
    if (model.link == Link::Idle && !model.file.empty()) {
        name = model.file;
        state = L"saved log";
    }
    if (model.link == Link::Connecting) state = L"connecting\u2026";
    if (model.link == Link::Connected && paused) state = L"log paused";
    const float name_width = std::min(150.0f, std::max(paint_.width(name, 15, Weight::Bold),
                                                       paint_.width(state, 11.5f)) + 4);
    paint_.text(name, D2D1::RectF(38, state.empty() ? 0.0f : 6.0f, 38 + name_width, state.empty() ? kBar : 30), 15,
                theme_.text, Align::Left, Weight::Bold);
    if (!state.empty()) paint_.text(state, D2D1::RectF(38, 28, 38 + name_width, 46), 11.5f, theme_.muted);

    const bool narrow = width < 1280;
    float x = std::max(126.0f, 38 + name_width + 14);
    const auto place = [&](float w, const std::wstring& label, int command, bool lit = false, bool enabled = true) {
        key_button(D2D1::RectF(x, 10, x + w, 42), label, command, lit, enabled);
        x += w + 8;
    };
    place(narrow ? 92.0f : 104.0f,
          model.link == Link::Idle         ? L"Connect"
          : model.link == Link::Connecting ? L"Cancel"
                                           : L"Disconnect",
          id::kConnect, model.link == Link::Idle);
    place(narrow ? 90.0f : 98.0f, paused ? L"Resume log" : L"Pause log", id::kPause, paused,
          paused || model.link != Link::Idle);
    place(narrow ? 74.0f : 82.0f, L"Clear log", id::kClear, false, model.session.last() != nullptr);

    // Says whom these keys are for, and which charts they leave alone.
    std::size_t custom = 0;
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) custom += settings_.charts.time(i).own();
    const std::wstring except = !custom                            ? std::wstring(L"time base")
                                : custom == settings_.charts.size() ? std::wstring(L"all are custom")
                                                                    : std::format(L"except {} custom", custom);
    paint_.text(L"All charts", D2D1::RectF(x, 9, x + 84, 27), 13, theme_.text, Align::Right, Weight::Bold);
    paint_.text(except, D2D1::RectF(x, 26, x + 84, 43), 11.5f, custom ? theme_.custom : theme_.muted, Align::Right,
                custom ? Weight::Bold : Weight::Regular);
    x += 92;
    int base = -1;
    for (std::size_t i = 0; i < std::size(kTimeBases); ++i) {
        if (span_ == kTimeBases[i]) base = static_cast<int>(i);
    }
    const float time_end = segmented(x, 11, kTimeBaseNames, id::kTimeBaseFirst, base, narrow ? 42.0f : 56.0f);

    float right = width - kMargin;
    const auto place_right = [&](float w, const std::wstring& label, int command, bool lit = false) {
        key_button(D2D1::RectF(right - w, 10, right, 42), label, command, lit);
        right -= w + 12;
    };
    place_right(104, L"File  \u25BE", id::kFileMenu, true);
    place_right(narrow ? 80.0f : 128.0f, narrow ? L"Meter\u2026" : L"Meter controls\u2026", id::kMeterMenu);
    const std::wstring choice = chain_label(settings_.filters);
    place_right(narrow ? 96.0f : 110.0f, choice, id::kFilterMenu, panel_open_);
    // Like the time base: says which charts the key leaves alone.
    std::size_t own = 0;
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) own += settings_.charts.filters(i).has_value();
    if (right - time_end > (own ? 76 : 46)) {
        if (own) {
            paint_.text(L"Filter", D2D1::RectF(right - 76, 9, right + 2, 27), 13, theme_.muted, Align::Right);
            paint_.text(std::format(L"except {} own", own), D2D1::RectF(right - 76, 26, right + 2, 43), 11.5f,
                        theme_.custom, Align::Right, Weight::Bold);
        } else {
            paint_.text(L"Filter", D2D1::RectF(right - 46, 10, right + 2, 42), 13, theme_.muted, Align::Right);
        }
    }
}

void Dashboard::draw_channels(const Model& model, D2D1_RECT_F area) {
    paint_.fill(area, theme_.surface, 1.0f, 6);
    paint_.frame(area, theme_.border, 1, 6);
    paint_.text(L"Channels", D2D1::RectF(area.left + 16, area.top + 10, area.right, area.top + 34), 15, theme_.text,
                Align::Left, Weight::Bold);
    paint_.text(L"statistics over", D2D1::RectF(area.left, area.top + 10, area.right - 16, area.top + 34), 12,
                theme_.muted, Align::Right);
    segmented(area.left + 16, area.top + 36, {L"Window", L"Selection", L"Whole log"}, id::kScopeFirst,
              effective_scope(), (area.right - area.left - 32) / 3, selection_ ? -1 : 1);

    const History& h = model.session.history();
    const Reading* last = model.session.last();
    const DeviceType type = last ? last->type : DeviceType::USB;
    const std::vector<Metric> channels = channels_of(type);

    list_ = D2D1::RectF(area.left + 1, area.top + 74, area.right - 1, area.bottom - 2);
    const float available = list_.bottom - list_.top;
    const float height = std::clamp(std::floor(available / channels.size()), kBlockMin, kBlockMax);
    list_overflow_ = std::max(0.0f, height * channels.size() - available);
    list_scroll_ = std::clamp(list_scroll_, 0.0f, list_overflow_);

    paint_.target()->PushAxisAlignedClip(list_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    float y = list_.top - list_scroll_;
    for (const Metric metric : channels) {
        const auto block = D2D1::RectF(list_.left, y, list_.right, y + height);
        y += height;
        if (block.bottom <= list_.top || block.top >= list_.bottom) continue;

        const auto index = static_cast<std::size_t>(metric);
        const int number_of = static_cast<int>(index);
        std::vector<std::size_t> on;
        for (std::size_t c = 0; c < settings_.charts.size(); ++c) {
            if (settings_.charts.contains(c, metric)) on.push_back(c);
        }
        const COLORREF color = theme_.series[index];
        const auto visible = D2D1::RectF(block.left, std::max(block.top, list_.top), block.right,
                                         std::min(block.bottom, list_.bottom));
        add_hit(visible, id::kChannel, -1, number_of);
        const bool grabbed = drag_ == Drag::Channel && moved_ && grabbed_.metric == number_of;
        if (grabbed) {
            paint_.fill(block, theme_.surface_hover);
            paint_.frame(block, theme_.accent, 1, 4);
        } else if (hovered(visible)) {
            paint_.fill(block, theme_.surface_hover, 0.55f);
        }
        paint_.line(block.left, block.top + 0.5f, block.right, block.top + 0.5f, theme_.border);
        if (!on.empty()) paint_.fill(D2D1::RectF(block.left, block.top + 1, block.left + 4, block.bottom), color);

        const float left = area.left;
        const float name_y = block.top + 6;
        for (int column = 0; column < 2; ++column) {
            for (int row = 0; row < 3; ++row) {
                const float cx = left + 17 + column * 5.0f;
                const float cy = name_y + 7 + row * 5.0f;
                paint_.fill(D2D1::RectF(cx - 1.3f, cy - 1.3f, cx + 1.3f, cy + 1.3f), on.empty() ? theme_.muted : color,
                            on.empty() ? 0.6f : 1.0f, 1.3f);
            }
        }
        paint_.text(metric_name(metric), D2D1::RectF(left + 34, name_y, left + 130, name_y + 24), 13.5f,
                    on.empty() ? theme_.muted : color, Align::Left, on.empty() ? Weight::Regular : Weight::Bold);
        // Small numbers: the charts this channel is on.
        float tag = left + 172 - 19.0f * on.size();
        for (const std::size_t c : on) {
            const auto r = D2D1::RectF(tag, name_y + 4, tag + 16, name_y + 20);
            paint_.frame(r, color, 1, 3);
            paint_.text(std::to_wstring(c + 1), r, 11, color, Align::Center, Weight::Bold);
            tag += 19;
        }

        const double value = last ? last->value(metric) : std::nan("");
        const int places = metric_decimals(type, metric);
        const std::wstring number_text = std::isnan(value) ? std::wstring(L"\u2013") : number(value, places);
        const float size = height >= 92 ? 36.0f : 29.0f;
        const auto value_box = D2D1::RectF(left + 16, block.top + 28, left + 180, block.bottom - 4);
        paint_.text(number_text, value_box, size, theme_.text, Align::Left, Weight::Light);
        const float after = value_box.left + paint_.width(number_text, size, Weight::Light) + 6;
        paint_.text(metric_unit(metric),
                    D2D1::RectF(after, value_box.top + size * 0.17f, left + 190, value_box.bottom + size * 0.17f),
                    size * 0.5f, on.empty() ? theme_.muted : color);

        const Summary s = summarize(h, metric, statistics_range(model.session, metric));
        const int finer = s.count && s.mean >= 100 ? places : places == 0 ? 1 : std::min(places + 1, 3);
        const std::wstring cells[3] = {s.count ? number(s.mean, finer) : number(std::nan(""), 0),
                                       s.count ? number(s.min, places) : number(std::nan(""), 0),
                                       s.count ? number(s.max, places) : number(std::nan(""), 0)};
        const wchar_t* labels[3] = {L"Mean", L"Min", L"Max"};
        const float row = (height - 14) / 3;
        paint_.line(left + 188, block.top + 12, left + 188, block.bottom - 10, theme_.grid);
        for (int i = 0; i < 3; ++i) {
            const auto r = D2D1::RectF(left + 198, block.top + 7 + row * i, left + 286, block.top + 7 + row * (i + 1));
            paint_.text(labels[i], r, 12, theme_.muted);
            paint_.text(cells[i], r, 14, theme_.text, Align::Right);
        }
    }
    paint_.target()->PopAxisAlignedClip();

    if (list_overflow_ > 0) {
        const float length = available * available / (available + list_overflow_);
        const float top = list_.top + (available - length) * list_scroll_ / list_overflow_;
        paint_.fill(D2D1::RectF(list_.right - 6, top, list_.right - 2, top + length), theme_.muted, 0.6f, 2);
    }
}

void Dashboard::draw_results(const Model& model, D2D1_RECT_F area) {
    paint_.fill(area, theme_.surface, 1.0f, 6);
    paint_.frame(area, theme_.border, 1, 6);

    const std::size_t marked = annotations_.notes().size() + annotations_.sections().size();
    const std::wstring second = marked ? std::format(L"Notes and sections ({})", marked) : L"Notes and sections";
    key_button(D2D1::RectF(area.left + 12, area.top + 8, area.left + 108, area.top + 32), L"Summary", id::kTabFirst,
               results_tab_ == 0);
    key_button(D2D1::RectF(area.left + 108, area.top + 8, area.left + 284, area.top + 32), second, id::kTabFirst + 1,
               results_tab_ == 1);
    list_area_ = {};
    if (results_tab_ == 1) {
        draw_list(model, area);
    } else {
        draw_summary(model, area);
    }
}

void Dashboard::draw_summary(const Model& model, D2D1_RECT_F area) {
    const History& h = model.session.history();
    const Reading* last = model.session.last();
    const float keys = area.right - 12 - 216;
    const float left = area.left + 16;
    const float wide = keys - 20 - left;
    const float columns[6] = {0.0f, 0.19f, 0.34f, 0.49f, 0.67f, 0.83f};
    const auto cell = [&](int column, float y, const std::wstring& value, COLORREF color, float size,
                          Weight weight = Weight::Regular) {
        const float from = left + wide * columns[column];
        const float to = column == 5 ? keys - 12 : left + wide * columns[column + 1];
        paint_.text(value, D2D1::RectF(from, y, to, y + 24), size, color, Align::Left, weight);
    };
    const wchar_t* headings[6] = {L"", L"From", L"To", L"Duration", L"Charge", L"Energy"};
    for (int i = 0; i < 6; ++i) cell(i, area.top + 34, headings[i], theme_.muted, 12.5f);

    const auto totals_row = [&](float y, const wchar_t* name, std::optional<Range> range) {
        cell(0, y, name, theme_.text, 14);
        const Span span = range ? select(h, *range) : Span{};
        if (!span.size()) {
            for (int i = 1; i < 6; ++i) cell(i, y, L"\u2014", theme_.muted, 14);
            return;
        }
        const Totals t = integrate(h, *range);
        cell(1, y, clock_time(seconds_of(h[span.first])), theme_.text, 14);
        cell(2, y, clock_time(seconds_of(h[span.last - 1])), theme_.text, 14);
        cell(3, y, ui::length(t.seconds), theme_.text, 14);
        cell(4, y, number(t.charge_mah, t.charge_mah < 100 ? 2 : 1) + L" mAh", theme_.text, 14);
        cell(5, y, number(t.energy_wh, t.energy_wh < 10 ? 4 : 2) + L" Wh", theme_.text, 14);
    };
    if (effective_scope() == 1) {
        paint_.fill(D2D1::RectF(left - 8, area.top + 58, keys - 12, area.top + 80), theme_.accent, 0.1f, 4);
    }
    totals_row(area.top + 57, L"Selection", selection_);
    totals_row(area.top + 80, L"Whole log", Range{});

    // What the meter itself has counted.
    cell(0, area.top + 103, L"Meter", theme_.text, 14);
    cell(1, area.top + 103, L"", theme_.muted, 14);
    if (last) {
        const double charge = last->value(Metric::Capacity);
        const double energy = last->value(Metric::Energy);
        cell(3, area.top + 103, from_utf8(format_duration(last->duration)), theme_.text, 14);
        cell(4, area.top + 103, std::isnan(charge) ? number(charge, 0) : number(charge, 0) + L" mAh", theme_.text, 14);
        cell(5, area.top + 103, std::isnan(energy) ? number(energy, 0) : number(energy, 2) + L" Wh", theme_.text, 14);
    }

    std::wstring note = L"Drag to select, double-click for a note, wheel to scroll, Ctrl+wheel to zoom.";
    if (last) {
        const std::wstring chosen = tuning_text(model);
        if (!chosen.empty()) note = chosen;
    }
    COLORREF color = theme_.muted;
    if (model.silent) {
        note = L"No data yet. Press a button on the meter.";
        color = theme_.alert;
    } else if (!notice_.empty()) {
        note = notice_;
        color = theme_.text;
    } else if (last && !last->checksum_ok) {
        note = L"The last packet's checksum differs from the protocol description.";
    } else if (last && last->type == DeviceType::AC) {
        note = std::format(L"Mains {:.1f} Hz, power factor {:.3f}.", last->frequency, last->power_factor);
    }
    paint_.text(note, D2D1::RectF(left, area.bottom - 28, keys - 12, area.bottom - 6), 12.5f, color);

    const bool data = last != nullptr;
    key_button(D2D1::RectF(keys, area.top + 20, keys + 216, area.top + 52),
               selection_ ? L"Export selection as CSV" : L"Export log as CSV", id::kSaveCsv, false, data);
    key_button(D2D1::RectF(keys, area.top + 62, keys + 216, area.top + 94), L"Save charts as PNG", id::kSaveImage,
               false, data);
    key_button(D2D1::RectF(keys, area.top + 104, keys + 216, area.top + 136), L"Copy statistics", id::kCopyStats,
               false, data);
}

// The box that follows the pointer while dragging, and what letting go will do.
void Dashboard::draw_drag() {
    if ((drag_ != Drag::Channel && drag_ != Drag::Chip) || !moved_ || !pointer_) return;
    const auto metric = static_cast<Metric>(grabbed_.metric);
    const int over = drop_target(pointer_->x, pointer_->y);
    const int charts = static_cast<int>(boxes_.size());
    const ChartLayout& layout = settings_.charts;

    std::wstring action;
    if (over == charts) {
        action = layout.full() && !(drag_ == Drag::Chip && layout.charts()[grabbed_.chart].size() == 1)
                     ? std::format(L"{} charts is the most", ChartLayout::kMaxCharts)
                     : L"Drop for a new chart";
    } else if (over >= 0) {
        if (drag_ == Drag::Chip && over == grabbed_.chart) {
            action = L"";
        } else if (layout.contains(static_cast<std::size_t>(over), metric)) {
            action = drag_ == Drag::Chip ? std::format(L"Merge into chart {}", over + 1)
                                         : std::format(L"Already on chart {}", over + 1);
        } else {
            action = std::format(L"{} chart {}", drag_ == Drag::Chip ? L"Move to" : L"Drop to add to", over + 1);
        }
    } else if (removing()) {
        action = L"Release to remove";
    }

    const float x = pointer_->x - 20;
    const float y = pointer_->y - 13;
    chip(x, y, metric, 0.95f);
    if (!action.empty()) {
        const float w = paint_.width(action, 12.5f) + 24;
        const float right = paint_.target()->GetSize().width - 4;
        const float left = std::min(pointer_->x + 10, right - w);
        // Under the box, or above it at the foot of the window.
        const float top = y + 62 > paint_.target()->GetSize().height ? y - 36 : y + 34;
        const auto tip = D2D1::RectF(left, top, left + w, top + 28);
        paint_.fill(tip, theme_.text, 1.0f, 5);
        paint_.text(action, tip, 12.5f, theme_.surface, Align::Center);
    }
}

// ---------------------------------------------------------------- commands

bool Dashboard::activate(int command, const Session& session) {
    notice_.clear();
    if (panel_command(command, session)) return true;
    const auto in = [command](int first, std::size_t count) {
        return command >= first && command < first + static_cast<int>(count);
    };
    if (command == id::kLive) {
        go_live();
    } else if (command == id::kSync) {
        toggle_sync(session);
    } else if (in(id::kChartTimeFirst, ChartLayout::kMaxCharts * 10)) {
        const auto chart = static_cast<std::size_t>((command - id::kChartTimeFirst) / 10);
        const int choice = (command - id::kChartTimeFirst) % 10;
        if (chart >= settings_.charts.size() || (choice >= ChartLayout::kTimeChoices && choice != id::kFollow)) {
            return true;
        }
        const Range before = chart_range(static_cast<int>(chart), session);
        const bool was_live = chart_live(static_cast<int>(chart));
        settings_.charts.time(chart) = choice == id::kFollow ? TimeView{} : TimeView{choice, kTimeBases[choice]};
        if (!was_live && choice != id::kFollow) {
            // Stays on what it was showing, with the new length around it.
            const Range after = chart_range(static_cast<int>(chart), session);
            const double span = after.to - after.from;
            set_window(static_cast<int>(chart), (before.from + before.to) / 2 - span / 2, span, session);
            moved(static_cast<int>(chart), session);
        }
        update_ranges(session);
    } else if (in(id::kTimeBaseFirst, std::size(kTimeBases))) {
        settings_.time_base = command - id::kTimeBaseFirst;
        span_ = kTimeBases[settings_.time_base];
        if (settings_.sync) {
            go_live();
        } else {
            live_ = true;
            for (std::size_t i = 0; i < settings_.charts.size(); ++i) {
                TimeView& time = settings_.charts.time(i);
                if (!time.own()) time.live = true;
            }
        }
    } else if (in(id::kScopeFirst, 3)) {
        scope_ = command - id::kScopeFirst;
    } else if (in(id::kIntervalFirst, std::size(kIntervals))) {
        settings_.csv_interval = command - id::kIntervalFirst;
    } else if (in(id::kTabFirst, 2)) {
        results_tab_ = command - id::kTabFirst;
    } else if (command == id::kAddSection) {
        begin_section();
    } else if (command == id::kAddNote) {
        // In the selection, else under the pointer, else at the latest reading.
        const int over = pointer_ ? chart_under_plot(pointer_->x, pointer_->y) : -1;
        const bool fresh = selection_ && toolbar_chart_ >= 0;
        const int chart = fresh ? toolbar_chart_ : std::max(over, 0);
        if (static_cast<std::size_t>(chart) < plots_.size() && !session.history().empty()) {
            const D2D1_RECT_F& plot = plots_[static_cast<std::size_t>(chart)];
            double time = seconds_of(session.history().back());
            float y = plot.top + (plot.bottom - plot.top) * 0.4f;
            if (fresh) {
                time = (selection_->from + selection_->to) / 2;
            } else if (over >= 0) {
                time = to_time(over, pointer_->x);
                y = pointer_->y;
            }
            begin_note(chart, time, y, session);
        }
    } else {
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- input

int Dashboard::chart_under_plot(float x, float y) const {
    for (std::size_t i = 0; i < plots_.size(); ++i) {
        if (contains(plots_[i], x, y)) return static_cast<int>(i);
    }
    return -1;
}

double Dashboard::to_time(int chart, float x) const {
    const auto i = static_cast<std::size_t>(chart);
    if (chart < 0 || i >= plots_.size() || i >= ranges_.size()) return 0;
    const D2D1_RECT_F& plot = plots_[i];
    const Range& range = ranges_[i];
    return range.from + (x - plot.left) / (plot.right - plot.left) * (range.to - range.from);
}

int Dashboard::mouse_down(float x, float y, const Session& session) {
    cancel_drag();
    pointer_ = D2D1::Point2F(x, y);
    press_ = *pointer_;
    focus_ = {};
    notice_.clear();
    if (const Hit* hit = hit_at(x, y)) {
        if (!hit->enabled) return id::kNone;
        const Target target = hit->target;
        const auto place = static_cast<std::size_t>(std::max(target.metric, 0));
        if (target.command == id::kStepSlider) {
            grabbed_chain_ = panel_chain();
            picked_ = static_cast<std::size_t>(target.chart);
            grabbed_ = target;
            drag_ = Drag::Slider;
            slide(x);
            return id::kNone;
        }
        if (target.command == id::kStepHeader) {
            // Opened on letting go: opening it now would move the cards away
            // from under a drag.
            dragged_step_ = static_cast<std::size_t>(target.chart);
            grabbed_chain_ = panel_chain();
            grabbed_ = target;
            drag_ = Drag::Step;
            return id::kNone;
        }
        if (press_step(target)) return id::kFilterChanged;
        if (target.command == id::kStepKind) menu_step_ = target.chart;
        if (target.command == id::kChartFilter) {
            active_ = target.chart;
            open_panel(true);
            return id::kFilterChanged;
        }
        if (target.command == id::kNoteItem && place < annotations_.notes().size()) {
            drag_ = Drag::Note;
            grabbed_ = target;
            grabbed_note_ = annotations_.notes()[place];
            lit_note_ = place;
            grab_offset_ = to_time(target.chart, x) - grabbed_note_.time;
            return id::kNone;
        }
        if (target.command == id::kSectionEdge && place / 2 < annotations_.sections().size()) {
            drag_ = Drag::Edge;
            grabbed_ = target;
            const Section& section = annotations_.sections()[place / 2];
            grabbed_edge_ = place % 2 ? section.to : section.from;
            return id::kNone;
        }
        if (target.command == id::kSectionTag || target.command == id::kSectionRow) {
            select_section(place, session);
            return id::kNone;
        }
        if (target.command == id::kNoteRow && place < annotations_.notes().size()) {
            lit_note_ = place;
            const double t = annotations_.notes()[place].time;
            show_time({t, t}, session);
            return id::kNone;
        }
        if (target.command == id::kChannel || target.command == id::kChip) {
            drag_ = target.command == id::kChannel ? Drag::Channel : Drag::Chip;
            grabbed_ = target;
            return id::kNone;
        }
        if (target.command == id::kCloseChart) {
            settings_.charts.close(static_cast<std::size_t>(target.chart));
            marked_chart_ = marked_metric_ = -1;
            if (target.chart < active_) --active_;
            if (target.chart < driver_) --driver_;
            return id::kLayoutChanged;
        }
        if (target.command == id::kTimelineLane) {
            active_ = target.chart;
            return id::kNone;
        }
        if (target.command == id::kTimeline || target.command == id::kTimelineBox ||
            target.command == id::kTimelineEdge) {
            Range now = chart_range(active_, session);
            if (target.command == id::kTimeline) {
                // A click beside the box brings it there.
                const Range full = full_range(session);
                const double at = full.from + (x - track_.left) / (track_.right - track_.left) * (full.to - full.from);
                const double span = now.to - now.from;
                set_window(active_, at - span / 2, span, session);
                moved(active_, session);
                now = chart_range(active_, session);
            }
            drag_ = target.command != id::kTimelineEdge ? Drag::Window
                    : target.metric == 0                ? Drag::WindowLeft
                                                        : Drag::WindowRight;
            press_from_ = now.from;
            press_to_ = now.to;
            return id::kNone;
        }
        if (target.command == id::kChartTimeMenu) menu_chart_ = target.chart;
        return target.command;
    }
    lit_note_.reset();
    if (contains(panel_, x, y)) return id::kNone;
    // A click on a chart, its header included, chooses whose window the timeline shows.
    for (std::size_t i = 0; i < boxes_.size(); ++i) {
        if (contains(boxes_[i], x, y)) active_ = static_cast<int>(i);
    }
    if (const int chart = chart_under_plot(x, y); chart >= 0 && !session.history().empty()) {
        toolbar_chart_ = -1;
        drag_ = Drag::Select;
        press_chart_ = chart;
        press_time_ = to_time(chart, x);
    }
    return id::kNone;
}

void Dashboard::right_down(float x, float y) {
    cancel_drag();
    pointer_ = D2D1::Point2F(x, y);
    press_ = *pointer_;
    if (const int chart = chart_under_plot(x, y); chart >= 0) {
        drag_ = Drag::Pan;
        press_chart_ = chart;
        press_from_ = chart_time(static_cast<std::size_t>(chart)).from;
    }
}

void Dashboard::mouse_move(float x, float y, const Session& session) {
    pointer_ = D2D1::Point2F(x, y);
    if (drag_ == Drag::None) return;
    moved_ |= std::hypot(x - press_.x, y - press_.y) > 4;
    if (drag_ == Drag::Slider) {
        slide(x);
        return;
    }
    if (drag_ == Drag::Step) {
        // A card passes its neighbour when the pointer passes that one's middle.
        const std::size_t at = dragged_step_;
        if (!moved_ || at >= cards_.size()) return;
        const auto middle = [this](std::size_t i) { return (cards_[i].top + cards_[i].bottom) / 2; };
        std::size_t to = at;
        if (at > 0 && y < middle(at - 1)) to = at - 1;
        if (at + 1 < cards_.size() && y > middle(at + 1)) to = at + 1;
        if (to != at && std::max(to, at) < panel_chain().size()) {
            FilterChain& chain = edit_chain();
            std::swap(chain[to], chain[at]);
            // The open card stays the one that was open.
            if (picked_ == at) {
                picked_ = to;
            } else if (picked_ == to) {
                picked_ = at;
            }
            dragged_step_ = to;
            cards_.clear();  // drawn anew before the next move counts
        }
        return;
    }
    if (moved_ && drag_ == Drag::Note) {
        // The note follows the pointer: its moment, its height and its chart.
        const int over = chart_under_plot(x, y);
        const int to = over >= 0 ? over : grabbed_.chart;
        const History& h = session.history();
        if (!lit_note_ || static_cast<std::size_t>(to) >= plots_.size() || h.empty()) return;
        const D2D1_RECT_F& plot = plots_[static_cast<std::size_t>(to)];
        um::Note note = grabbed_note_;
        note.time = std::clamp(to_time(to, x) - grab_offset_, seconds_of(h.front()), seconds_of(h.back()));
        note.level = std::clamp((y - 11 - plot.top) / std::max(1.0f, plot.bottom - plot.top - 22), 0.0f, 1.0f);
        note.chart = to;
        if (!settings_.charts.contains(static_cast<std::size_t>(to), note.metric)) {
            note.metric = nearest_metric(static_cast<std::size_t>(to), note.time, y, session);
        }
        lit_note_ = annotations_.change_note(*lit_note_, note);
        return;
    }
    if (moved_ && drag_ == Drag::Edge) {
        const auto place = static_cast<std::size_t>(grabbed_.metric);
        const auto i = place / 2;
        const bool end = place % 2 != 0;
        const auto at = static_cast<std::size_t>(grabbed_.chart);
        const auto& sections = annotations_.sections();
        if (at >= plots_.size() || i >= sections.size()) return;
        double t = to_time(grabbed_.chart, x);
        // Snaps to a neighbour close by.
        const double reach =
            6 * (ranges_[at].to - ranges_[at].from) / (plots_[at].right - plots_[at].left);
        if (end && i + 1 < sections.size() && std::abs(t - sections[i + 1].from) < reach) t = sections[i + 1].from;
        if (!end && i > 0 && std::abs(t - sections[i - 1].to) < reach) t = sections[i - 1].to;
        annotations_.move_edge(i, end, t);
        return;
    }
    if (drag_ == Drag::Window || drag_ == Drag::WindowLeft || drag_ == Drag::WindowRight) {
        if (!moved_ || track_.right <= track_.left || session.history().empty()) return;
        const Range full = full_range(session);
        const double shift = (x - press_.x) / (track_.right - track_.left) * (full.to - full.from);
        const double span = press_to_ - press_from_;
        if (drag_ == Drag::Window) {
            set_window(active_, press_from_ + shift, span, session);
        } else if (drag_ == Drag::WindowLeft) {
            const double from = std::clamp(press_from_ + shift, std::min(full.from, press_from_), press_to_ - 10);
            set_window(active_, from, press_to_ - from, session);
        } else {
            const double to = std::clamp(press_to_ + shift, press_from_ + 10, std::max(full.to, press_to_));
            set_window(active_, press_from_, to - press_from_, session);
        }
        moved(active_, session);
        return;
    }
    const auto chart = static_cast<std::size_t>(press_chart_);
    if (!moved_ || chart >= plots_.size() || chart >= ranges_.size()) return;
    const D2D1_RECT_F& plot = plots_[chart];
    const Range range = ranges_[chart];
    if (drag_ == Drag::Select) {
        const double t = std::clamp(to_time(press_chart_, x), range.from, range.to);
        selection_ = Range{std::min(press_time_, t), std::max(press_time_, t)};
        scope_ = 1;
    } else if (drag_ == Drag::Pan) {
        const double span = range.to - range.from;
        set_window(press_chart_, press_from_ + (press_.x - x) / (plot.right - plot.left) * span, span, session);
        moved(press_chart_, session);
    }
}

int Dashboard::mouse_up(float x, float y) {
    pointer_ = D2D1::Point2F(x, y);
    const Drag drag = drag_;
    const bool moved = moved_;
    const Target grabbed = grabbed_;
    const int over = drop_target(x, y);
    cancel_drag();

    ChartLayout& layout = settings_.charts;
    bool changed = false;
    if (drag == Drag::Step && !moved) picked_ = static_cast<std::size_t>(grabbed.chart);
    if (drag == Drag::Slider || drag == Drag::Step) return id::kLayoutChanged;
    if (drag == Drag::Select && !moved) {
        // A plain click removes the selection.
        selection_.reset();
        if (scope_ == 1) scope_ = 0;
    } else if (drag == Drag::Select) {
        toolbar_chart_ = press_chart_;
    } else if (drag == Drag::Channel && moved && over >= 0) {
        const auto metric = static_cast<Metric>(grabbed.metric);
        changed = over == static_cast<int>(layout.size()) ? layout.add_new(metric)
                                                          : layout.add(static_cast<std::size_t>(over), metric);
    } else if (drag == Drag::Channel && moved && over == kOnRemove) {
        const auto metric = static_cast<Metric>(grabbed.metric);
        // From the last chart back: one left empty closes and moves those after it.
        for (std::size_t c = layout.size(); c > 0; --c) changed |= layout.remove(c - 1, metric);
        if (changed) marked_chart_ = marked_metric_ = -1;
    } else if (drag == Drag::Chip) {
        const auto metric = static_cast<Metric>(grabbed.metric);
        const auto from = static_cast<std::size_t>(grabbed.chart);
        if (!moved) {
            toggle_marks(grabbed.chart, grabbed.metric);
        } else if (over < 0) {
            changed = layout.remove(from, metric);
        } else {
            changed = layout.move(from, metric, static_cast<std::size_t>(over));
        }
        if (changed) marked_chart_ = marked_metric_ = -1;
    }
    return changed ? id::kLayoutChanged : id::kNone;
}

Target Dashboard::right_up(float x, float y) {
    const bool scrolled = drag_ == Drag::Pan && moved_;
    cancel_drag();
    if (scrolled) return {};
    const Hit* hit = hit_at(x, y);
    if (hit) {
        const int command = hit->target.command;
        const bool has_menu = command == id::kChannel || command == id::kChip || command == id::kNoteItem ||
                              command == id::kNoteRow || command == id::kSectionTag || command == id::kSectionRow;
        if (has_menu) return hit->target;
        if (command != id::kSectionEdge) return {};
    }
    const int chart = chart_under_plot(x, y);
    if (chart < 0) return {};
    return {id::kPlot, chart, -1, D2D1::RectF(x, y, x, y)};
}

void Dashboard::cancel_drag() {
    drag_ = Drag::None;
    moved_ = false;
}

void Dashboard::abort_drag() {
    if (drag_ == Drag::Slider || (drag_ == Drag::Step && moved_)) {
        if (grabbed_chain_ != panel_chain()) edit_chain() = grabbed_chain_;
    } else if (drag_ == Drag::Note && moved_ && lit_note_) {
        lit_note_ = annotations_.change_note(*lit_note_, grabbed_note_);
    } else if (drag_ == Drag::Edge && moved_) {
        const auto place = static_cast<std::size_t>(grabbed_.metric);
        annotations_.move_edge(place / 2, place % 2 != 0, grabbed_edge_);
    }
    cancel_drag();
}

void Dashboard::mouse_leave() {
    if (drag_ == Drag::None) pointer_.reset();
}

Pointer Dashboard::pointer() const {
    if (drag_ == Drag::Pan && moved_) return Pointer::Move;
    if (drag_ == Drag::Note) return moved_ ? Pointer::Move : Pointer::Hand;
    if (drag_ == Drag::Edge || drag_ == Drag::WindowLeft || drag_ == Drag::WindowRight) return Pointer::Resize;
    if (drag_ == Drag::Window) return Pointer::Move;
    if (drag_ == Drag::Channel || drag_ == Drag::Chip) return Pointer::Hand;
    if (drag_ == Drag::Slider) return Pointer::Resize;
    if (drag_ == Drag::Step) return moved_ ? Pointer::Move : Pointer::Hand;
    if (!pointer_) return Pointer::Arrow;
    if (const Hit* hit = hit_at(pointer_->x, pointer_->y)) {
        const int command = hit->target.command;
        if (command == id::kSectionEdge || command == id::kTimelineEdge || command == id::kStepSlider) {
            return Pointer::Resize;
        }
        if (command == id::kStepHeader) return Pointer::Hand;
        const bool held = command == id::kChannel || command == id::kChip || command == id::kNoteItem ||
                          command == id::kNoteRow || command == id::kSectionTag || command == id::kSectionRow ||
                          command == id::kTimeline || command == id::kTimelineBox || command == id::kTimelineLane;
        return held ? Pointer::Hand : Pointer::Arrow;
    }
    return chart_under_plot(pointer_->x, pointer_->y) >= 0 ? Pointer::Cross : Pointer::Arrow;
}

void Dashboard::mouse_wheel(float x, float y, int delta, bool zooming, const Session& session) {
    if (contains(panel_, x, y)) {
        // Over a slider or its number it turns that value, elsewhere it scrolls.
        const Hit* hit = hit_at(x, y);
        if (hit && hit->enabled && (hit->target.command == id::kStepSlider || hit->target.command == id::kStepValue) &&
            hit->target.metric < static_cast<int>(FilterStep::kValues)) {
            nudge(static_cast<std::size_t>(hit->target.chart), static_cast<std::size_t>(hit->target.metric),
                  delta > 0 ? 1 : -1);
        } else {
            panel_scroll_ = std::clamp(panel_scroll_ - delta / 120.0f * 40, 0.0f, panel_overflow_);
        }
        return;
    }
    if (contains(list_, x, y)) {
        list_scroll_ = std::clamp(list_scroll_ - delta / 120.0f * 40, 0.0f, list_overflow_);
        return;
    }
    if (contains(list_area_, x, y)) {
        // Sections on the left, notes on the right.
        std::size_t& first = x < list_split_ ? first_section_ : first_note_;
        if (delta < 0) ++first;
        if (delta > 0 && first) --first;
        return;
    }
    int chart = chart_under_plot(x, y);
    const bool timeline = chart < 0 && contains(track_, x, y);
    if (timeline) chart = active_;
    if (session.history().empty() || chart < 0 || chart >= static_cast<int>(settings_.charts.size())) return;
    const Range now = chart_range(chart, session);
    const double span = now.to - now.from;
    if (zooming) {
        const double anchor = timeline ? (now.from + now.to) / 2 : to_time(chart, x);
        zoom(chart, std::pow(0.8, delta / 120.0), anchor, session);
    } else {
        set_window(chart, now.from - span / 10 * (delta / 120.0), span, session);
        moved(chart, session);
    }
}

int Dashboard::key(UINT virtual_key, bool shift, const Session& session) {
    const auto move_by = [&](double tenths) {
        const std::vector<int> views = keyed_views();
        for (const int view : views) {
            const Range now = chart_range(view, session);
            const double span = now.to - now.from;
            set_window(view, now.from + span / 10 * tenths, span, session);
        }
        if (views.size() == 1) moved(views.front(), session);
        update_ranges(session);
    };
    const auto zoom_by = [&](double factor) {
        const int chosen = active_;
        const std::vector<int> views = keyed_views();
        for (const int view : views) zoom(view, factor, chart_range(view, session).to, session);
        if (views.size() > 1) active_ = driver_ = chosen;
    };
    const auto same = [this](const Target& t) {
        return t.command == focus_.command && t.chart == focus_.chart && t.metric == focus_.metric;
    };
    if (virtual_key == VK_TAB) {
        std::vector<Target> order;
        for (const Hit& hit : hits_) {
            const int c = hit.target.command;
            // Edges and the timeline are for the pointer; the arrow keys scroll.
            const bool pointed_only = c == id::kSectionEdge || (c >= id::kTimeline && c <= id::kTimelineLane);
            if (hit.enabled && !pointed_only) order.push_back(hit.target);
        }
        if (order.empty()) return id::kNone;
        const auto at = std::find_if(order.begin(), order.end(), same);
        std::size_t next = shift ? order.size() - 1 : 0;
        if (at != order.end()) {
            const auto index = static_cast<std::size_t>(at - order.begin());
            next = (index + (shift ? order.size() - 1 : 1)) % order.size();
        }
        focus_ = order[next];
    } else if (virtual_key == VK_RETURN || virtual_key == VK_SPACE || virtual_key == VK_APPS) {
        if (focus_.command == id::kStepHeader) {
            picked_ = static_cast<std::size_t>(focus_.chart);
            return id::kFilterChanged;
        }
        if (virtual_key != VK_APPS && press_step(focus_)) return id::kFilterChanged;
        if (focus_.command == id::kStepKind) menu_step_ = focus_.chart;
        if (focus_.command == id::kChartFilter) {
            active_ = focus_.chart;
            open_panel(true);
            return id::kFilterChanged;
        }
        if (focus_.command == id::kChannel || focus_.command == id::kChip || focus_.command == id::kNoteItem ||
            focus_.command == id::kNoteRow || focus_.command == id::kSectionTag ||
            focus_.command == id::kSectionRow) {
            return id::kContextMenu;
        }
        if (focus_.command == id::kCloseChart) {
            settings_.charts.close(static_cast<std::size_t>(focus_.chart));
            focus_ = {};
            return id::kLayoutChanged;
        }
        if (focus_.command == id::kChartTimeMenu) menu_chart_ = focus_.chart;
        return virtual_key == VK_APPS ? id::kNone : focus_.command;
    } else if (virtual_key == VK_DELETE) {
        const auto place = static_cast<std::size_t>(std::max(focus_.metric, 0));
        if (focus_.command == id::kStepHeader) {
            press_step({id::kStepRemove, focus_.chart, -1, {}});
            focus_ = {};
            return id::kFilterChanged;
        }
        if (focus_.command == id::kNoteItem || focus_.command == id::kNoteRow) {
            remove_note(place);
            focus_ = {};
        } else if (focus_.command == id::kSectionTag || focus_.command == id::kSectionRow) {
            remove_section(place);
            focus_ = {};
        } else if (focus_.command == id::kChip &&
            settings_.charts.remove(static_cast<std::size_t>(focus_.chart), static_cast<Metric>(focus_.metric))) {
            focus_ = {};
            return id::kLayoutChanged;
        }
    } else if (virtual_key == VK_ESCAPE) {
        if (drag_ != Drag::None) {
            abort_drag();
        } else if (focus_.command != id::kNone) {
            focus_ = {};
        } else if (panel_open_) {
            return id::kPanelClose;
        } else {
            selection_.reset();
            if (scope_ == 1) scope_ = 0;
        }
    } else if ((virtual_key == VK_LEFT || virtual_key == VK_RIGHT) && focus_.command == id::kStepSlider) {
        nudge(static_cast<std::size_t>(focus_.chart), static_cast<std::size_t>(focus_.metric),
              virtual_key == VK_LEFT ? -1 : 1);
        return id::kFilterChanged;
    } else if (virtual_key == VK_LEFT) {
        move_by(-1);
    } else if (virtual_key == VK_RIGHT) {
        move_by(1);
    } else if (virtual_key == VK_OEM_PLUS || virtual_key == VK_ADD) {
        zoom_by(0.8);
    } else if (virtual_key == VK_OEM_MINUS || virtual_key == VK_SUBTRACT) {
        zoom_by(1.25);
    } else if (virtual_key == 'L') {
        return id::kLive;
    } else if (virtual_key == 'Y') {
        return id::kSync;
    } else if (virtual_key == 'N') {
        return id::kAddNote;
    } else if (virtual_key == 'S') {
        return id::kAddSection;
    } else if (virtual_key == 'F') {
        return id::kFilterMenu;
    } else if (virtual_key >= '1' && virtual_key < '1' + std::size(kTimeBases)) {
        return id::kTimeBaseFirst + static_cast<int>(virtual_key - '1');
    }
    return id::kNone;
}

}  // namespace um::ui
