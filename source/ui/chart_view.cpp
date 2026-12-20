// The charts, their scales and traces, and the picture that can be saved.
#include <algorithm>
#include <cmath>
#include <format>

#include "dashboard.h"
#include "format.h"

namespace um::ui {
namespace {

using Microsoft::WRL::ComPtr;

constexpr float kScale = 44.0f;  // one column of scale labels right of a chart
constexpr float kStrip = 48.0f;   // the timeline, or the place to drop a new chart
constexpr float kLane = 9.0f;     // one line of the timeline for other charts
constexpr float kTrace = 22.0f;   // the timeline's picture of the whole log
constexpr float kReportWidth = 1200.0f;
constexpr float kReportChart = 270.0f;
constexpr int kDivisions = 4;

// The next value of the 1-2-5 series that is not below `raw`.
double nice(double raw) {
    const double base = std::pow(10.0, std::floor(std::log10(raw)));
    for (const double m : {1.0, 2.0, 5.0}) {
        if (raw <= m * base * 1.0000001) return m * base;
    }
    return 10.0 * base;
}

double time_step(double span, int ticks) {
    for (const double s : {1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 14400}) {
        if (span / s <= ticks) return s;
    }
    // Longer than a few days: a multiple of six hours, never more lines than asked for.
    return 21600 * std::ceil(span / ticks / 21600);
}

// Smallest scale per division, so that noise of one count is not blown up.
double finest(Metric m) {
    switch (m) {
        case Metric::Capacity: return 1;
        case Metric::Temperature: return 0.5;
        default: return 0.01;
    }
}

struct Point {
    double t;
    double v;
};

// Draws a trace. With more readings than pixels, each pixel column is reduced to
// its lowest and highest value, so that no spike gets lost.
template <typename ToX, typename ToY>
void trace(Painter& paint, const std::vector<Point>& points, ToX to_x, ToY to_y, COLORREF color, float alpha,
           float width, ID2D1StrokeStyle* style = nullptr) {
    ComPtr<ID2D1Factory> factory;
    paint.target()->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return;

    bool open = false;
    double previous = 0;
    float column = 0;
    float low = 0, high = 0, last = 0;
    bool pending = false;
    const auto end = [&] {
        if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
        open = false;
    };
    const auto flush = [&] {
        if (!pending) return;
        const D2D1_POINT_2F first{column, low};
        if (!open) {
            sink->BeginFigure(first, D2D1_FIGURE_BEGIN_HOLLOW);
            open = true;
        } else {
            sink->AddLine(first);
        }
        if (high != low) sink->AddLine({column, high});
        if (last != high) sink->AddLine({column, last});
        pending = false;
    };

    for (const Point& p : points) {
        if (std::isnan(p.v) || (previous && p.t - previous > kGapSeconds)) {
            flush();
            end();
        }
        previous = p.t;
        if (std::isnan(p.v)) continue;
        const float x = to_x(p.t);
        const float y = to_y(p.v);
        if (pending && std::floor(x) == std::floor(column)) {
            low = std::min(low, y);
            high = std::max(high, y);
            last = y;
        } else {
            flush();
            column = x;
            low = high = last = y;
            pending = true;
        }
    }
    flush();
    end();
    if (SUCCEEDED(sink->Close())) paint.target()->DrawGeometry(path.Get(), paint.brush(color, alpha), width, style);
}

// A small filled triangle whose tip touches the point from above or below.
void marker(Painter& paint, float x, float y, bool above, COLORREF color) {
    const float d = above ? -1.0f : 1.0f;
    for (int i = 0; i < 8; ++i) {
        const float half = i * 0.65f;
        paint.line(x - half, y + d * (3 + i), x + half, y + d * (3 + i), color, 1.2f);
    }
}

std::vector<const wchar_t*> units_of(const ChartLayout::Chart& chart) {
    std::vector<const wchar_t*> units;
    for (const Metric m : chart) {
        const std::wstring unit = metric_unit(m);
        if (std::none_of(units.begin(), units.end(), [&](const wchar_t* u) { return unit == u; })) {
            units.push_back(metric_unit(m));
        }
    }
    return units;
}

bool filtering(const FilterChain& chain) {
    return std::any_of(chain.begin(), chain.end(), [](const FilterStep& s) { return s.on; });
}

}  // namespace

// The scale shared by all channels of one unit on a chart.
struct Dashboard::Axis {
    const wchar_t* unit;
    Metric first;
    double low = 0, high = 0;
    bool any = false;
    double bottom = 0;
    double per_division = 0;

