// The panel that builds a chain of filters: its cards, sliders and presets, and
// what the chain does to a load step.
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <format>

#include "dashboard.h"
#include "format.h"

namespace um::ui {
namespace {

constexpr float kHead = 40.0f;  // the top line of a card
constexpr float kRow = 32.0f;   // one value of a filter
constexpr float kFoot = 6.0f;

bool is_seconds(Filter kind, std::size_t value) { return value == 0 && kind != Filter::Kalman && kind != Filter::Off; }
bool is_percent(Filter kind, std::size_t value) {
    return value == 1 && (kind == Filter::Fir || kind == Filter::Fft);
}
bool is_ratio(Filter kind, std::size_t value) { return value == 1 && kind == Filter::Kalman; }
// Values that span orders of magnitude get a slider with even steps in between.
bool is_logarithmic(Filter kind, std::size_t value) { return is_seconds(kind, value) || is_ratio(kind, value); }

// The nearest value the sliders offer.
double rounded(Filter kind, std::size_t value, double v) {
    if (is_ratio(kind, value)) {
        const double unit = std::pow(10.0, std::floor(std::log10(v)) - 1);
        return std::round(v / unit) * unit;
    }
    if (is_seconds(kind, value)) return kind == Filter::Exponential && v < 10 ? std::round(v * 2) / 2 : std::round(v);
    if (is_percent(kind, value)) return std::round(v);
    return std::round(v * 10) / 10;
}

std::wstring value_text(Filter kind, std::size_t value, double v) {
    if (is_seconds(kind, value)) return std::format(L"{:g} s", std::round(v * 100) / 100);
    if (is_percent(kind, value)) return std::format(L"{:g} %", std::round(v));
    if (is_ratio(kind, value)) return std::format(L"{:.2g}", v);
    return std::format(L"{:.1f} \u03C3", v);
}

double slider_place(const ValueRange& range, bool logarithmic, double v) {
    const double at = logarithmic ? std::log(v / range.low) / std::log(range.high / range.low)
                                  : (v - range.low) / (range.high - range.low);
    return std::clamp(at, 0.0, 1.0);
}

// The settings of a step in a few words, for a closed card.
std::wstring summary_of(const FilterStep& step) {
    const auto first = [&] { return value_text(step.kind, 0, step.value[0]); };
    switch (step.kind) {
        case Filter::Spikes: return first() + L", " + value_text(step.kind, 1, step.value[1]);
        case Filter::Average: return first() + (step.value[1] > 0 ? L", centred" : L", trailing");
        case Filter::Exponential: return L"\u03C4 " + first();
        case Filter::SavitzkyGolay: return first() + (step.value[1] > 0 ? L", order 4" : L", order 2");
        case Filter::Fir:
        case Filter::Fft: return first() + L", " + value_text(step.kind, 1, step.value[1]);
        case Filter::Kalman: return step.value[0] > 0 ? L"manual" : L"auto";
        default: return L"";
    }
}

struct Row {
    const wchar_t* label;
    std::size_t value;
    const wchar_t* first = nullptr;  // the two keys of a choice
    const wchar_t* second = nullptr;
};

std::vector<Row> rows_of(Filter kind) {
    switch (kind) {
        case Filter::Spikes: return {{L"Window", 0}, {L"Threshold", 1}};
        case Filter::Average: return {{L"Window", 0}, {L"Position", 1, L"Trailing", L"Centred"}};
        case Filter::Exponential: return {{L"Time const. \u03C4", 0}, {L"Same as \u03B1", kAlpha}};
        case Filter::SavitzkyGolay: return {{L"Window", 0}, {L"Order", 1, L"2", L"4"}};
        case Filter::Fir:
            return {{L"Cut-off period", 0}, {L"Transition", 1}, {L"Window", 2, L"Hamming", L"Blackman"}};
        case Filter::Fft: return {{L"Cut-off period", 0}, {L"Roll-off", 1}};
        case Filter::Kalman: return {{L"Tuning", 0, L"Auto", L"Manual"}, {L"Responsiveness", 1}, {L"Step detect", 2}};
        default: return {};
    }
}

std::wstring lag_text(const FilterStep& step, const KalmanTuning& tuning) {
    const double lag = filter_lag(step, tuning);
    if (lag < 0.5) return L"no lag";
    return std::format(L"lags {:.0f} s", lag);
}

}  // namespace

const std::vector<FilterPreset>& built_in_presets() {
    static const std::vector<FilterPreset> presets = [] {
        const auto step = [](Filter kind, double first) {
            FilterStep s = make_step(kind);
            s.value[0] = first;
            return s;
        };
        FilterStep centred = step(Filter::Average, 30);
        centred.value[1] = 1;
        return std::vector<FilterPreset>{
            {L"Remove spikes", {step(Filter::Spikes, 5)}},
            {L"Calm", {step(Filter::Spikes, 5), centred}},
            {L"Noisy load", {step(Filter::Spikes, 5), step(Filter::SavitzkyGolay, 21)}},
            {L"Slow trend", {step(Filter::Fir, 120)}},
        };
    }();
    return presets;
}

const wchar_t* filter_name(Filter kind) {
    constexpr const wchar_t* names[] = {L"Off",          L"Moving average", L"Exponential", L"Savitzky\u2013Golay",
                                        L"Low-pass FIR", L"Low-pass FFT",   L"Kalman",      L"Spike removal"};
    static_assert(std::size(names) == static_cast<std::size_t>(Filter::Count));
    return names[static_cast<std::size_t>(kind)];
}

std::wstring chain_label(const FilterChain& chain) {
    constexpr const wchar_t* names[] = {L"Off", L"SMA", L"EMA", L"S\u2013G", L"FIR", L"FFT", L"Kalman", L"Spikes"};
    static_assert(std::size(names) == static_cast<std::size_t>(Filter::Count));
    const FilterStep* only = nullptr;
    int on = 0;
    for (const FilterStep& step : chain) {
        if (!step.on) continue;
        only = &step;
        ++on;
    }
    if (!on) return L"Off";
    if (on > 1) return std::format(L"{} filters", on);
    std::wstring label = names[static_cast<std::size_t>(only->kind)];
    if (only->kind != Filter::Kalman) label += L" " + value_text(only->kind, 0, only->value[0]);
    return label;
}

const FilterChain& Dashboard::chain_of(int chart) const {
    if (chart >= 0 && chart < static_cast<int>(settings_.charts.size())) {
        if (const auto& own = settings_.charts.filters(static_cast<std::size_t>(chart))) return *own;
    }
    return settings_.filters;
}

std::wstring Dashboard::filter_text(const FilterChain& chain) const {
    constexpr const wchar_t* names[] = {L"",          L"moving average", L"exponential average", L"Savitzky\u2013Golay",
                                        L"low-pass FIR", L"low-pass FFT", L"Kalman",             L"spike removal"};
    std::wstring text;
    for (const FilterStep& step : chain) {
        if (!step.on) continue;
        if (!text.empty()) text += L", then ";
        text += names[static_cast<std::size_t>(step.kind)];
        if (step.kind != Filter::Kalman) text += L" " + value_text(step.kind, 0, step.value[0]);
    }
    return text;
}

const FilterChain& Dashboard::panel_chain() const { return chain_of(panel_tab_chart_ ? active_ : -1); }

std::vector<std::wstring> Dashboard::preset_names() const {
    std::vector<std::wstring> names;
    for (const FilterPreset& p : built_in_presets()) names.push_back(p.name);
    for (const FilterPreset& p : settings_.presets) names.push_back(p.name);
    return names;
}

bool Dashboard::panel_own() const {
    return panel_tab_chart_ && active_ >= 0 && active_ < static_cast<int>(settings_.charts.size()) &&
           settings_.charts.filters(static_cast<std::size_t>(active_)).has_value();
}

FilterChain& Dashboard::edit_chain() {
    if (panel_tab_chart_ && active_ >= 0 && active_ < static_cast<int>(settings_.charts.size())) {
        auto& own = settings_.charts.filters(static_cast<std::size_t>(active_));
        if (!own) own = settings_.filters;
        return *own;
    }
    return settings_.filters;
}

void Dashboard::open_panel(bool chart_tab) {
    panel_open_ = true;
    panel_tab_chart_ = chart_tab;
    panel_scroll_ = 0;
    picked_ = 0;
}

int Dashboard::inspected_chart() const {
    const int charts = static_cast<int>(settings_.charts.size());
    if (!panel_open_ || !charts) return -1;
    const int chosen = std::clamp(active_, 0, charts - 1);
    if (panel_tab_chart_ || !settings_.charts.filters(static_cast<std::size_t>(chosen))) return chosen;
    for (int i = 0; i < charts; ++i) {
        if (!settings_.charts.filters(static_cast<std::size_t>(i))) return i;
    }
    return -1;
}

Metric Dashboard::inspected_metric(std::size_t chart) const {
    if (marked_chart_ == static_cast<int>(chart)) return static_cast<Metric>(marked_metric_);
    if (chart < settings_.charts.size()) return settings_.charts.charts()[chart].front();
    return Metric::Current;
}

// ---------------------------------------------------------------- changes

bool Dashboard::panel_command(int command, const Session&) {
    const auto in = [command](int first, std::size_t count) {
        return command >= first && command < first + static_cast<int>(count);
    };
    if (command == id::kFilterMenu) {
        if (panel_open_) {
            panel_open_ = false;
        } else {
            open_panel(false);
        }
    } else if (command == id::kPanelClose) {
        panel_open_ = false;
    } else if (command == id::kPanelAll || command == id::kPanelChart) {
        panel_tab_chart_ = command == id::kPanelChart;
        picked_ = 0;
        panel_scroll_ = 0;
    } else if (command == id::kPresetSave) {
        if (const auto r = rect_of(id::kPresetSave); r && !panel_chain().empty()) {
            Editing editing;
            editing.kind = Editing::Kind::Preset;
            editing.box = D2D1::RectF(r->right - 210, r->bottom + 4, r->right, r->bottom + 30);
            editing.text = L"My filters";
            editing_ = editing;
        }
    } else if (command == id::kChainClear) {
        if (!panel_chain().empty()) edit_chain().clear();
        picked_ = 0;
    } else if (command == id::kChainFollow) {
        if (panel_own()) settings_.charts.filters(static_cast<std::size_t>(active_)).reset();
        picked_ = 0;
    } else if (command == id::kFilterChanged) {
        // Already done; the window remembers it and shows a text box if asked.
    } else if (in(id::kAddStepFirst, static_cast<std::size_t>(Filter::Count))) {
        const auto kind = static_cast<Filter>(command - id::kAddStepFirst);
        if (kind != Filter::Off && panel_chain().size() < kMaxSteps) {
            FilterChain& chain = edit_chain();
            chain.push_back(make_step(kind));
            picked_ = chain.size() - 1;
        }
    } else if (in(id::kSetKindFirst, static_cast<std::size_t>(Filter::Count))) {
        const auto kind = static_cast<Filter>(command - id::kSetKindFirst);
        const auto at = static_cast<std::size_t>(menu_step_);
        if (kind != Filter::Off && at < panel_chain().size() && panel_chain()[at].kind != kind) {
            FilterStep& step = edit_chain()[at];
            const FilterStep before = step;
            step = make_step(kind);
            step.on = before.on;
            // The time goes along where both filters have one.
            if (is_seconds(before.kind, 0) && is_seconds(kind, 0)) {
                const ValueRange range = value_range(kind, 0);
                step.value[0] = std::clamp(before.value[0], range.low, range.high);
            }
            picked_ = at;
        }
    } else if (in(id::kPresetFirst, built_in_presets().size() + settings_.presets.size())) {
        const auto i = static_cast<std::size_t>(command - id::kPresetFirst);
        const std::size_t own = built_in_presets().size();
        edit_chain() = i < own ? built_in_presets()[i].chain : settings_.presets[i - own].chain;
        picked_ = 0;
    } else if (in(id::kPresetDeleteFirst, settings_.presets.size())) {
        settings_.presets.erase(settings_.presets.begin() + (command - id::kPresetDeleteFirst));
    } else if (in(id::kFilterFirst, static_cast<std::size_t>(Filter::Count))) {
        const auto kind = static_cast<Filter>(command - id::kFilterFirst);
        settings_.filters.clear();
        if (kind != Filter::Off) settings_.filters.push_back(make_step(kind));
        picked_ = 0;
    } else {
        return false;
    }
    return true;
}

bool Dashboard::press_step(const Target& target) {
    const auto at = static_cast<std::size_t>(std::max(target.chart, 0));
    const int command = target.command;
    const bool part = command == id::kStepSwitch || command == id::kStepRemove || command == id::kStepValue ||
                      command == id::kStepOption || command == id::kStepOption + 1;
    if (!part || at >= panel_chain().size()) return false;

    if (command == id::kStepSwitch) {
        FilterStep& step = edit_chain()[at];
        step.on = !step.on;
    } else if (command == id::kStepRemove) {
        FilterChain& chain = edit_chain();
        chain.erase(chain.begin() + static_cast<std::ptrdiff_t>(at));
        if (picked_ > at) --picked_;
        picked_ = chain.empty() ? 0 : std::min(picked_, chain.size() - 1);
    } else if (command == id::kStepValue) {
        const FilterStep& step = panel_chain()[at];
        const auto value = static_cast<std::size_t>(target.metric);
        Editing editing;
        editing.kind = Editing::Kind::Value;
        editing.index = at;
        editing.value = value;
        editing.box = target.rect;
        editing.text = value == kAlpha ? std::format(L"{:.3f}", -std::expm1(-1 / step.value[0]))
                       : is_ratio(step.kind, value)
                           ? std::format(L"{:.4g}", step.value[value])
                           : std::format(L"{:g}", std::round(step.value[value] * 100) / 100);
        editing_ = editing;
    } else {
        const int choice = command - id::kStepOption;
        const auto value = static_cast<std::size_t>(target.metric);
        FilterStep& step = edit_chain()[at];
        step.value[value] = choice;
    }
    return true;
}

void Dashboard::set_value(std::size_t step, std::size_t value, double to) {
    const FilterChain& chain = panel_chain();
    if (step >= chain.size() || value >= value_count(chain[step].kind)) return;
    const ValueRange range = value_range(chain[step].kind, value);
    to = std::clamp(to, range.low, range.high);
    if (range.choice) to = std::round(to);
    // Only a real change gives a chart its own chain.
    if (to != chain[step].value[value]) edit_chain()[step].value[value] = to;
}

void Dashboard::slide(float x) {
    const auto step = static_cast<std::size_t>(std::max(grabbed_.chart, 0));
    const auto value = static_cast<std::size_t>(std::max(grabbed_.metric, 0));
    const FilterChain& chain = panel_chain();
    const D2D1_RECT_F& track = grabbed_.rect;
    if (step >= chain.size() || value >= value_count(chain[step].kind) || track.right <= track.left) return;
    const Filter kind = chain[step].kind;
    const ValueRange range = value_range(kind, value);
    const double at = std::clamp((x - track.left) / (track.right - track.left), 0.0f, 1.0f);
    const double to = is_logarithmic(kind, value) ? range.low * std::pow(range.high / range.low, at)
                                                  : range.low + (range.high - range.low) * at;
    set_value(step, value, rounded(kind, value, to));
}

void Dashboard::nudge(std::size_t step, std::size_t value, int notches) {
    const FilterChain& chain = panel_chain();
    if (step >= chain.size() || value >= value_count(chain[step].kind)) return;
    const Filter kind = chain[step].kind;
    if (value_range(kind, value).choice) return;
    const double now = chain[step].value[value];
    const double unit = is_percent(kind, value)                       ? 5.0
                        : is_seconds(kind, value)                     ? (kind == Filter::Exponential && now < 10 ? 0.5 : 1.0)
                        : is_ratio(kind, value) ? std::pow(10.0, std::floor(std::log10(now)) - 1)
                                                                      : 0.1;
    double to = is_logarithmic(kind, value) ? rounded(kind, value, now * std::pow(1.1, notches)) : now;
    // At least one unit, so that the wheel never sticks.
    if (std::abs(to - now) < unit / 2) to = now + unit * notches;
    set_value(step, value, rounded(kind, value, std::max(to, value_range(kind, value).low)));
}

void Dashboard::commit_value(const Editing& editing, std::wstring text) {
    const FilterChain& chain = panel_chain();
    if (editing.index >= chain.size()) return;
    std::replace(text.begin(), text.end(), L',', L'.');  // a decimal comma
    wchar_t* end = nullptr;
    const double typed = std::wcstod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(typed)) return;
    if (editing.value == kAlpha) {
        if (typed <= 0 || typed >= 1) return;
        set_value(editing.index, 0, -1 / std::log1p(-typed));
    } else {
        set_value(editing.index, editing.value, typed);
    }
}

