// Notes and sections: how they are drawn on the charts and listed below them,
// and how they are written and removed. A note shows its text while there is
// room for all of them; a crowded chart shows numbers instead, and the list
// tells which is which.
#include <algorithm>
#include <cmath>
#include <format>

#include "dashboard.h"
#include "format.h"

namespace um::ui {
namespace {

constexpr float kNoteSize = 12.5f;
constexpr float kNoteHeight = 22.0f;
constexpr float kTagHeight = 18.0f;
constexpr float kPinRadius = 10.0f;
constexpr float kRow = 20.0f;
constexpr std::size_t kMostTexts = 8;  // on one chart
constexpr float kMostCovered = 0.2f;   // of a plot
constexpr std::size_t kLongest = 60;   // characters

bool overlaps(const D2D1_RECT_F& a, const D2D1_RECT_F& b) {
    return a.left < b.right + 3 && b.left < a.right + 3 && a.top < b.bottom + 3 && b.top < a.bottom + 3;
}

// Line breaks and tabs would not fit on one line.
std::wstring trimmed(std::wstring text) {
    for (wchar_t& c : text) {
        if (c < 32) c = L' ';
    }
    const auto first = text.find_first_not_of(L' ');
    if (first == std::wstring::npos) return {};
    text = text.substr(first, text.find_last_not_of(L' ') - first + 1);
    if (text.size() > kLongest) {
        text.resize(kLongest);
        if (IS_HIGH_SURROGATE(text.back())) text.pop_back();
    }
    return text;
}

}  // namespace

// ---------------------------------------------------------------- where things are

int Dashboard::home_of(const Note& note) const {
    const auto shows = [&](std::size_t i) { return note.time >= ranges_[i].from && note.time <= ranges_[i].to; };
    const std::size_t count = std::min(ranges_.size(), plots_.size());
    // Where it was written, else any chart with its channel, else any chart.
    const auto written = static_cast<std::size_t>(std::max(note.chart, 0));
    if (written < count && shows(written) && settings_.charts.contains(written, note.metric)) {
        return static_cast<int>(written);
    }
    for (std::size_t i = 0; i < count; ++i) {
        if (shows(i) && settings_.charts.contains(i, note.metric)) return static_cast<int>(i);
    }
    if (written < count && shows(written)) return static_cast<int>(written);
    for (std::size_t i = 0; i < count; ++i) {
        if (shows(i)) return static_cast<int>(i);
    }
    return -1;
}

std::optional<D2D1_POINT_2F> Dashboard::anchor_of(std::size_t chart, Metric metric, double time,
                                                  const Session& session) {
    if (chart >= plots_.size() || chart >= ranges_.size() || chart >= scales_.size()) return std::nullopt;
    const auto scale = std::find_if(scales_[chart].begin(), scales_[chart].end(),
                                    [&](const Scale& s) { return s.metric == metric; });
    const History& h = session.history();
    if (scale == scales_[chart].end() || h.empty()) return std::nullopt;

    const Range range = ranges_[chart];
    const D2D1_RECT_F& plot = plots_[chart];
    auto nearest = std::lower_bound(h.begin(), h.end(), time,
                                    [](const Reading& r, double t) { return seconds_of(r) < t; });
    if (nearest == h.end()) --nearest;
    if (nearest != h.begin() && time - seconds_of(*(nearest - 1)) < std::abs(seconds_of(*nearest) - time)) --nearest;
    if (std::abs(seconds_of(*nearest) - time) > std::max(kGapSeconds, (range.to - range.from) / 100)) {
        return std::nullopt;
    }
    double value = nearest->value(metric);
    if (const FilterChain& chain = chain_of(static_cast<int>(chart)); !chain.empty()) {
        // The same stretch as the trace that was drawn.
        Span span = select(h, range);
        if (span.first > 0) --span.first;
        if (span.last < h.size()) ++span.last;
        const auto at = static_cast<std::size_t>(nearest - h.begin());
        if (at >= span.first && at < span.last) value = filtered(h, metric, span, chain)[at - span.first];
    }
    if (std::isnan(value)) return std::nullopt;
    const float x = plot.left + static_cast<float>((time - range.from) / (range.to - range.from)) * (plot.right - plot.left);
    const float y = plot.bottom - static_cast<float>((value - scale->bottom) / (scale->top - scale->bottom)) *
                                      (plot.bottom - plot.top);
    return D2D1::Point2F(x, std::clamp(y, plot.top, plot.bottom));
}

Metric Dashboard::nearest_metric(std::size_t chart, double time, float y, const Session& session) {
    const ChartLayout::Chart& channels = settings_.charts.charts()[chart];
    Metric best = channels.front();
    float distance = 1e9f;
    for (const Metric m : channels) {
        const auto at = anchor_of(chart, m, time, session);
        if (at && std::abs(at->y - y) < distance) {
            distance = std::abs(at->y - y);
            best = m;
        }
    }
    return best;
}

std::optional<std::size_t> Dashboard::selected_section() const {
    if (!selection_) return std::nullopt;
    const auto& sections = annotations_.sections();
    for (std::size_t i = 0; i < sections.size(); ++i) {
        if (sections[i].from == selection_->from && sections[i].to == selection_->to) return i;
    }
    return std::nullopt;
}

void Dashboard::show_time(Range range, const Session& session) {
    const int charts = static_cast<int>(settings_.charts.size());
    std::vector<int> views = {-1};
    for (int i = 0; i < charts; ++i) {
        if (settings_.charts.time(static_cast<std::size_t>(i)).own() || !settings_.sync) views.push_back(i);
    }
    // The shortest chart that had to move leads, so the others stay around it.
    int lead = -1;
    double shortest = 0;
    for (const int view : views) {
        const Range now = chart_range(view, session);
        if (range.from >= now.from && range.to <= now.to) continue;
        const double span = std::max(now.to - now.from, (range.to - range.from) * 1.2);
        set_window(view, (range.from + range.to) / 2 - span / 2, span, session);
        int chart = view;
        // -1 stands for all charts on the common time base: the first of them.
        for (int i = 0; chart < 0 && i < charts; ++i) {
            if (!settings_.charts.time(static_cast<std::size_t>(i)).own()) chart = i;
        }
        if (chart >= 0 && (lead < 0 || span < shortest)) lead = chart, shortest = span;
    }
    if (lead >= 0) driver_ = lead;
    update_ranges(session);
}

// ---------------------------------------------------------------- drawing

void Dashboard::draw_section_bands(const D2D1_RECT_F& plot) {
    const auto& sections = annotations_.sections();
    for (std::size_t i = 0; i < sections.size(); ++i) {
        const Section& s = sections[i];
        if (s.to <= shown_.from || s.from >= shown_.to) continue;
        const float from = std::clamp(to_x(plot, s.from), plot.left, plot.right);
        const float to = std::clamp(to_x(plot, s.to), plot.left, plot.right);
        // Every other one is tinted, so that neighbours stay apart.
        paint_.fill(D2D1::RectF(from, plot.top, to, plot.bottom), theme_.section, i % 2 ? 0.05f : 0.11f);
        if (s.from >= shown_.from) paint_.line(from, plot.top, from, plot.bottom, theme_.section, 1.2f);
        if (s.to <= shown_.to) paint_.line(to, plot.top, to, plot.bottom, theme_.section, 1.2f);
    }
}

void Dashboard::draw_tag(D2D1_RECT_F r, const std::wstring& text, bool strong) {
    const COLORREF ink = theme_.dark ? RGB(10, 16, 24) : RGB(255, 255, 255);
    paint_.fill(r, strong ? theme_.accent : theme_.section, 1.0f, 3);
    paint_.text(text, r, 12, ink, Align::Center, Weight::Bold);
}

void Dashboard::draw_pin(float x, float y, std::size_t number, bool strong) {
    const auto circle = D2D1::Ellipse({x, y}, kPinRadius, kPinRadius);
    paint_.target()->FillEllipse(circle, paint_.brush(theme_.note));
    paint_.target()->DrawEllipse(circle, paint_.brush(strong ? theme_.accent : theme_.note_edge), strong ? 2.5f : 1.5f);
    paint_.text(std::to_wstring(number), D2D1::RectF(x - 14, y - 9, x + 14, y + 9), number > 99 ? 9.5f : 11.5f,
                theme_.text, Align::Center, Weight::Bold);
}

void Dashboard::draw_bubble(const Placed& placed, bool strong) {
    const D2D1_RECT_F& box = placed.box;
    if (placed.on_trace) {
        // A leader from the point on the trace to the nearest place of the text.
        const float x = std::clamp(placed.anchor.x, box.left, box.right);
        const float y = placed.anchor.y < box.top ? box.top : placed.anchor.y > box.bottom ? box.bottom : placed.anchor.y;
        paint_.line(placed.anchor.x, placed.anchor.y, x, y, theme_.note_edge, 1.4f);
        const auto dot = D2D1::Ellipse(placed.anchor, 4, 4);
        paint_.target()->FillEllipse(dot, paint_.brush(theme_.note));
        paint_.target()->DrawEllipse(dot, paint_.brush(theme_.note_edge), 1.8f);
    }
    paint_.fill(box, theme_.note, 1.0f, 5);
    paint_.frame(box, strong ? theme_.accent : theme_.note_edge, strong ? 2.0f : 1.0f, 5);
    const Note& note = annotations_.notes()[placed.note];
    paint_.text(from_utf8(note.text), D2D1::RectF(box.left + 8, box.top, box.right - 2, box.bottom), kNoteSize,
                theme_.text);
}

bool Dashboard::place_notes(const Model& model, const std::vector<D2D1_RECT_F>& taken, std::vector<Placed>& placed) {
    const auto& notes = annotations_.notes();
    std::vector<D2D1_RECT_F> busy = taken;
    std::vector<std::size_t> count(plots_.size(), 0);
    std::vector<float> covered(plots_.size(), 0);
    for (std::size_t i = 0; i < notes.size(); ++i) {
        const int home = home_of(notes[i]);
        if (home < 0) continue;
        const auto chart = static_cast<std::size_t>(home);
        const D2D1_RECT_F& plot = plots_[chart];
        const Range range = ranges_[chart];
        const float x = plot.left + static_cast<float>((notes[i].time - range.from) / (range.to - range.from)) *
                                        (plot.right - plot.left);
        const float y = plot.top + static_cast<float>(notes[i].level) * (plot.bottom - plot.top - kNoteHeight);
        const auto point = anchor_of(chart, notes[i].metric, notes[i].time, model.session);
        const float width = paint_.width(from_utf8(notes[i].text), kNoteSize) + 16;
        if (width > plot.right - plot.left - 8 || plot.bottom - plot.top < kNoteHeight + 8) return false;

        // At its own height if that is free, else a line or two up or down,
        // to the right of its moment or to the left.
        std::optional<D2D1_RECT_F> found;
        for (const float shift : {0.0f, 26.0f, -26.0f, 52.0f, -52.0f}) {
            for (const float left : {x + 14, x - 14 - width}) {
                const float top = std::clamp(y + shift, plot.top + 2, plot.bottom - kNoteHeight - 2);
                const float from = std::clamp(left, plot.left + 2, plot.right - width - 2);
                const auto box = D2D1::RectF(from, top, from + width, top + kNoteHeight);
                // Pushed back into the plot it must not end up over its own point.
                const bool hides = point && um::ui::contains(box, point->x, point->y);
                if (!found && !hides &&
                    std::none_of(busy.begin(), busy.end(), [&](const D2D1_RECT_F& r) { return overlaps(r, box); })) {
                    found = box;
                }
            }
        }
        if (!found) return false;
        covered[chart] += width * kNoteHeight;
        if (++count[chart] > kMostTexts ||
            covered[chart] > kMostCovered * (plot.right - plot.left) * (plot.bottom - plot.top)) {
            return false;
        }
        busy.push_back(*found);
        if (point) busy.push_back(D2D1::RectF(point->x - 4, point->y - 4, point->x + 4, point->y + 4));
        placed.push_back({i, home, point.value_or(D2D1::Point2F(x, y)), point.has_value(), *found});
    }
    return true;
}

void Dashboard::draw_annotations(const Model& model) {
    const std::size_t charts = std::min({plots_.size(), ranges_.size(), scales_.size()});
    const auto& sections = annotations_.sections();
    const auto& notes = annotations_.notes();
    if (lit_note_ && *lit_note_ >= notes.size()) lit_note_.reset();
    const auto x_of = [&](std::size_t chart, double t) {
        const D2D1_RECT_F& plot = plots_[chart];
        const Range range = ranges_[chart];
        return plot.left +
               static_cast<float>((t - range.from) / (range.to - range.from)) * (plot.right - plot.left);
    };

    // Where each section's name goes: on the first chart that shows its stretch
    // of time, and again on a chart that shows another time.
    struct Tag {
        std::size_t section;
        int chart;
        float left, room;
    };
    std::vector<Tag> tags;
    for (std::size_t c = 0; c < charts; ++c) {
        bool named = false;
        for (std::size_t before = 0; before < c; ++before) {
            named |= ranges_[before].from == ranges_[c].from && ranges_[before].to == ranges_[c].to;
        }
        if (named) continue;
        for (std::size_t i = 0; i < sections.size(); ++i) {
            if (sections[i].to <= ranges_[c].from || sections[i].from >= ranges_[c].to) continue;
            const float from = std::max(x_of(c, sections[i].from), plots_[c].left);
            const float to = std::min(x_of(c, sections[i].to), plots_[c].right);
            tags.push_back({i, static_cast<int>(c), from + 2, to - from - 4});
        }
    }
    const auto name_of = [&](std::size_t i) { return from_utf8(sections[i].name); };
    const auto name_width = [&](std::size_t i) { return paint_.width(name_of(i), 12, Weight::Bold) + 14; };

    // Texts if all of them fit, numbers if not.
    std::vector<D2D1_RECT_F> taken;
    for (const Tag& tag : tags) {
        const float top = plots_[static_cast<std::size_t>(tag.chart)].top + 2;
        const float width = std::min(name_width(tag.section), std::max(tag.room, 18.0f));
        taken.push_back(D2D1::RectF(tag.left, top, tag.left + width, top + kTagHeight));
    }
    std::vector<Placed> placed;
    crowded_ = !place_notes(model, taken, placed);

    // A dashed line marks the moment of a note on every chart that shows it.
    const auto mark = [&](double time) {
        for (std::size_t c = 0; c < charts; ++c) {
            if (time < ranges_[c].from || time > ranges_[c].to) continue;
            paint_.line(x_of(c, time), plots_[c].top, x_of(c, time), plots_[c].bottom, theme_.note_edge, 1.0f, 0.75f,
                        true);
        }
    };
    for (const Note& note : notes) mark(note.time);

    // Edges can be dragged.
    for (std::size_t c = 0; c < charts && interactive_; ++c) {
        const D2D1_RECT_F& plot = plots_[c];
        for (std::size_t i = 0; i < sections.size(); ++i) {
            for (int end = 0; end < 2; ++end) {
                const double t = end ? sections[i].to : sections[i].from;
                if (t < ranges_[c].from || t > ranges_[c].to) continue;
                const float x = x_of(c, t);
                const int place = static_cast<int>(i) * 2 + end;
                // Where two sections meet, each keeps its own side of the line.
                const float left = end ? x - 5 : x;
                const float right = end ? x : x + 5;
                const bool alone = end ? (i + 1 >= sections.size() || sections[i + 1].from != t)
                                       : (i == 0 || sections[i - 1].to != t);
                add_hit(D2D1::RectF(alone ? x - 4 : left, plot.top, alone ? x + 4 : right, plot.bottom),
                        id::kSectionEdge, static_cast<int>(c), place);
            }
        }
    }

    const auto selected = selected_section();
    std::optional<std::pair<std::wstring, D2D1_POINT_2F>> hint;
    for (const Tag& tag : tags) {
        const float top = plots_[static_cast<std::size_t>(tag.chart)].top + 2;
        const bool fits = name_width(tag.section) <= tag.room;
        const std::wstring label = fits && !crowded_ ? name_of(tag.section) : std::to_wstring(tag.section + 1);
        const float width = fits && !crowded_ ? name_width(tag.section) : paint_.width(label, 12, Weight::Bold) + 10;
        const auto r = D2D1::RectF(tag.left, top, tag.left + std::max(width, kTagHeight), top + kTagHeight);
        draw_tag(r, label, selected == tag.section);
        add_hit(r, id::kSectionTag, tag.chart, static_cast<int>(tag.section));
        if ((!fits || crowded_) && hovered(r)) hint = {name_of(tag.section), D2D1::Point2F(r.left, r.bottom + 4)};
    }

    if (!crowded_) {
        for (const Placed& p : placed) {
            // The text box of a note being written lies over its bubble.
            const bool typing = editing_ && editing_->kind == Editing::Kind::Note && editing_->index == p.note;
            draw_bubble(p, (interactive_ && lit_note_ == p.note) || hovered(p.box));
            if (!typing) add_hit(p.box, id::kNoteItem, p.chart, static_cast<int>(p.note));
        }
    } else {
        std::vector<D2D1_POINT_2F> pins;
        for (std::size_t i = 0; i < notes.size(); ++i) {
            const int home = home_of(notes[i]);
            if (home < 0) continue;
            const auto chart = static_cast<std::size_t>(home);
            const D2D1_RECT_F& plot = plots_[chart];
            const auto point = anchor_of(chart, notes[i].metric, notes[i].time, model.session);
            const float x = x_of(chart, notes[i].time);
            const float y = point ? point->y
                                  : plot.top + static_cast<float>(notes[i].level) * (plot.bottom - plot.top);
            // Above its point, below it if there is no room, and clear of other pins.
            const float way = y - 34 >= plot.top + kTagHeight ? -1.0f : 1.0f;
            D2D1_POINT_2F centre{x, y + way * 22};
            for (int step = 0; step < 4; ++step) {
                const bool clash = std::any_of(pins.begin(), pins.end(), [&](const D2D1_POINT_2F& p) {
                    return std::hypot(p.x - centre.x, p.y - centre.y) < 2 * kPinRadius;
                });
                if (!clash) break;
                centre.y += way * 2 * kPinRadius;
            }
            centre.y = std::clamp(centre.y, plot.top + kPinRadius, std::max(plot.top + kPinRadius, plot.bottom - kPinRadius));
            pins.push_back(centre);
            paint_.line(x, y, centre.x, centre.y, theme_.note_edge, 1.4f);
            const auto r = D2D1::RectF(centre.x - kPinRadius, centre.y - kPinRadius, centre.x + kPinRadius,
                                       centre.y + kPinRadius);
            draw_pin(centre.x, centre.y, i + 1, interactive_ && lit_note_ == i);
            add_hit(r, id::kNoteItem, home, static_cast<int>(i));
            if (hovered(r)) hint = {from_utf8(notes[i].text), D2D1::Point2F(r.right + 4, r.top)};
        }
    }

    // What is being written is marked before it exists.
    if (interactive_ && editing_ && editing_->kind == Editing::Kind::NewNote) {
        mark(editing_->note.time);
        const int home = home_of(editing_->note);
        if (home >= 0) {
            const auto point = anchor_of(static_cast<std::size_t>(home), editing_->note.metric, editing_->note.time,
                                         model.session);
            if (point) {
                const auto dot = D2D1::Ellipse(*point, 4.5f, 4.5f);
                paint_.target()->FillEllipse(dot, paint_.brush(theme_.note));
                paint_.target()->DrawEllipse(dot, paint_.brush(theme_.note_edge), 2);
            }
        }
    }

    draw_selection_keys();

    // The text behind a number.
    if (hint) {
        const float w = paint_.width(hint->first, kNoteSize) + 18;
        const float right = paint_.target()->GetSize().width - 4;
        const float left = std::min(hint->second.x, right - w);
        const auto r = D2D1::RectF(left, hint->second.y, left + w, hint->second.y + 26);
        paint_.fill(r, theme_.note, 1.0f, 5);
        paint_.frame(r, theme_.note_edge, 1, 5);
        paint_.text(hint->first, r, kNoteSize, theme_.text, Align::Center);
    }
}

// "Add section | Add note" on the time that was just dragged over.
void Dashboard::draw_selection_keys() {
    if (!interactive_ || !selection_ || editing_ || drag_ != Drag::None || toolbar_chart_ < 0) return;
    const auto chart = static_cast<std::size_t>(toolbar_chart_);
    if (chart >= plots_.size() || chart >= ranges_.size()) return;
    const D2D1_RECT_F& plot = plots_[chart];
    const Range range = ranges_[chart];
    if (selection_->to < range.from || selection_->from > range.to) return;
    const float middle = plot.left + static_cast<float>(((selection_->from + selection_->to) / 2 - range.from) /
                                                        (range.to - range.from)) *
                                         (plot.right - plot.left);
    const float width = 210;
    const float left = std::clamp(middle - width / 2, plot.left + 4, std::max(plot.left + 4, plot.right - width - 4));
    const float top = std::max(plot.top - 2, plot.bottom - 42);
    const auto panel = D2D1::RectF(left, top, left + width, top + 38);
    paint_.fill(panel, theme_.surface, 1.0f, 7);
    paint_.frame(panel, theme_.border, 1, 7);
    add_hit(panel, id::kNone);
    const bool free = annotations_.free_part(*selection_).has_value();
    key_button(D2D1::RectF(left + 4, top + 4, left + 110, top + 34), L"Add section", id::kAddSection, free, free);
    key_button(D2D1::RectF(left + 116, top + 4, left + width - 4, top + 34), L"Add note", id::kAddNote);
}

// The list below the charts: sections with what they measured, and notes.
void Dashboard::draw_list(const Model& model, D2D1_RECT_F area) {
    const History& h = model.session.history();
    const auto& sections = annotations_.sections();
    const auto& notes = annotations_.notes();
    list_area_ = D2D1::RectF(area.left, area.top + 36, area.right, area.bottom);
    list_split_ = area.left + (area.right - area.left) * 0.6f;

    // Messages show here too while the list is up.
    const std::wstring hint = !notice_.empty() ? notice_ : L"Click a row to find it, double-click to change its text.";
    paint_.text(hint, D2D1::RectF(area.left + 296, area.top + 8, area.right - 12, area.top + 32), 11.5f,
                notice_.empty() ? theme_.muted : theme_.text, Align::Right);
    if (annotations_.empty()) {
        paint_.text(L"Double-click a chart to write a note. Drag across it, then press Add section.",
                    D2D1::RectF(area.left, area.top + 36, area.right, area.bottom - 8), 13, theme_.muted, Align::Center);
        return;
    }

    const float head = area.top + 36;
    const float first_row = head + 20;
    const auto rows = static_cast<std::size_t>(std::max(1.0f, std::floor((area.bottom - 6 - first_row) / kRow)));
    const auto scrolled = [&](std::size_t& first, std::size_t size) {
        first = std::min(first, size > rows ? size - rows : 0);
        return std::min(size, first + rows);
    };
    const std::size_t sections_end = scrolled(first_section_, sections.size());
    const std::size_t notes_end = scrolled(first_note_, notes.size());

    // Sections. The numbers are given from the right; the name gets the rest.
    const float left = area.left + 12;
    const float right = list_split_ - 8;
    const bool wide = right - left > 500;
    const float wh = right - 4, mah = wh - 58, amps = mah - 58, span = amps - 58, from = span - 86;
    const float name_to = wide ? from - 66 : span - 86;
    const auto head_cell = [&](const wchar_t* label, float end) {
        paint_.text(label, D2D1::RectF(end - 90, head, end, head + 18), 11.5f, theme_.muted, Align::Right);
    };
    paint_.text(L"Section", D2D1::RectF(left + 26, head, name_to, head + 18), 11.5f, theme_.muted);
    if (wide) head_cell(L"From", from);
    head_cell(L"Length", span);
    head_cell(L"Mean A", amps);
    head_cell(L"mAh", mah);
    head_cell(L"Wh", wh);
    const auto selected = selected_section();
    float y = first_row;
    for (std::size_t i = first_section_; i < sections_end; ++i, y += kRow) {
        const Section& s = sections[i];
        const auto r = D2D1::RectF(left - 4, y, right, y + kRow);
        add_hit(r, id::kSectionRow, -1, static_cast<int>(i));
        if (selected == i) {
            paint_.fill(r, theme_.accent, 0.12f, 3);
        } else if (hovered(r)) {
            paint_.fill(r, theme_.surface_hover, 1.0f, 3);
        }
        draw_tag(D2D1::RectF(left, y + 1, left + 18, y + 19), std::to_wstring(i + 1), selected == i);
        paint_.text(from_utf8(s.name), D2D1::RectF(left + 26, y, name_to, y + kRow), 12.5f, theme_.text);
        const Totals t = integrate(h, {s.from, s.to});
        const Summary current = summarize(h, Metric::Current, {s.from, s.to});
        const auto cell = [&](const std::wstring& value, float end) {
            paint_.text(value, D2D1::RectF(end - 90, y, end, y + kRow), 12.5f, theme_.text, Align::Right);
        };
        if (wide) cell(clock_time(s.from), from);
        cell(length(s.to - s.from), span);
        cell(current.count ? number(current.mean, 2) : number(std::nan(""), 0), amps);
        cell(number(t.charge_mah, t.charge_mah < 100 ? 1 : 0), mah);
        cell(number(t.energy_wh, t.energy_wh < 10 ? 3 : 1), wh);
    }
    if (sections.empty()) {
        paint_.text(L"Drag across a chart, then press Add section.",
                    D2D1::RectF(left, first_row, right, first_row + kRow), 12.5f, theme_.muted);
    }

    // Notes.
    paint_.line(list_split_, head + 2, list_split_, area.bottom - 8, theme_.border);
    const float note_left = list_split_ + 10;
    const float note_right = area.right - 12;
    paint_.text(L"Note", D2D1::RectF(note_left + 28, head, note_right, head + 18), 11.5f, theme_.muted);
    paint_.text(L"At", D2D1::RectF(note_right - 90, head, note_right - 4, head + 18), 11.5f, theme_.muted,
                Align::Right);
    y = first_row;
    for (std::size_t i = first_note_; i < notes_end; ++i, y += kRow) {
        const auto r = D2D1::RectF(note_left - 4, y, note_right, y + kRow);
        add_hit(r, id::kNoteRow, -1, static_cast<int>(i));
        if (lit_note_ == i) {
            paint_.fill(r, theme_.accent, 0.12f, 3);
        } else if (hovered(r)) {
            paint_.fill(r, theme_.surface_hover, 1.0f, 3);
        }
        draw_pin(note_left + 9, y + kRow / 2, i + 1, lit_note_ == i);
        paint_.text(from_utf8(notes[i].text), D2D1::RectF(note_left + 28, y, note_right - 66, y + kRow), 12.5f,
                    theme_.text);
        paint_.text(clock_time(notes[i].time), D2D1::RectF(note_right - 90, y, note_right - 4, y + kRow), 12.5f,
                    theme_.text, Align::Right);
    }
    if (notes.empty()) {
        paint_.text(L"Double-click a chart to write one.",
                    D2D1::RectF(note_left, first_row, note_right, first_row + kRow), 12.5f, theme_.muted);
    }

    // More than fit: the wheel scrolls.
    const auto more = [&](std::size_t size, float end) {
        if (size <= rows) return;
        paint_.text(std::format(L"wheel: {} more", size - rows), D2D1::RectF(end - 120, head, end, head + 18), 11,
                    theme_.accent, Align::Right);
    };
    more(sections.size(), name_to);
    more(notes.size(), note_right - 40);
}

// ---------------------------------------------------------------- writing

void Dashboard::begin_note(int chart, double time, float y, const Session& session) {
    const History& h = session.history();
    const auto c = static_cast<std::size_t>(std::max(chart, 0));
    if (h.empty() || c >= plots_.size() || c >= ranges_.size() || c >= settings_.charts.size()) return;
    if (annotations_.notes().size() >= Annotations::kMost) {
        notice_ = std::format(L"A log holds at most {} notes.", Annotations::kMost);
        return;
    }
    const D2D1_RECT_F plot = plots_[c];
    Editing editing;
    editing.kind = Editing::Kind::NewNote;
    editing.note.time = std::clamp(time, seconds_of(h.front()), seconds_of(h.back()));
    editing.note.chart = static_cast<int>(c);
    editing.note.metric = nearest_metric(c, editing.note.time, y, session);
    // The text goes a little below where it was asked for.
    editing.note.level = std::clamp((y + 16 - plot.top) / std::max(1.0f, plot.bottom - plot.top - kNoteHeight), 0.0f, 1.0f);
    const Range range = ranges_[c];
    const float x = plot.left + static_cast<float>((editing.note.time - range.from) / (range.to - range.from)) *
                                    (plot.right - plot.left);
    const float width = 300;
    const float left = std::clamp(x + 14, plot.left, std::max(plot.left, plot.right - width));
    const float top = plot.top + static_cast<float>(editing.note.level) * (plot.bottom - plot.top - kNoteHeight);
    editing.box = D2D1::RectF(left, top - 2, left + width, top + 24);
    editing_ = editing;
    toolbar_chart_ = -1;
}

bool Dashboard::begin_section() {
    if (!selection_) return false;
    const auto part = annotations_.free_part(*selection_);
    if (!part) {
        notice_ = L"That time is in a section already.";
        return false;
    }
    Editing editing;
    editing.kind = Editing::Kind::NewSection;
    editing.range = *part;
    editing.text = std::format(L"Section {}", annotations_.sections().size() + 1);
    // At the top of the chart the selection was dragged on, else of the first.
    const auto c = static_cast<std::size_t>(std::max(toolbar_chart_, 0));
    if (c >= plots_.size() || c >= ranges_.size()) return false;
    const D2D1_RECT_F& plot = plots_[c];
    const Range range = ranges_[c];
    const float x = plot.left + static_cast<float>((part->from - range.from) / (range.to - range.from)) *
                                    (plot.right - plot.left);
    const float width = 240;
    const float left = std::clamp(x + 2, plot.left, std::max(plot.left, plot.right - width));
    editing.box = D2D1::RectF(left, plot.top + 2, left + width, plot.top + 28);
    editing_ = editing;
    return true;
}

void Dashboard::edit_note(std::size_t index) {
    if (index >= annotations_.notes().size()) return;
    cancel_drag();
    Editing editing;
    editing.kind = Editing::Kind::Note;
    editing.index = index;
    editing.text = from_utf8(annotations_.notes()[index].text);
    // Over its bubble or pin, or over its row in the list.
    for (const Hit& hit : hits_) {
        const Target& t = hit.target;
        if ((t.command != id::kNoteItem && t.command != id::kNoteRow) || t.metric != static_cast<int>(index)) continue;
        const float width = std::max(300.0f, t.rect.right - t.rect.left);
        const float left = std::max(0.0f, std::min(t.rect.left, list_area_.right > 0 ? list_area_.right - width : t.rect.left));
        editing.box = D2D1::RectF(left, t.rect.top - 2, left + width, t.rect.top + 24);
        break;
    }
    if (editing.box.right == 0 && !plots_.empty()) {
        editing.box = D2D1::RectF(plots_[0].left + 20, plots_[0].top + 30, plots_[0].left + 320, plots_[0].top + 56);
    }
    lit_note_ = index;
    editing_ = editing;
}

void Dashboard::edit_section(std::size_t index) {
    if (index >= annotations_.sections().size()) return;
    cancel_drag();
    Editing editing;
    editing.kind = Editing::Kind::Section;
    editing.index = index;
    editing.text = from_utf8(annotations_.sections()[index].name);
    for (const Hit& hit : hits_) {
        const Target& t = hit.target;
        if ((t.command != id::kSectionTag && t.command != id::kSectionRow) || t.metric != static_cast<int>(index)) {
            continue;
        }
        editing.box = D2D1::RectF(t.rect.left, t.rect.top - 2, t.rect.left + 240, t.rect.top + 24);
        break;
    }
    if (editing.box.right == 0 && !plots_.empty()) {
        editing.box = D2D1::RectF(plots_[0].left + 2, plots_[0].top + 2, plots_[0].left + 242, plots_[0].top + 28);
    }
    editing_ = editing;
}

void Dashboard::commit_edit(const std::wstring& typed) {
    if (!editing_) return;
    const Editing editing = *editing_;
    editing_.reset();
    const std::wstring text = trimmed(typed);
    switch (editing.kind) {
        case Editing::Kind::NewNote:
            if (!text.empty()) {
                um::Note note = editing.note;
                note.text = to_utf8(text);
                annotations_.add_note(note);
            }
            break;
        case Editing::Kind::Note:
            // Cleared out, it keeps its text: removing is done with Delete.
            if (!text.empty() && editing.index < annotations_.notes().size()) {
                um::Note note = annotations_.notes()[editing.index];
                note.text = to_utf8(text);
                annotations_.change_note(editing.index, note);
            }
            break;
        case Editing::Kind::NewSection:
            if (!annotations_.add_section(editing.range, to_utf8(text.empty() ? editing.text : text)) &&
                annotations_.sections().size() >= Annotations::kMost) {
                notice_ = std::format(L"A log holds at most {} sections.", Annotations::kMost);
            }
            toolbar_chart_ = -1;
            break;
        case Editing::Kind::Section:
            if (!text.empty()) annotations_.rename_section(editing.index, to_utf8(text));
            break;
        case Editing::Kind::Preset: commit_preset(text); break;
        case Editing::Kind::Value: commit_value(editing, text); break;
    }
}

void Dashboard::remove_note(std::size_t index) {
    if (annotations_.remove_note(index)) lit_note_.reset();
    editing_.reset();
}

void Dashboard::remove_section(std::size_t index) {
    annotations_.remove_section(index);
    editing_.reset();
}

void Dashboard::select_section(std::size_t index, const Session& session) {
    if (index >= annotations_.sections().size()) return;
    const Section& s = annotations_.sections()[index];
    selection_ = Range{s.from, s.to};
    scope_ = 1;
    toolbar_chart_ = -1;
    show_time(*selection_, session);
}

std::wstring Dashboard::section_statistics(std::size_t index, const Session& session) const {
    const History& h = session.history();
    if (index >= annotations_.sections().size() || h.empty()) return L"";
    const Section& s = annotations_.sections()[index];
    const Range range{s.from, s.to};
    const Totals totals = integrate(h, range);
    std::wstring text = std::format(L"{}: {} to {} ({})\r\n", from_utf8(table_cell(s.name)), clock_time(s.from), clock_time(s.to),
                                    length(totals.seconds));
    text += std::format(L"Charge {:.3f} mAh, energy {:.5f} Wh (integrated)\r\n\r\n", totals.charge_mah,
                        totals.energy_wh);
    text += L"Channel\tUnit\tMean\tMin\tMax\tStd dev\r\n";
    for (const Metric m : channels_of(h.back().type)) {
        const Summary summary = summarize(h, m, range);
        if (!summary.count) continue;
        text += std::format(L"{}\t{}\t{:.4f}\t{:.4f}\t{:.4f}\t{:.4f}\r\n", metric_name(m), metric_unit(m),
                            summary.mean, summary.min, summary.max, summary.deviation);
    }
    return text;
}

bool Dashboard::double_click(float x, float y, const Session& session) {
    pointer_ = D2D1::Point2F(x, y);
    cancel_drag();
    if (const Hit* hit = hit_at(x, y)) {
        const Target target = hit->target;
        const auto place = static_cast<std::size_t>(std::max(target.metric, 0));
        if (target.command == id::kNoteItem || target.command == id::kNoteRow) {
            edit_note(place);
            return true;
        }
        if (target.command == id::kSectionTag || target.command == id::kSectionRow) {
            edit_section(place);
            return true;
        }
        return false;
    }
    const int chart = chart_under_plot(x, y);
    if (chart < 0 || session.history().empty()) return false;
    selection_.reset();
    if (scope_ == 1) scope_ = 0;
    begin_note(chart, to_time(chart, x), y, session);
    return true;
}

}  // namespace um::ui