    void include(double v) {
        if (!std::isfinite(v)) return;  // the search for a scale would not end
        low = any ? std::min(low, v) : v;
        high = any ? std::max(high, v) : v;
        any = true;
    }
    // Picks round steps. `number` of `count` scales on the chart: a signal that
    // moves little is put at its own height, or the steady values of two
    // channels would lie on top of each other.
    void settle(std::size_t number, std::size_t count) {
        per_division = finest(first);
        bottom = 0;
        if (!any) return;
        per_division = std::max(per_division, nice((high - low) / kDivisions * 1.15 + 1e-12));
        if (count > 1 && high - low <= per_division * 2.001) {
            // Divisions above the bottom line: the first scale high, the last low.
            const double height = 3.0 - 2.0 * static_cast<double>(number) / static_cast<double>(count - 1);
            bottom = std::floor((low + high) / 2 / per_division - height + 0.5) * per_division;
            if (bottom > low + 1e-9) bottom -= per_division;
            if (top() < high - 1e-9) bottom += per_division;
            if (low >= 0 && bottom < 0) bottom = 0;
            return;
        }
        for (;;) {
            bottom = std::floor((low + high) / 2 / per_division - kDivisions / 2.0 + 0.5) * per_division;
            if (bottom <= low + 1e-9 && bottom + per_division * kDivisions >= high - 1e-9) break;
            per_division = nice(per_division * 1.5);
        }
        if (low >= 0 && bottom < 0) bottom = 0;
    }
    double top() const { return bottom + per_division * kDivisions; }
};

float Dashboard::to_x(const D2D1_RECT_F& plot, double t) const {
    return plot.left + static_cast<float>((t - shown_.from) / (shown_.to - shown_.from)) * (plot.right - plot.left);
}

void Dashboard::draw_charts(const Model& model, D2D1_RECT_F area) {
    const ChartLayout& layout = settings_.charts;
    const std::size_t count = layout.size();
    pointed_chart_ = pointer_ ? chart_under_plot(pointer_->x, pointer_->y) : -1;
    boxes_.clear();
    plots_.clear();
    scales_.clear();

    // Below the charts: the timeline, which gives way to the place for a new
    // chart while a channel is being dragged.
    const bool dragged = (drag_ == Drag::Channel || drag_ == Drag::Chip) && moved_;
    const bool timeline = count && !dragged && !model.session.history().empty();
    float strip_height = kStrip;
    if (count && !model.session.history().empty()) {
        const float lanes = static_cast<float>(std::max<std::size_t>(windows(model.session).size(), 3) - 1);
        strip_height = std::max(kStrip, kTrace + 8 + kLane * lanes);
    }
    strip_ = count ? D2D1::RectF(area.left, area.bottom - strip_height, area.right, area.bottom) : area;
    remove_ = {};
    track_ = {};
    // What is on a chart can also be let go of to take it off.
    const std::vector<std::size_t> on =
        !dragged ? std::vector<std::size_t>{}
        : drag_ == Drag::Chip
            ? std::vector<std::size_t>{static_cast<std::size_t>(grabbed_.chart)}
            : charts_with(static_cast<Metric>(grabbed_.metric));
    if (!on.empty()) {
        const float middle = std::round((area.left + area.right) / 2);
        remove_ = D2D1::RectF(middle + 4, strip_.top, strip_.right, strip_.bottom);
        strip_.right = middle - 4;
    }

    int right_axes = 0;
    for (const auto& chart : layout.charts()) {
        right_axes = std::max(right_axes, static_cast<int>(units_of(chart).size()) - 1);
    }
    if (count) {
        const float gap = 8;
        const float each = (strip_.top - gap - area.top - gap * (count - 1)) / static_cast<float>(count);
        float y = area.top;
        // One time axis at the bottom serves all charts while they show the same.
        const bool shared = same_times(model.session);
        for (std::size_t i = 0; i < count; ++i) {
            const auto box = D2D1::RectF(area.left, y, area.right, y + each);
            boxes_.push_back(box);
            draw_chart(model, i, box, right_axes, !shared || i + 1 == count);
            y += each + gap;
        }
    }

    if (timeline) {
        draw_timeline(model, strip_);
        return;
    }
    const auto over = [&](const D2D1_RECT_F& r) {
        return dragged && pointer_ && contains(r, pointer_->x, pointer_->y);
    };
    // The longer wording where there is room for it.
    const auto fitting = [&](const D2D1_RECT_F& r, const std::wstring& full, const std::wstring& brief) {
        return paint_.width(full, 13) + 16 <= r.right - r.left ? full : brief;
    };
    std::wstring text = !count         ? L"Drag a channel here to open a chart"
                        : layout.full() ? L"Five charts is the most. Close one to open another."
                                        : L"Drop a channel here for a new chart";
    if (on.empty()) {
        draw_drop_field(strip_, over(strip_), theme_.accent, text.c_str());
        return;
    }
    text = layout.full() ? fitting(strip_, L"Five charts is the most", L"5 charts at most")
                         : fitting(strip_, L"Drop here for a new chart", L"New chart");
    draw_drop_field(strip_, over(strip_), theme_.accent, text.c_str());
    const std::wstring from = on.size() == 1 ? std::format(L"chart {}", on.front() + 1) : L"all charts";
    const std::wstring remove = fitting(remove_, L"Drop here to remove from " + from, L"Remove from " + from);
    draw_drop_field(remove_, over(remove_), theme_.alert, remove.c_str());
}

// A dashed place to let a dragged channel go.
void Dashboard::draw_drop_field(const D2D1_RECT_F& area, bool over, COLORREF lit, const wchar_t* text) {
    if (over) paint_.fill(area, lit, 0.1f, 6);
    ComPtr<ID2D1Factory> factory;
    paint_.target()->GetFactory(&factory);
    ComPtr<ID2D1StrokeStyle> dashes;
    const float pattern[] = {6.0f, 4.0f};
    factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                           D2D1_CAP_STYLE_FLAT, D2D1_LINE_JOIN_MITER, 10.0f,
                                                           D2D1_DASH_STYLE_CUSTOM),
                               pattern, 2, &dashes);
    paint_.target()->DrawRoundedRectangle(D2D1::RoundedRect(area, 6, 6),
                                          paint_.brush(over ? lit : theme_.muted, over ? 1.0f : 0.6f),
                                          over ? 2.0f : 1.0f, dashes.Get());
    paint_.text(text, area, 13, over ? lit : theme_.muted, Align::Center);
}