void Dashboard::commit_preset(const std::wstring& name) {
    if (name.empty() || panel_chain().empty()) return;
    const std::wstring kept = name.substr(0, kLongestPresetName);
    auto& presets = settings_.presets;
    const auto same = std::find_if(presets.begin(), presets.end(), [&](const FilterPreset& p) { return p.name == kept; });
    if (same != presets.end()) {
        same->chain = panel_chain();
    } else if (presets.size() < kMaxPresets) {
        presets.push_back({kept, panel_chain()});
    } else {
        notice_ = std::format(L"There is room for {} presets. Delete one first.", kMaxPresets);
        return;
    }
    notice_ = L"Preset \u201C" + kept + L"\u201D saved.";
}

// ---------------------------------------------------------------- drawing

// A part of the scrolling list: only what shows of it can be clicked.
void Dashboard::panel_hit(D2D1_RECT_F r, int command, int step, int value, bool enabled) {
    if (r.top < steps_area_.top || r.bottom > steps_area_.bottom) {
        const float top = std::max(r.top, steps_area_.top);
        const float bottom = std::min(r.bottom, steps_area_.bottom);
        if (bottom - top < 8) return;
        r.top = top, r.bottom = bottom;
    }
    add_hit(r, command, step, value, enabled);
}

void Dashboard::draw_panel(const Model& model, D2D1_RECT_F area) {
    panel_ = area;
    const FilterChain& chain = panel_chain();
    picked_ = chain.empty() ? 0 : std::min(picked_, chain.size() - 1);
    const int inspected = inspected_chart();
    const Metric metric = inspected_metric(static_cast<std::size_t>(std::max(inspected, 0)));
    const COLORREF color = theme_.series[static_cast<std::size_t>(metric)];
    const int charts = static_cast<int>(settings_.charts.size());
    const std::wstring chart_name = std::format(L"Chart {}", std::clamp(active_, 0, std::max(charts - 1, 0)) + 1);

    paint_.fill(area, theme_.surface, 1.0f, 6);
    paint_.frame(area, theme_.border, 1, 6);
    paint_.text(L"Filters", D2D1::RectF(area.left + 16, area.top + 10, area.left + 110, area.top + 40), 16, theme_.text,
                Align::Left, Weight::Bold);
    const auto close = D2D1::RectF(area.right - 34, area.top + 13, area.right - 10, area.top + 37);
    add_hit(close, id::kPanelClose);
    if (hovered(close)) paint_.fill(close, theme_.surface_hover, 1.0f, 4);
    paint_.text(L"\u00D7", close, 18, theme_.muted, Align::Center);
    segmented(close.left - 8 - 184, area.top + 10, {L"All charts", chart_name}, id::kPanelAll,
              panel_tab_chart_ ? 1 : 0, 92, charts ? -1 : 1);

    // Presets.
    const float top = area.top + 48;
    paint_.text(L"Preset", D2D1::RectF(area.left + 16, top, area.left + 64, top + 30), 12.5f, theme_.muted);
    std::wstring preset = chain.empty() ? L"None" : L"Custom";
    for (const FilterPreset& p : built_in_presets()) {
        if (p.chain == chain) preset = p.name;
    }
    for (const FilterPreset& p : settings_.presets) {
        if (p.chain == chain) preset = p.name;
    }
    key_button(D2D1::RectF(area.left + 64, top, area.right - 148, top + 30), preset + L"  \u25BE", id::kPresetMenu);
    key_button(D2D1::RectF(area.right - 142, top, area.right - 76, top + 30), L"Save\u2026", id::kPresetSave, false,
               !chain.empty());
    key_button(D2D1::RectF(area.right - 70, top, area.right - 12, top + 30), L"Clear", id::kChainClear, false,
               !chain.empty());
    float y = top + 38;
    paint_.line(area.left, y, area.right, y, theme_.border);

    // Whom a change here reaches.
    std::size_t own = 0;
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) own += settings_.charts.filters(i).has_value();
    if (panel_tab_chart_) {
        if (panel_own()) {
            paint_.text(chart_name + L" has its own filters.", D2D1::RectF(area.left + 16, y + 6, area.right - 150, y + 32),
                        12, theme_.custom, Align::Left, Weight::Bold);
            key_button(D2D1::RectF(area.right - 142, y + 6, area.right - 12, y + 32), L"Follow all charts",
                       id::kChainFollow);
        } else {
            paint_.text(chart_name + L" follows all charts. A change gives it its own.",
                        D2D1::RectF(area.left + 16, y + 6, area.right - 8, y + 32), 12, theme_.muted);
        }
        y += 34;
    } else if (own) {
        paint_.text(own == 1 ? L"One chart has its own filters and keeps them."
                             : std::format(L"{} charts have their own filters and keep them.", own),
                    D2D1::RectF(area.left + 16, y + 6, area.right - 8, y + 32), 12, theme_.custom);
        y += 34;
    }

    // How tall the cards are, to share the room with the picture of a load step.
    const auto height_of = [&](std::size_t i) {
        if (i != picked_) return kHead;
        return kHead + kRow * rows_of(chain[i].kind).size() + kFoot;
    };
    float content = 36 + 46;  // the two ends of the path
    for (std::size_t i = 0; i < chain.size(); ++i) content += height_of(i) + 8;
    content += 44;  // the key that adds one
    const float room = area.bottom - y - 8;
    float graph = std::min(room - content, 210.0f);
    if (graph < 116) graph = 0;
    steps_area_ = D2D1::RectF(area.left + 1, y + 4, area.right - 1, area.bottom - 4 - graph);
    panel_overflow_ = std::max(0.0f, content - (steps_area_.bottom - steps_area_.top));
    panel_scroll_ = std::clamp(panel_scroll_, 0.0f, panel_overflow_);

    paint_.target()->PushAxisAlignedClip(steps_area_, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    y = steps_area_.top - panel_scroll_;
    const float rail = area.left + 24;
    const float rail_top = y + 16;
    const float rail_bottom = y + content - 34;
    paint_.line(rail, rail_top, rail, rail_bottom, color, 2);
    const auto node = [&](float cy, const std::wstring& label) {
        const auto ring = D2D1::Ellipse(D2D1::Point2F(rail, cy), 10, 10);
        paint_.target()->FillEllipse(ring, paint_.brush(theme_.surface));
        paint_.target()->DrawEllipse(ring, paint_.brush(color), 2.2f);
        paint_.text(label, D2D1::RectF(rail - 10, cy - 10, rail + 10, cy + 10), 11, color, Align::Center, Weight::Bold);
    };
    node(y + 16, L"");
    paint_.text(L"Readings, one a second", D2D1::RectF(rail + 22, y + 6, area.right, y + 26), 13, theme_.text,
                Align::Left, Weight::Bold);
    y += 36;

    cards_.clear();
    for (std::size_t i = 0; i < chain.size(); ++i) {
        const auto card = D2D1::RectF(area.left + 44, y, area.right - 12, y + height_of(i));
        cards_.push_back(card);
        node(card.top + kHead / 2, std::to_wstring(i + 1));
        draw_step(model, i, card);
        y = card.bottom + 8;
    }

    const auto add = D2D1::RectF(area.left + 44, y, area.right - 12, y + 36);
    if (chain.size() < kMaxSteps) {
        panel_hit(add, id::kStepAdd);
        paint_.fill(add, theme_.accent, hovered(add) ? 0.14f : 0.05f, 6);
        paint_.frame(add, theme_.accent, 1.2f, 6);
        paint_.text(L"+ Add a filter", add, 13.5f, theme_.accent, Align::Center, Weight::Bold);
    } else {
        paint_.text(std::format(L"{} filters is the most.", kMaxSteps), add, 12.5f, theme_.muted, Align::Center);
    }
    y = add.bottom + 8;

    node(y + 12, L"");
    const std::wstring result = panel_tab_chart_ ? L"Result: the trace on " + chart_name
                                : own            ? std::wstring(L"Result: the trace on the other charts")
                                                 : std::wstring(L"Result: the trace on every chart");
    paint_.text(result, D2D1::RectF(rail + 22, y + 2, area.right, y + 22), 13, theme_.text, Align::Left, Weight::Bold);
    paint_.text(L"Statistics, CSV and saved logs keep the readings.",
                D2D1::RectF(rail + 22, y + 20, area.right - 4, y + 38), 11.5f, theme_.muted);
    paint_.target()->PopAxisAlignedClip();

    if (panel_overflow_ > 0) {
        const float available = steps_area_.bottom - steps_area_.top;
        const float length = available * available / (available + panel_overflow_);
        const float at = steps_area_.top + (available - length) * panel_scroll_ / panel_overflow_;
        paint_.fill(D2D1::RectF(area.right - 6, at, area.right - 2, at + length), theme_.muted, 0.6f, 2);
    }
    if (graph > 0) {
        draw_step_response(model, D2D1::RectF(area.left, area.bottom - graph, area.right, area.bottom));
    }
}