void Dashboard::draw_chart(const Model& model, std::size_t index, D2D1_RECT_F box, int right_axes, bool times) {
    const ChartLayout::Chart& chart = settings_.charts.charts()[index];
    const History& h = model.session.history();
    const DeviceType type = model.session.last() ? model.session.last()->type : DeviceType::USB;
    const int number_of = static_cast<int>(index);
    shown_ = chart_range(number_of, model.session);

    const bool dragged = (drag_ == Drag::Channel || drag_ == Drag::Chip) && moved_ && pointer_;
    const bool target = interactive_ && dragged && contains(box, pointer_->x, pointer_->y) &&
                        !(drag_ == Drag::Chip && grabbed_.chart == number_of);
    // A chart with its own time base says so on its time key and its times.
    const TimeView& time = settings_.charts.time(index);
    paint_.fill(box, theme_.surface, 1.0f, 6);
    paint_.frame(box, target ? theme_.accent : theme_.border, target ? 2.0f : 1.0f, 6);

    const bool compact = box.bottom - box.top < 130;
    auto plot = D2D1::RectF(box.left + 60, box.top + (compact ? 47.0f : 48.0f),
                            box.right - std::max(16.0f, kScale * right_axes + 12),
                            box.bottom - (times ? 26.0f : 10.0f));
    // The chart the filter panel is about also shows what its filters took away.
    const FilterChain& chain_used = chain_of(number_of);
    const bool filtered_chart = filtering(chain_used);
    const bool inspected = interactive_ && inspected_chart() == number_of;
    D2D1_RECT_F residual{};
    const bool readings = !model.session.history().empty();
    if (inspected && filtered_chart && readings && box.bottom - box.top >= 170) {
        const float strip = std::clamp((box.bottom - box.top) * 0.2f, 36.0f, 76.0f);
        residual = D2D1::RectF(plot.left, box.bottom - 8 - strip, plot.right, box.bottom - 8);
        plot.bottom = residual.top - 18 - (times ? 20.0f : 4.0f);
    }
    plot.bottom = std::max(plot.bottom, plot.top + 8);
    plots_.push_back(plot);

    // Header: the chart's number and one box per channel.
    paint_.text(std::format(L"Chart {}", index + 1), D2D1::RectF(box.left + 14, box.top + 6, box.left + 80, box.top + 32),
                13.5f, theme_.text, Align::Left, Weight::Bold);
    float x = box.left + 72;
    for (const Metric metric : chart) {
        const int m = static_cast<int>(metric);
        const float width = chip_width(metric);
        const auto r = D2D1::RectF(x, box.top + 6, x + width, box.top + 32);
        add_hit(r, id::kChip, number_of, m);
        const bool leaving = (drag_ == Drag::Chip && moved_ && grabbed_.chart == number_of && grabbed_.metric == m) ||
                             leaves(number_of, metric);
        if (leaving) {
            paint_.frame(r, theme_.series[static_cast<std::size_t>(m)], 1, 5, 0.6f);
        } else {
            chip(x, box.top + 6, metric);
            if (marks(number_of, m)) {
                paint_.frame(D2D1::RectF(r.left - 3, r.top - 3, r.right + 3, r.bottom + 3),
                             theme_.series[static_cast<std::size_t>(m)], 1.5f, 7);
            }
        }
        x += width + 10;
    }
    // The chart's time base: a key on screen, plain text in the saved picture.
    const std::wstring shows = time.own() ? L"Custom " + span_text(time.span) : span_text(span_);
    float header_right = box.right - 12;
    if (interactive_) {
        const auto close = D2D1::RectF(box.right - 32, box.top + 7, box.right - 8, box.top + 31);
        add_hit(close, id::kCloseChart, number_of);
        if (hovered(close)) paint_.fill(close, theme_.surface_hover, 1.0f, 4);
        paint_.text(L"\u00D7", close, 18, theme_.muted, Align::Center);

        const std::wstring label = shows + L"  \u25BE";
        const float width = std::max(70.0f, paint_.width(label, 12.5f, Weight::Bold) + 18);
        const auto button = D2D1::RectF(close.left - 6 - width, box.top + 7, close.left - 6, box.top + 31);
        add_hit(button, id::kChartTimeMenu, number_of);
        if (time.own()) {
            paint_.fill(button, theme_.custom, hovered(button) ? 0.85f : 1.0f, 4);
        } else {
            if (hovered(button)) paint_.fill(button, theme_.surface_hover, 1.0f, 4);
            paint_.frame(button, theme_.border, 1, 4);
        }
        const COLORREF ink = !time.own() ? theme_.muted : theme_.dark ? RGB(10, 20, 32) : RGB(255, 255, 255);
        paint_.text(label, button, 12.5f, ink, Align::Center, time.own() ? Weight::Bold : Weight::Regular);
        header_right = button.left - 12;

        // The filter key: says so when the chart has filters of its own.
        const bool own = settings_.charts.filters(index).has_value();
        std::wstring filters = own ? L"Own: " + chain_label(chain_used) : std::wstring(L"Filter");
        // Own filters must show even on a crowded chart.
        if (own && button.left - 24 - paint_.width(filters, 12.5f, Weight::Bold) <= x) filters = L"Own";
        const float key_width = paint_.width(filters, 12.5f, own ? Weight::Bold : Weight::Regular) + 18;
        const auto key = D2D1::RectF(button.left - 6 - key_width, box.top + 7, button.left - 6, box.top + 31);
        if (key.left > x) {
            add_hit(key, id::kChartFilter, number_of);
            if (own) {
                paint_.fill(key, theme_.custom, hovered(key) ? 0.85f : 1.0f, 4);
            } else {
                if (hovered(key)) paint_.fill(key, theme_.surface_hover, 1.0f, 4);
                paint_.frame(key, inspected ? theme_.accent : theme_.border, 1, 4);
            }
            const COLORREF on_key = !own ? theme_.muted : theme_.dark ? RGB(10, 20, 32) : RGB(255, 255, 255);
            paint_.text(filters, key, 12.5f, on_key, Align::Center, own ? Weight::Bold : Weight::Regular);
            header_right = key.left - 12;
        }
    } else {
        std::wstring own_text = time.own() ? shows : L"";
        if (settings_.charts.filters(index)) {
            const std::wstring filters = filtered_chart ? filter_text(chain_used) : L"not filtered";
            own_text = L"Own filter: " + filters + (own_text.empty() ? L"" : L"    " + own_text);
        }
        paint_.text(own_text, D2D1::RectF(x, box.top + 6, box.right - 12, box.top + 32), 12.5f, theme_.custom,
                    Align::Right, Weight::Bold);
    }

    Span span = select(h, shown_);
    // One reading beyond each edge, so that traces run off the chart.
    if (span.first > 0) --span.first;
    if (span.last < h.size()) ++span.last;

    // One scale per unit: the first on the left, the others on the right.
    std::vector<Axis> axes;
    const std::vector<const wchar_t*> units = units_of(chart);
    for (const wchar_t* unit : units) {
        Axis axis{.unit = unit, .first = Metric::Count};
        for (const Metric m : chart) {
            if (std::wstring(metric_unit(m)) != unit) continue;
            if (axis.first == Metric::Count) axis.first = m;
            for (std::size_t i = span.first; i < span.last; ++i) {
                const double v = h[i].value(m);
                const double t = seconds_of(h[i]);
                if (!std::isnan(v) && t >= shown_.from && t <= shown_.to) axis.include(v);
            }
            if (!filtered_chart) continue;
            const std::vector<double>& smooth = filtered(h, m, span, chain_used);
            for (std::size_t i = span.first; i < span.last; ++i) {
                const double v = smooth[i - span.first];
                const double t = seconds_of(h[i]);
                if (!std::isnan(v) && t >= shown_.from && t <= shown_.to) axis.include(v);
            }
        }
        axis.settle(axes.size(), units.size());
        axes.push_back(axis);
    }
    const auto axis_of = [&](Metric m) -> const Axis& {
        const std::wstring unit = metric_unit(m);
        return *std::find_if(axes.begin(), axes.end(), [&](const Axis& a) { return unit == a.unit; });
    };
    const float height = plot.bottom - plot.top;
    const auto to_y = [&](const Axis& axis, double v) {
        return plot.bottom - static_cast<float>((v - axis.bottom) / (axis.top() - axis.bottom)) * height;
    };

    // Graticule.
    for (int d = 0; d <= kDivisions; ++d) {
        const float y = plot.bottom - height * d / kDivisions;
        paint_.line(plot.left, y, plot.right, y, theme_.grid);
    }
    const double step =
        time_step(shown_.to - shown_.from, std::max(2, static_cast<int>((plot.right - plot.left) / 100)));
    for (double t = std::ceil(shown_.from / step) * step; t <= shown_.to; t += step) {
        paint_.line(to_x(plot, t), plot.top, to_x(plot, t), plot.bottom, theme_.grid);
        if (times && to_x(plot, t) > plot.left + 24 && to_x(plot, t) < plot.right - 24) {
            paint_.text(clock_time(t),
                        D2D1::RectF(to_x(plot, t) - 45, plot.bottom + 4, to_x(plot, t) + 45, plot.bottom + 22), 11.5f,
                        time.own() ? theme_.custom : theme_.muted, Align::Center,
                        time.own() ? Weight::Bold : Weight::Regular);
        }
    }

    // Scales.
    for (std::size_t a = 0; a < axes.size(); ++a) {
        const Axis& axis = axes[a];
        const COLORREF color = theme_.series[static_cast<std::size_t>(axis.first)];
        const float from = a == 0 ? box.left + 4 : plot.right + 8 + kScale * (a - 1);
        const float to = a == 0 ? plot.left - 8 : from + kScale - 6;
        const Align align = a == 0 ? Align::Right : Align::Left;
        paint_.text(axis.unit, D2D1::RectF(from, plot.top - 19, to, plot.top - 5), 12, color, align, Weight::Bold);
        if (!axis.any) continue;
        const int places =
            axis.per_division >= 1 ? 0 : static_cast<int>(std::ceil(-std::log10(axis.per_division) - 1e-9));
        for (int d = 0; d <= kDivisions; ++d) {
            if (height < 80 && d != 0 && d != kDivisions) continue;
            const float y = plot.bottom - height * d / kDivisions;
            paint_.text(number(axis.bottom + d * axis.per_division, places), D2D1::RectF(from, y - 8, to, y + 8), 11.5f,
                        color, align);
        }
    }

    std::vector<Scale> scales;
    for (const Metric m : chart) {
        const Axis& axis = axis_of(m);
        scales.push_back({m, axis.bottom, axis.top()});
    }
    scales_.push_back(std::move(scales));
    draw_section_bands(plot);

    // Selection.
    D2D1_RECT_F selection_name{};  // above the plot, where other names must not go
    const auto clip_x = [&](double t) { return std::clamp(to_x(plot, t), plot.left, plot.right); };
    if (selection_) {
        const float from = clip_x(selection_->from);
        const float to = clip_x(selection_->to);
        if (to > from) {
            paint_.fill(D2D1::RectF(from, plot.top, to, plot.bottom), theme_.accent, 0.09f);
            if (selection_->from >= shown_.from) paint_.line(from, plot.top, from, plot.bottom, theme_.accent, 1.4f);
            if (selection_->to <= shown_.to) paint_.line(to, plot.top, to, plot.bottom, theme_.accent, 1.4f);
            // Named once, on the first chart that shows it.
            bool named = false;
            for (std::size_t i = 0; i < index; ++i) {
                const Range other = chart_range(static_cast<int>(i), model.session);
                named |= selection_->to > other.from && selection_->from < other.to;
            }
            if (!named) {
                // Kept inside the plot, clear of the scales.
                const float middle = std::clamp((from + to) / 2, plot.left + 60, std::max(plot.left + 60, plot.right - 60));
                const std::wstring text = L"Selection, " + length(integrate(h, *selection_).seconds);
                selection_name = D2D1::RectF(middle - 90, plot.top - 19, middle + 90, plot.top - 3);
                paint_.text(text, selection_name, 12, theme_.accent, Align::Center, Weight::Bold);
                const float half = paint_.width(text, 12, Weight::Bold) / 2;
                selection_name.left = middle - half, selection_name.right = middle + half;
            }
        }
    }
    paint_.frame(plot, theme_.border);

    // Traces.
    const auto px = [&](double t) { return to_x(plot, t); };
    paint_.target()->PushAxisAlignedClip(D2D1::RectF(plot.left, plot.top - 2, plot.right, plot.bottom + 2),
                                         D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    std::vector<Point> points;
    for (const Metric metric : chart) {
        const Axis& axis = axis_of(metric);
        const COLORREF color = theme_.series[static_cast<std::size_t>(metric)];
        const bool leaving = leaves(number_of, metric);
        const float strength = leaving ? 0.25f : 1.0f;
        const auto py = [&](double v) { return to_y(axis, v); };
        points.clear();
        for (std::size_t i = span.first; i < span.last; ++i) points.push_back({seconds_of(h[i]), h[i].value(metric)});
        if (filtered_chart) {
            // The readings stay visible, faintly, behind the filtered trace.
            trace(paint_, points, px, py, color, 0.3f * strength, 1.0f);
            // In the panel's chart, also what comes out of the step picked there.
            if (inspected && picked_between(chain_used)) {
                const auto after = static_cast<std::ptrdiff_t>(picked_) + 1;
                const std::vector<double>& between =
                    filtered(h, metric, span, FilterChain(chain_used.begin(), chain_used.begin() + after));
                std::vector<Point> part = points;
                for (std::size_t i = 0; i < part.size(); ++i) part[i].v = between[i];
                trace(paint_, part, px, py, theme_.custom, strength, 1.1f, paint_.dashes());
            }
            const std::vector<double>& smooth = filtered(h, metric, span, chain_used);
            for (std::size_t i = 0; i < points.size(); ++i) points[i].v = smooth[i];
        }
        trace(paint_, points, px, py, color, strength, 1.8f);
        if (points.size() == 1 && !std::isnan(points[0].v)) {
            paint_.target()->FillEllipse(D2D1::Ellipse({px(points[0].t), py(points[0].v)}, 3, 3), paint_.brush(color));
        }
    }

    // Mean, min and max of the box that was clicked, over the statistics range.
    if (marked_chart_ == number_of) {
        const auto metric = static_cast<Metric>(marked_metric_);
        const Axis& axis = axis_of(metric);
        const Range range = effective_scope() == 0 ? shown_ : statistics_range(model.session, metric);
        const Summary s = summarize(h, metric, range);
        const float from = clip_x(range.from);
        const float to = clip_x(range.to);
        if (s.count && to > from) {
            const float y = to_y(axis, s.mean);
            paint_.line(from, y, to, y, theme_.text, 1.2f, 1.0f, true);
            const std::wstring label =
                std::format(L"{} mean {} {}", metric_name(metric),
                            number(s.mean, std::min(metric_decimals(type, metric) + 1, 3)), metric_unit(metric));
            const float top = y - 22 < plot.top ? y + 4 : y - 22;
            const float w = paint_.width(label, 11.5f) + 8;
            paint_.fill(D2D1::RectF(from + 4, top + 1, from + 4 + w, top + 17), theme_.surface, 0.85f, 3);
            paint_.text(label, D2D1::RectF(from + 8, top, from + 12 + w, top + 18), 11.5f, theme_.text);
            const Span inside = select(h, range);
            bool low_done = false, high_done = false;
            for (std::size_t i = inside.first; i < inside.last && !(low_done && high_done); ++i) {
                const double v = h[i].value(metric);
                const double t = seconds_of(h[i]);
                if (t < shown_.from || t > shown_.to) continue;
                if (!high_done && v == s.max) {
                    marker(paint_, px(t), to_y(axis, v), true, theme_.text);
                    paint_.text(L"max", D2D1::RectF(px(t) - 20, to_y(axis, v) - 27, px(t) + 20, to_y(axis, v) - 11),
                                11.5f, theme_.text, Align::Center);
                    high_done = true;
                }
                if (!low_done && v == s.min) {
                    marker(paint_, px(t), to_y(axis, v), false, theme_.text);
                    paint_.text(L"min", D2D1::RectF(px(t) - 20, to_y(axis, v) + 11, px(t) + 20, to_y(axis, v) + 27),
                                11.5f, theme_.text, Align::Center);
                    low_done = true;
                }
            }
        }
    }
    paint_.target()->PopAxisAlignedClip();
    if (interactive_) draw_elsewhere(model, index, plot, selection_name);
    if (residual.bottom > residual.top) draw_residual(model, index, residual);

    bool any = false;
    for (const Axis& a : axes) any |= a.any;
    if (!any) {
        paint_.text(h.empty() ? L"No readings yet" : L"No data in this time range", plot, 13, theme_.muted,
                    Align::Center);
    }

    // Under the pointer: a hairline in every chart and the values in its header.
    // The same moment in every chart that shows it. All plots are equally wide,
    // so this one's edges give the moment under the pointer in the pointed chart.
    const int pointed = interactive_ && drag_ == Drag::None && pointer_ && !h.empty() ? pointed_chart_ : -1;
    double at = 0;
    if (pointed >= 0) {
        const Range other = chart_range(pointed, model.session);
        at = other.from + (pointer_->x - plot.left) / (plot.right - plot.left) * (other.to - other.from);
    }
    if (pointed >= 0 && at >= shown_.from && at <= shown_.to) {
        paint_.line(to_x(plot, at), plot.top, to_x(plot, at), plot.bottom, theme_.muted);
        const auto after = std::lower_bound(h.begin(), h.end(), at,
                                            [](const Reading& r, double t) { return seconds_of(r) < t; });
        auto nearest = after == h.end() ? after - 1 : after;
        if (after != h.begin() && at - seconds_of(*(after - 1)) < std::abs(seconds_of(*nearest) - at)) nearest = after - 1;
        if (std::abs(seconds_of(*nearest) - at) <= std::max(kGapSeconds, (shown_.to - shown_.from) / 100)) {
            std::wstring text = clock_time(seconds_of(*nearest));
            for (const Metric m : chart) {
                text += std::format(L"    {} {}", number(nearest->value(m), metric_decimals(type, m)), metric_unit(m));
            }
            paint_.text(text, D2D1::RectF(x, box.top + 6, header_right, box.top + 32), 12.5f, theme_.text,
                        Align::Right);
        }
    } else if (inspected && filtered_chart && readings) {
        const bool between = picked_between(chain_used);
        const Metric named = inspected_metric(index);
        if (!draw_legend(named, D2D1::RectF(x, box.top + 6, header_right, box.top + 32), between) && between) {
            // No room in the header: the dashed line still needs its name.
            draw_legend(named, D2D1::RectF(plot.left + 8, plot.top + 2, plot.right - 4, plot.top + 20), between, true);
        }
    }
}

bool Dashboard::picked_between(const FilterChain& chain) const {
    if (picked_ >= chain.size() || !chain[picked_].on) return false;
    return std::any_of(chain.begin() + static_cast<std::ptrdiff_t>(picked_) + 1, chain.end(),
                       [](const FilterStep& s) { return s.on; });
}

// Which line is which, right-aligned, if the header has room.
bool Dashboard::draw_legend(Metric metric, const D2D1_RECT_F& room, bool between, bool backed) {
    const std::wstring step = std::format(L"after step {}", picked_ + 1);
    const wchar_t* texts[3] = {L"readings", step.c_str(), L"result"};
    float width = 0;
    for (int i = 0; i < 3; ++i) {
        if (i != 1 || between) width += paint_.width(texts[i], 11.5f) + 40;
    }
    float left = room.right - width;
    if (left < room.left) return false;
    if (backed) paint_.fill(D2D1::RectF(left - 6, room.top, room.right, room.bottom), theme_.surface, 0.85f, 3);
    const float y = (room.top + room.bottom) / 2;
    const COLORREF color = theme_.series[static_cast<std::size_t>(metric)];
    for (int i = 0; i < 3; ++i) {
        if (i == 1 && !between) continue;
        if (i == 0) {
            paint_.line(left, y, left + 18, y, color, 1.2f, 0.4f);
        } else if (i == 1) {
            paint_.line(left, y, left + 18, y, theme_.custom, 1.4f, 1.0f, true);
        } else {
            paint_.line(left, y, left + 18, y, color, 2.4f);
        }
        const float text = paint_.width(texts[i], 11.5f);
        paint_.text(texts[i], D2D1::RectF(left + 23, room.top, left + 27 + text, room.bottom), 11.5f, theme_.muted);
        left += text + 40;
    }
    return true;
}

// The readings minus the filtered trace, on a scale of its own.
void Dashboard::draw_residual(const Model& model, std::size_t index, const D2D1_RECT_F& area) {
    const History& h = model.session.history();
    const Metric metric = inspected_metric(index);
    Span span = select(h, shown_);
    if (span.first > 0) --span.first;
    if (span.last < h.size()) ++span.last;
    const std::vector<double>& smooth = filtered(h, metric, span, chain_of(static_cast<int>(index)));

    std::vector<Point> points;
    double most = 0, squares = 0;
    std::size_t count = 0;
    for (std::size_t i = span.first; i < span.last; ++i) {
        const double t = seconds_of(h[i]);
        const double away = h[i].value(metric) - smooth[i - span.first];
        points.push_back({t, away});
        if (!std::isfinite(away) || t < shown_.from || t > shown_.to) continue;
        most = std::max(most, std::abs(away));
        squares += away * away;
        ++count;
    }
    const double scale = std::max(finest(metric), nice(most * 1.05 + 1e-12));
    const float middle = (area.top + area.bottom) / 2;
    const float half = (area.bottom - area.top) / 2 - 2;
    const auto to_y = [&](double v) { return middle - static_cast<float>(v / scale) * half; };

    paint_.frame(area, theme_.border);
    paint_.line(area.left, middle, area.right, middle, theme_.grid);
    paint_.text(std::format(L"What the filters took away from {}", metric_name(metric)),
                D2D1::RectF(area.left, area.top - 17, area.right - 110, area.top - 1), 12, theme_.text, Align::Left,
                Weight::Bold);
    const int places = std::min(metric_decimals(model.session.last() ? model.session.last()->type : DeviceType::USB,
                                                metric) + 1, 3);
    if (count) {
        paint_.text(std::format(L"{} {} rms", number(std::sqrt(squares / static_cast<double>(count)), places),
                                metric_unit(metric)),
                    D2D1::RectF(area.right - 108, area.top - 17, area.right, area.top - 1), 11.5f, theme_.muted,
                    Align::Right);
    }
    paint_.target()->PushAxisAlignedClip(area, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    trace(paint_, points, [&](double t) { return to_x(area, t); }, to_y, theme_.section, 1.0f, 1.0f);
    paint_.target()->PopAxisAlignedClip();
    const int ticks = scale >= 1 ? 0 : static_cast<int>(std::ceil(-std::log10(scale) - 1e-9));
    paint_.text(L"+" + number(scale, ticks), D2D1::RectF(area.left - 56, area.top - 2, area.left - 6, area.top + 14),
                11, theme_.muted, Align::Right);
    paint_.text(L"\u2212" + number(scale, ticks),
                D2D1::RectF(area.left - 56, area.bottom - 14, area.left - 6, area.bottom + 2), 11, theme_.muted,
                Align::Right);
}

// ---------------------------------------------------------------- scrolling

void Dashboard::draw_elsewhere(const Model& model, std::size_t index, const D2D1_RECT_F& plot,
                               const D2D1_RECT_F& taken) {
    const int number_of = static_cast<int>(index);
    if (number_of == active_ || model.session.history().empty()) return;
    // Only while looking back: with everything live there is nothing to find.
    if (chart_live(active_) && chart_live(number_of)) return;
    const Range there = chart_range(active_, model.session);
    // A chart that lies wholly inside the chosen one has nothing to point at.
    if (there.from <= shown_.from + 0.5 && there.to >= shown_.to - 0.5) return;

    const std::wstring name = std::format(L"Chart {}", active_ + 1);
    const auto label = [&](float left, const std::wstring& text) {
        const float width = paint_.width(text, 11.5f, Weight::Bold) + 16;
        const float furthest = std::max(plot.left, plot.right - width);
        left = std::clamp(left, plot.left, furthest);
        // Beside the name of the selection, if that is in the way.
        if (taken.right > taken.left && left < taken.right + 8 && left + width > taken.left - 8) {
            left = taken.right + 8 <= furthest ? taken.right + 8 : std::max(plot.left, taken.left - 8 - width);
        }
        // Above the plot, so that it hides none of the chart.
        const auto r = D2D1::RectF(left, plot.top - 15, left + width, plot.top);
        paint_.fill(r, theme_.text, 1.0f, 2);
        paint_.text(text, r, 11.5f, theme_.surface, Align::Center, Weight::Bold);
    };
    if (there.to > shown_.from && there.from < shown_.to) {
        const float from = std::clamp(to_x(plot, there.from), plot.left, plot.right);
        const float to = std::max(from + 2, std::clamp(to_x(plot, there.to), plot.left, plot.right));
        const auto r = D2D1::RectF(from, plot.top, to, plot.bottom);
        paint_.fill(r, theme_.text, 0.09f);
        paint_.frame(r, theme_.text, 1.8f);
        label(from, name + L" is here");
    } else if (there.to <= shown_.from) {
        label(plot.left + 6, std::format(L"\u25C2  {} is {} earlier", name, length(shown_.from - there.to)));
    } else {
        label(plot.right, std::format(L"{} is {} later  \u25B8", name, length(there.from - shown_.to)));
    }
}

void Dashboard::draw_timeline(const Model& model, D2D1_RECT_F area) {
    const History& h = model.session.history();
    // Keys on the right. Back to live keeps its place while it is not needed.
    const float live_left = area.right - 100;
    const float sync_left = live_left - 8 - 116;
    key_button(D2D1::RectF(sync_left, area.top + 8, sync_left + 116, area.top + 38),
               settings_.sync ? L"\u2713 Sync charts" : L"Sync charts", id::kSync, settings_.sync);
    if (scrolled_back()) {
        key_button(D2D1::RectF(live_left, area.top + 8, area.right, area.top + 38), L"Back to live", id::kLive);
    }
    area.right = sync_left - 8;

    paint_.fill(area, theme_.surface, 1.0f, 6);
    paint_.frame(area, theme_.border, 1, 6);
    paint_.text(L"Whole", D2D1::RectF(area.left + 12, area.top + 6, area.left + 58, area.top + 22), 11.5f, theme_.muted);
    paint_.text(L"log", D2D1::RectF(area.left + 12, area.top + 21, area.left + 58, area.top + 37), 11.5f, theme_.muted);

    track_ = D2D1::RectF(area.left + 60, area.top + 3, area.right - 12, area.bottom - 3);
    const Range full = full_range(model.session);
    const double whole = std::max(full.to - full.from, 1.0);
    const auto x_of = [&](double t) {
        const double part = std::clamp((t - full.from) / whole, 0.0, 1.0);
        return track_.left + static_cast<float>(part) * (track_.right - track_.left);
    };
    add_hit(track_, id::kTimeline);

    // Power over the whole log.
    std::vector<Point> points;
    points.reserve(h.size());
    double high = 0;
    for (const Reading& r : h) {
        const double v = r.value(Metric::Power);
        points.push_back({seconds_of(r), v});
        if (!std::isnan(v)) high = std::max(high, v);
    }
    const float bottom = area.top + 3 + kTrace;
    trace(paint_, points, x_of,
          [&](double v) { return bottom - static_cast<float>(high > 0 ? v / high : 0) * (kTrace - 4); },
          theme_.series[static_cast<std::size_t>(Metric::Power)], 0.7f, 1.0f);

    const std::vector<Window> list = windows(model.session);
    if (list.empty()) return;
    const auto names = [](const std::vector<int>& charts) {
        std::wstring text = charts.size() > 1 ? L"Charts " : L"Chart ";
        for (std::size_t i = 0; i < charts.size(); ++i) {
            text += (i ? L", " : L"") + std::to_wstring(charts[i] + 1);
        }
        return text;
    };

    // The chosen chart's window: drag it, or drag its edges to zoom.
    const float from = x_of(list[0].range.from);
    const float to = std::max(from + 4, x_of(list[0].range.to));
    const auto box = D2D1::RectF(from, area.top + 3, to, area.bottom - 3);
    paint_.fill(box, theme_.accent, 0.14f, 3);
    paint_.frame(box, theme_.accent, 2, 3);
    // A narrow box is all handle for the pointer otherwise: its edges move outside.
    const float shown = to - from;
    const float inside = shown >= 16 ? std::min(5.0f, shown / 4) : 0.0f;
    const float spare = shown >= 16 ? 0.0f : (16 - shown) / 2;
    add_hit(D2D1::RectF(from - spare, box.top, to + spare, box.bottom), id::kTimelineBox);

    // Where the other charts are.
    for (std::size_t i = 1; i < list.size(); ++i) {
        const float y = bottom + 3 + kLane * (i - 1);
        const float start = x_of(list[i].range.from);
        const float stop = std::max(start + 4, x_of(list[i].range.to));
        paint_.fill(D2D1::RectF(start, y + 2, stop, y + 5), theme_.muted, 0.75f, 1.5f);
        const std::wstring text = names(list[i].charts);
        const float width = paint_.width(text, 10, Weight::Bold) + 6;
        // Before the line, or after it, or on it, wherever there is room.
        float left = start - width >= track_.left ? start - width
                     : stop + width <= track_.right     ? stop + 2
                                                        : start + 4;
        // Never under the box of the chosen chart.
        if (left < to + 3 && left + width > from - 3 && from - 6 - width >= track_.left) left = from - 6 - width;
        const auto r = D2D1::RectF(left, y - 2, left + width, y + 9);
        if (left >= start && left < stop) paint_.fill(r, theme_.surface);
        add_hit(r, id::kTimelineLane, list[i].charts.front());
        paint_.text(text, r, 10, hovered(r) ? theme_.accent : theme_.muted, Align::Center, Weight::Bold);
    }

    paint_.fill(D2D1::RectF(from - 3, area.top + 8, from + 2, area.top + 24), theme_.accent, 1.0f, 2);
    paint_.fill(D2D1::RectF(to - 2, area.top + 8, to + 3, area.top + 24), theme_.accent, 1.0f, 2);

    add_hit(D2D1::RectF(from - spare - 6, box.top, from - spare + inside, box.bottom), id::kTimelineEdge, -1, 0);
    add_hit(D2D1::RectF(to + spare - inside, box.top, to + spare + 6, box.bottom), id::kTimelineEdge, -1, 1);

    const std::wstring tag = names(list[0].charts);
    const float tag_width = paint_.width(tag, 10.5f, Weight::Bold) + 12;
    const float left = to + 6 + tag_width <= track_.right ? to + 6
                       : from - 6 - tag_width >= track_.left   ? from - 6 - tag_width
                                                               : from + 8;
    const auto r = D2D1::RectF(left, area.top + 4, left + tag_width, area.top + 19);
    paint_.fill(r, theme_.accent, 1.0f, 3);
    paint_.text(tag, r, 10.5f, theme_.dark ? RGB(10, 20, 32) : RGB(255, 255, 255), Align::Center, Weight::Bold);
}

// ---------------------------------------------------------------- picture

D2D1_SIZE_F Dashboard::report_size(const Model&) const {
    const std::size_t written = annotations_.notes().size() + annotations_.sections().size();
    const float texts = written ? 40.0f + 22.0f * written : 0.0f;
    std::vector<Metric> listed;
    for (const auto& chart : settings_.charts.charts()) {
        for (const Metric m : chart) {
            if (std::find(listed.begin(), listed.end(), m) == listed.end()) listed.push_back(m);
        }
    }
    const float charts = settings_.charts.size() * (kReportChart + 8);
    return D2D1::SizeF(kReportWidth, 60 + charts + 74 + 22.0f * listed.size() + texts);
}

void Dashboard::draw_report(ID2D1RenderTarget* target, const Model& model) {
    if (!paint_.begin(target)) return;
    // A picture must not disturb what is on screen.
    const auto boxes = boxes_;
    const auto plots = plots_;
    const auto ranges = ranges_;
    const auto scales = scales_;
    const bool crowded = crowded_;
    interactive_ = false;
    const Range whole = visible_range(model.session);
    boxes_.clear();
    plots_.clear();
    scales_.clear();
    update_ranges(model.session);

    const History& h = model.session.history();
    const D2D1_SIZE_F size = report_size(model);
    target->Clear(d2d(theme_.background));
    paint_.text(model.device.empty() ? L"USB meter log" : model.device,
                D2D1::RectF(12, 8, size.width - 12, 34), 18, theme_.text, Align::Left, Weight::Bold);
    const Span visible = select(h, whole);
    if (visible.size()) {
        std::wstring line = std::format(L"Charts from {} to {}", clock_time(seconds_of(h[visible.first])),
                                        clock_time(seconds_of(h[visible.last - 1])));
        if (filtering(settings_.filters)) line += L", filtered: " + filter_text();
        paint_.text(line, D2D1::RectF(12, 34, size.width - 12, 54), 13, theme_.muted);
    }

    int right_axes = 0;
    for (const auto& chart : settings_.charts.charts()) {
        right_axes = std::max(right_axes, static_cast<int>(units_of(chart).size()) - 1);
    }
    float y = 60;
    for (std::size_t i = 0; i < settings_.charts.size(); ++i) {
        const auto box = D2D1::RectF(12, y, size.width - 12, y + kReportChart);
        boxes_.push_back(box);
        draw_chart(model, i, box, right_axes, true);
        y += kReportChart + 8;
    }

    draw_annotations(model);

    // Statistics of the channels that are on a chart.
    std::vector<Metric> listed;
    for (const auto& chart : settings_.charts.charts()) {
        for (const Metric m : chart) {
            if (std::find(listed.begin(), listed.end(), m) == listed.end()) listed.push_back(m);
        }
    }
    // Charts with their own time base give their channels their own window.
    bool mixed = false;
    Range range = listed.empty() ? whole : statistics_range(model.session, listed.front());
    for (const Metric m : listed) {
        const Range r = statistics_range(model.session, m);
        mixed |= r.from != range.from || r.to != range.to;
    }
    if (mixed) range = whole;
    const Span span = select(h, range);
    paint_.fill(D2D1::RectF(12, y, size.width - 12, size.height - 8), theme_.surface, 1.0f, 6);
    // What was written on the log, in full, whatever the charts had room for.
    if (!annotations_.empty()) {
        float row = y + 66 + 22.0f * listed.size();
        paint_.text(L"Notes and sections", D2D1::RectF(28, row, 400, row + 22), 13.5f, theme_.text, Align::Left,
                    Weight::Bold);
        for (std::size_t i = 0; i < annotations_.sections().size(); ++i) {
            const Section& s = annotations_.sections()[i];
            const Totals t = integrate(h, {s.from, s.to});
            row += 22;
            draw_tag(D2D1::RectF(28, row + 2, 46, row + 20), std::to_wstring(i + 1), false);
            paint_.text(from_utf8(s.name), D2D1::RectF(56, row, 420, row + 22), 13, theme_.text);
            paint_.text(std::format(L"{} to {}    {}    {:.2f} mAh    {:.4f} Wh", clock_time(s.from), clock_time(s.to),
                                    length(t.seconds), t.charge_mah, t.energy_wh),
                        D2D1::RectF(430, row, size.width - 28, row + 22), 13, theme_.text);
        }
        for (std::size_t i = 0; i < annotations_.notes().size(); ++i) {
            const Note& n = annotations_.notes()[i];
            row += 22;
            draw_pin(37, row + 11, i + 1);
            paint_.text(from_utf8(n.text), D2D1::RectF(56, row, 420, row + 22), 13, theme_.text);
            paint_.text(clock_time(n.time), D2D1::RectF(430, row, size.width - 28, row + 22), 13, theme_.text);
        }
    }
    if (span.size()) {
        const Totals t = integrate(h, range);
        paint_.text(std::format(L"Statistics from {} to {} ({}): {:.3f} mAh, {:.5f} Wh",
                                clock_time(seconds_of(h[span.first])), clock_time(seconds_of(h[span.last - 1])),
                                length(t.seconds), t.charge_mah, t.energy_wh),
                    D2D1::RectF(28, y + 8, size.width - 28, y + 30), 13.5f, theme_.text, Align::Left, Weight::Bold);
        const DeviceType type = h.back().type;
        const wchar_t* headings[4] = {L"Mean", L"Min", L"Max", L"Std dev"};
        float row = y + 34;
        for (int c = 0; c < 4; ++c) {
            paint_.text(headings[c], D2D1::RectF(200.0f + 130 * c, row, 300.0f + 130 * c, row + 20), 12, theme_.muted,
                        Align::Right);
        }
        if (mixed) paint_.text(L"Over", D2D1::RectF(720, row, 850, row + 20), 12, theme_.muted, Align::Right);
        for (const Metric m : listed) {
            row += 22;
            const Range own = statistics_range(model.session, m);
            const Summary s = summarize(h, m, own);
            paint_.text(std::format(L"{} ({})", metric_name(m), metric_unit(m)), D2D1::RectF(28, row, 220, row + 20), 13,
                        theme_.series[static_cast<std::size_t>(m)], Align::Left, Weight::Bold);
            if (!s.count) continue;
            const int places = metric_decimals(type, m);
            const std::wstring cells[4] = {number(s.mean, std::min(places + 1, 3)), number(s.min, places),
                                           number(s.max, places), number(s.deviation, std::min(places + 1, 3))};
            for (int c = 0; c < 4; ++c) {
                paint_.text(cells[c], D2D1::RectF(200.0f + 130 * c, row, 300.0f + 130 * c, row + 20), 13, theme_.text,
                            Align::Right);
            }
            if (mixed) {
                const Span inside = select(h, own);
                const double seconds = inside.size() ? seconds_of(h[inside.last - 1]) - seconds_of(h[inside.first]) : 0;
                paint_.text(length(seconds), D2D1::RectF(720, row, 850, row + 20), 13, theme_.text, Align::Right);
            }
        }
    }

    boxes_ = boxes;
    plots_ = plots;
    ranges_ = ranges;
    scales_ = scales;
    crowded_ = crowded;
    interactive_ = true;
}

}  // namespace um::ui