float Dashboard::draw_step(const Model& model, std::size_t index, D2D1_RECT_F card) {
    const FilterStep step = panel_chain()[index];
    const int number_of = static_cast<int>(index);
    const bool open = index == picked_;
    const History& h = model.session.history();
    const int inspected = inspected_chart();
    const Metric metric = inspected_metric(static_cast<std::size_t>(std::max(inspected, 0)));
    KalmanTuning found;
    if (step.kind == Filter::Kalman && !h.empty()) {
        const FilterChain& chain = panel_chain();
        found = tuning(h, metric, FilterChain(chain.begin(), chain.begin() + static_cast<std::ptrdiff_t>(index)));
    }

    paint_.fill(card, step.on ? theme_.surface : theme_.background, step.on ? 1.0f : 0.6f, 8);
    const bool moving = drag_ == Drag::Step && moved_ && index == dragged_step_;
    paint_.frame(card, open || moving ? theme_.accent : theme_.border, moving ? 2.5f : open ? 1.6f : 1.0f, 8);

    const auto head = D2D1::RectF(card.left, card.top, card.right, card.top + kHead);
    panel_hit(head, id::kStepHeader, number_of);
    for (int column = 0; column < 2; ++column) {
        for (int row = 0; row < 3; ++row) {
            const float cx = card.left + 10 + column * 5.0f;
            const float cy = card.top + 15 + row * 5.0f;
            paint_.fill(D2D1::RectF(cx - 1.3f, cy - 1.3f, cx + 1.3f, cy + 1.3f), theme_.muted, step.on ? 1.0f : 0.5f, 1.3f);
        }
    }
    const COLORREF ink = step.on ? theme_.text : theme_.muted;
    const std::wstring title = filter_name(step.kind) + std::wstring(open ? L"  \u25BE" : L"");
    const float title_width = paint_.width(title, 13.5f, Weight::Bold);
    const auto name = D2D1::RectF(card.left + 24, card.top + 7, card.left + 36 + title_width, card.top + kHead - 7);
    if (open) {
        panel_hit(name, id::kStepKind, number_of);
        if (hovered(name)) paint_.fill(name, theme_.surface_hover, 1.0f, 4);
    }
    paint_.text(title, D2D1::RectF(card.left + 30, card.top, card.right, card.top + kHead), 13.5f, ink, Align::Left,
                Weight::Bold);

    const auto remove = D2D1::RectF(card.right - 30, card.top + 9, card.right - 8, card.top + 31);
    panel_hit(remove, id::kStepRemove, number_of);
    if (hovered(remove)) paint_.fill(remove, theme_.surface_hover, 1.0f, 4);
    paint_.text(L"\u00D7", remove, 17, theme_.muted, Align::Center);

    const auto flip = D2D1::RectF(remove.left - 40, card.top + 11, remove.left - 8, card.top + 29);
    panel_hit(flip, id::kStepSwitch, number_of);
    paint_.fill(flip, step.on ? theme_.accent : theme_.muted, step.on ? 1.0f : 0.45f, 9);
    const float knob = step.on ? flip.right - 9 : flip.left + 9;
    paint_.target()->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knob, card.top + 20), 7, 7), paint_.brush(theme_.surface));

    const std::wstring lag = step.on ? lag_text(step, found) : L"off";
    const float lag_left = flip.left - 10 - paint_.width(lag, 11.5f);
    paint_.text(lag, D2D1::RectF(lag_left, card.top, flip.left - 8, card.top + kHead), 11.5f, theme_.muted);

    if (!open) {
        const float left = card.left + 40 + title_width;
        if (left < lag_left - 40) {
            paint_.text(summary_of(step), D2D1::RectF(left, card.top, lag_left - 8, card.top + kHead), 12, theme_.muted);
        }
        return card.bottom;
    }

    float y = card.top + kHead;
    const float label = card.left + 14;
    const float control = label + 108;
    for (const Row& row : rows_of(step.kind)) {
        const std::size_t value = row.value;
        paint_.text(row.label, D2D1::RectF(label, y, control, y + 26), 12.5f, theme_.muted);
        if (row.first) {
            const wchar_t* texts[2] = {row.first, row.second};
            for (int c = 0; c < 2; ++c) {
                const auto r = D2D1::RectF(control + 84.0f * c, y, control + 84.0f * (c + 1), y + 26);
                const bool lit = static_cast<int>(step.value[value]) == c;
                panel_hit(r, id::kStepOption + c, number_of, static_cast<int>(value));
                paint_.fill(r, lit ? theme_.accent : hovered(r) ? theme_.surface_hover : theme_.surface);
                paint_.frame(r, lit ? theme_.accent : theme_.border);
                const COLORREF on_key = !lit ? theme_.text : theme_.dark ? RGB(10, 20, 32) : RGB(255, 255, 255);
                paint_.text(texts[c], r, 12.5f, on_key, Align::Center, lit ? Weight::Bold : Weight::Regular);
            }
            y += kRow;
            continue;
        }

        const auto box = D2D1::RectF(card.right - 82, y + 1, card.right - 12, y + 25);
        // What the Kalman filter found by itself is shown, not set.
        const bool fixed = step.kind == Filter::Kalman && value == 1 && step.value[0] == 0;
        std::wstring text;
        if (value == kAlpha) {
            text = std::format(L"{:.3f}", -std::expm1(-1 / step.value[0]));
        } else {
            text = value_text(step.kind, value, fixed ? found.ratio : step.value[value]);
        }
        panel_hit(box, id::kStepValue, number_of, static_cast<int>(value), !fixed);
        paint_.fill(box, hovered(box) && !fixed ? theme_.surface_hover : theme_.surface, 1.0f, 4);
        paint_.frame(box, theme_.border, 1, 4);
        paint_.text(text, D2D1::RectF(box.left + 4, box.top, box.right - 8, box.bottom), 12.5f,
                    fixed ? theme_.muted : theme_.text, Align::Right, Weight::Bold);

        if (value == kAlpha) {
            paint_.text(L"share of each new reading", D2D1::RectF(control, y, box.left - 8, y + 26), 11.5f,
                        theme_.muted);
        } else {
            const auto track = D2D1::RectF(control, y, box.left - 14, y + 26);
            const ValueRange range = value_range(step.kind, value);
            const double at = slider_place(range, is_logarithmic(step.kind, value),
                                           fixed ? std::clamp(found.ratio, range.low, range.high) : step.value[value]);
            const float x = track.left + static_cast<float>(at) * (track.right - track.left);
            panel_hit(track, id::kStepSlider, number_of, static_cast<int>(value), !fixed);
            const float middle = y + 13;
            paint_.fill(D2D1::RectF(track.left, middle - 2.5f, track.right, middle + 2.5f), theme_.grid, 1.0f, 2.5f);
            paint_.fill(D2D1::RectF(track.left, middle - 2.5f, x, middle + 2.5f), fixed ? theme_.muted : theme_.accent,
                        1.0f, 2.5f);
            const auto dot = D2D1::Ellipse(D2D1::Point2F(x, middle), 7, 7);
            paint_.target()->FillEllipse(dot, paint_.brush(theme_.surface));
            paint_.target()->DrawEllipse(dot, paint_.brush(fixed ? theme_.muted : theme_.accent), 2.2f);
        }
        y += kRow;
    }
    return card.bottom;
}

void Dashboard::draw_step_response(const Model& model, D2D1_RECT_F area) {
    const FilterChain& chain = panel_chain();
    const History& h = model.session.history();
    const int inspected = inspected_chart();
    const Metric metric = inspected_metric(static_cast<std::size_t>(std::max(inspected, 0)));
    const COLORREF color = theme_.series[static_cast<std::size_t>(metric)];

    double reach = 0;
    std::vector<KalmanTuning> tunings(chain.size());
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (!chain[i].on) continue;
        if (chain[i].kind == Filter::Kalman && !h.empty()) {
            tunings[i] = tuning(h, metric, FilterChain(chain.begin(), chain.begin() + static_cast<std::ptrdiff_t>(i)));
        }
        reach += chain[i].kind == Filter::Kalman ? filter_lag(chain[i], tunings[i]) : chain[i].value[0];
    }
    const auto readings = static_cast<std::size_t>(std::clamp(reach * 4, 90.0, 900.0));
    const std::size_t at = readings / 3;
    const std::vector<double> out = step_response(chain, tunings, readings, at);

    paint_.line(area.left, area.top, area.right, area.top, theme_.border);
    paint_.text(L"What this does to a load step", D2D1::RectF(area.left + 16, area.top + 6, area.right, area.top + 28), 13,
                theme_.text, Align::Left, Weight::Bold);
    const auto plot = D2D1::RectF(area.left + 16, area.top + 32, area.right - 16, area.bottom - 42);
    paint_.fill(plot, theme_.background, 0.5f);
    paint_.frame(plot, theme_.border);
    const auto x_of = [&](std::size_t i) {
        return plot.left + static_cast<float>(i) / static_cast<float>(readings - 1) * (plot.right - plot.left);
    };
    // Room above and below for overshoot.
    const auto y_of = [&](double v) {
        return plot.bottom - static_cast<float>((std::clamp(v, -0.25, 1.25) + 0.25) / 1.5) * (plot.bottom - plot.top);
    };
    // The step itself, dashed.
    paint_.line(plot.left, y_of(0), x_of(at), y_of(0), theme_.muted, 1.2f, 1.0f, true);
    paint_.line(x_of(at), y_of(0), x_of(at), y_of(1), theme_.muted, 1.2f, 1.0f, true);
    paint_.line(x_of(at), y_of(1), plot.right, y_of(1), theme_.muted, 1.2f, 1.0f, true);
    for (std::size_t i = 1; i < out.size(); ++i) {
        paint_.line(x_of(i - 1), y_of(out[i - 1]), x_of(i), y_of(out[i]), color, 2.0f);
    }
    paint_.text(L"0 s", D2D1::RectF(plot.left, plot.bottom + 2, plot.left + 60, plot.bottom + 18), 11, theme_.muted);
    paint_.text(std::format(L"{} s", readings), D2D1::RectF(plot.right - 60, plot.bottom + 2, plot.right, plot.bottom + 18),
                11, theme_.muted, Align::Right);

    const auto first = [&](double level) {
        const auto found = std::find_if(out.begin(), out.end(), [level](double v) { return v >= level; });
        return static_cast<std::ptrdiff_t>(found - out.begin());
    };
    const auto end = static_cast<std::ptrdiff_t>(out.size());
    const std::ptrdiff_t half = first(0.5), low = first(0.1), high = first(0.9);
    const double over = std::max(0.0, *std::max_element(out.begin(), out.end()) - 1) * 100;
    const std::wstring text =
        half >= end || high >= end
            ? std::format(L"Slower than this picture. Dashed: the step itself.")
            : std::format(L"Delay {} s. Rises in {} s. Overshoot {:.0f} %. Dashed: the step.",
                          std::max<std::ptrdiff_t>(0, half - static_cast<std::ptrdiff_t>(at)), high - low, over);
    paint_.text(text, D2D1::RectF(area.left + 16, area.bottom - 24, area.right - 8, area.bottom - 4), 12, theme_.muted);
}

}  // namespace um::ui
