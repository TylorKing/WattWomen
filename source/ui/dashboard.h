// The window's content: command bar, channel list, charts and results. It draws
// everything, does its own hit testing and holds the view state, including the
// drag and drop of channels. It only needs an ID2D1RenderTarget, so it can be
// drawn into a picture and tested without a window.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "../core/annotations.h"
#include "../core/charts.h"
#include "../core/filters.h"
#include "../core/logfile.h"
#include "../core/session.h"
#include "painter.h"

namespace um::ui {

// Command numbers. Keys, menus, shortcuts and tests all use these.
namespace id {
constexpr int kNone = 0;
// Carried out by the application.
constexpr int kConnect = 101;
constexpr int kClear = 102;
constexpr int kPause = 103;
constexpr int kSaveCsv = 104;  // the selection, or the whole log without one
constexpr int kTheme = 105;
constexpr int kFilterMenu = 106;
constexpr int kMeterMenu = 107;
constexpr int kFileMenu = 108;
constexpr int kSaveCsvWindow = 111;
constexpr int kSaveCsvAll = 112;
constexpr int kSaveImage = 200;
constexpr int kCopyStats = 201;
constexpr int kLayoutChanged = 210;  // charts were rearranged: remember it
constexpr int kContextMenu = 211;    // the focused thing asks for its menu
constexpr int kNew = 120;
constexpr int kOpen = 121;
constexpr int kSave = 122;
constexpr int kSaveAs = 123;
constexpr int kMeterFirst = 300;     // + um::Command
// Carried out by the dashboard itself.
constexpr int kLive = 109;
constexpr int kSync = 124;  // the charts scroll together, or each on its own
constexpr int kTimeBaseFirst = 400;
// + um::Filter: that filter alone, with its standard values, on the charts
// without their own; + Filter::Off removes all.
constexpr int kFilterFirst = 430;
// The filter panel. In a Target, chart = the step and metric = its value.
constexpr int kChartFilter = 690;  // the key on a chart that opens the panel there
constexpr int kPanelClose = 700;
constexpr int kPanelAll = 701;  // the two tabs: all charts, the chosen chart
constexpr int kPanelChart = 702;
constexpr int kPresetMenu = 703;
constexpr int kPresetSave = 704;
constexpr int kChainClear = 705;
constexpr int kChainFollow = 706;  // the chart follows all charts again
constexpr int kStepAdd = 707;      // opens the menu of filters
constexpr int kStepKind = 708;     // opens the menu that replaces a step's filter
constexpr int kStepHeader = 709;
constexpr int kStepSwitch = 710;
constexpr int kStepRemove = 711;
constexpr int kStepSlider = 712;
constexpr int kStepValue = 713;    // the box with the number
constexpr int kStepOption = 714;   // two keys, + the choice
constexpr int kFilterChanged = 716;
constexpr int kAddStepFirst = 720;       // + um::Filter
constexpr int kSetKindFirst = 730;       // + um::Filter
constexpr int kPresetFirst = 800;        // + place in preset_names()
constexpr int kPresetDeleteFirst = 840;  // + place among the own presets
constexpr int kScopeFirst = 460;  // window, selection, whole log
constexpr int kIntervalFirst = 490;
constexpr int kTabFirst = 470;    // what is below the charts: summary, notes and sections
constexpr int kAddSection = 480;  // over the selected time
constexpr int kAddNote = 481;     // in the selection, under the pointer or at the latest reading
// Things in the window that are not commands.
constexpr int kChannel = 500;     // a block in the channel list
constexpr int kChip = 501;        // a channel's box on a chart
constexpr int kCloseChart = 502;  // the cross of a chart
constexpr int kChartTimeMenu = 503;  // the time base key of a chart
// The metric of these targets is the place of the note or section.
constexpr int kNoteItem = 504;     // a note on a chart
constexpr int kSectionTag = 505;   // the name of a section on a chart
constexpr int kSectionEdge = 506;  // where a section starts or ends: place * 2 + end
constexpr int kNoteRow = 507;      // in the list below the charts
constexpr int kSectionRow = 508;
constexpr int kPlot = 509;         // a free place on a chart, for its menu
// The timeline below the charts: its free track, the box of the chosen chart's
// window, that box's edges (metric 0 = left, 1 = right) and the lines that show
// where the other charts are (chart = the first of them).
constexpr int kTimeline = 510;
constexpr int kTimelineBox = 511;
constexpr int kTimelineEdge = 512;
constexpr int kTimelineLane = 513;
// + chart * 10 + time base, or + kFollow to follow the window again.
constexpr int kChartTimeFirst = 600;
constexpr int kFollow = 9;
}  // namespace id

enum class Link { Idle, Connecting, Connected };

// What the window shows, apart from its own view state.
struct Model {
    const Session& session;
    Link link = Link::Idle;
    std::wstring device;
    bool silent = false;  // connected, but nothing received yet
    bool can_send = false;
    std::wstring file;  // the name of the log's file, if it has one
};

// Filters kept under a name.
struct FilterPreset {
    std::wstring name;
    FilterChain chain;
};
constexpr std::size_t kMaxPresets = 12;
constexpr std::size_t kLongestPresetName = 30;

// The presets that come with the program.
const std::vector<FilterPreset>& built_in_presets();
const wchar_t* filter_name(Filter kind);
// "Off", "S\u2013G 20 s" or "2 filters".
std::wstring chain_label(const FilterChain& chain);

// Choices that are remembered between runs.
struct Settings {
    bool dark = false;
    int time_base = 2;     // index into the time-base keys
    FilterChain filters;   // of the charts without their own
    std::vector<FilterPreset> presets;  // the user's own
    int csv_interval = 0;  // index into the CSV row choices
    bool sync = true;      // the charts scroll together
    ChartLayout charts = ChartLayout::standard();
};

// A note or section whose text is being typed.
struct Editing {
    enum class Kind { NewNote, Note, NewSection, Section, Preset, Value };
    Kind kind = Kind::NewNote;
    std::size_t index = 0;  // the note or section being changed
    um::Note note;          // the note to add
    Range range;            // of the section to add
    D2D1_RECT_F box{};      // where the text box belongs
    std::wstring text;      // what it holds at first
    std::size_t value = 0;  // of the filter step `index`; kAlpha for its \u03B1
};
constexpr std::size_t kAlpha = FilterStep::kValues;

// Something that can be pointed at.
struct Target {
    int command = id::kNone;
    int chart = -1;
    int metric = -1;
    D2D1_RECT_F rect{};
};

enum class Pointer { Arrow, Hand, Cross, Move, Resize };

class Dashboard {
public:
    Settings& settings() { return settings_; }
    const Settings& settings() const { return settings_; }
    const Theme& theme() const { return theme_; }
    // Takes over settings as they were remembered; time windows start afresh.
    void apply_settings();
    // Only light or dark, leaving what the charts show alone.
    void apply_colours() { theme_ = make_theme(settings_.dark); }

    void draw(ID2D1RenderTarget* target, D2D1_SIZE_F size, const Model& model);
    // The picture to save: the charts and their statistics.
    D2D1_SIZE_F report_size(const Model& model) const;
    void draw_report(ID2D1RenderTarget* target, const Model& model);

    // The filters a chart uses: its own, else those of all charts.
    const FilterChain& chain_of(int chart) const;
    // "spike removal 5 s, then Savitzky\u2013Golay 20 s", empty without a filter.
    std::wstring filter_text(const FilterChain& chain) const;
    std::wstring filter_text() const { return filter_text(settings_.filters); }
    // The filter panel.
    bool panel_open() const { return panel_open_; }
    const FilterChain& panel_chain() const;
    int menu_step() const { return menu_step_; }
    // The built-in presets, then the user's.
    std::vector<std::wstring> preset_names() const;

    // Runs a command that only changes the view. Returns false for the others.
    bool activate(int command, const Session& session);
    // Forgets zoom, selection, notes and sections, for a new log.
    void reset_view();

    // Notes and sections of the log, and how it is shown, as they go into a file.
    Annotations& annotations() { return annotations_; }
    const Annotations& annotations() const { return annotations_; }
    ViewState view_state() const;
    void restore(const ViewState& view);

    // Writing a note or naming a section: the window shows a text box for
    // editing() and hands over what was typed.
    const std::optional<Editing>& editing() const { return editing_; }
    void commit_edit(const std::wstring& text);
    void cancel_edit() { editing_.reset(); }
    void edit_note(std::size_t index);
    void edit_section(std::size_t index);
    // A new note on a chart at this time, its text at this height on screen.
    void begin_note(int chart, double time, float y, const Session& session);
    // Names the selected time, if part of it is still free.
    bool begin_section();
    void remove_note(std::size_t index);
    void remove_section(std::size_t index);
    void select_section(std::size_t index, const Session& session);
    std::wstring section_statistics(std::size_t index, const Session& session) const;
    // False if the click is an ordinary one after all.
    bool double_click(float x, float y, const Session& session);
    // The time under a horizontal position on a chart.
    double to_time(int chart, float x) const;
    // Whether notes are drawn as numbers because there is no room for their text.
    bool crowded() const { return crowded_; }

    // Input in DIPs. The results are commands to run, or id::kNone.
    int mouse_down(float x, float y, const Session& session);
    void mouse_move(float x, float y, const Session& session);
    int mouse_up(float x, float y);
    void right_down(float x, float y);
    // Returns what was right-clicked, unless the button was used to scroll.
    Target right_up(float x, float y);
    void mouse_leave();
    // Scrolls in time, or zooms if `zooming` (Ctrl).
    void mouse_wheel(float x, float y, int delta, bool zooming, const Session& session);
    int key(UINT virtual_key, bool shift, const Session& session);
    void cancel_drag();
    // Esc during a drag: a note or edge goes back to where it was.
    void abort_drag();
    bool dragging() const { return drag_ != Drag::None; }
    Pointer pointer() const;

    Target focused() const;
    std::optional<D2D1_RECT_F> rect_of(int command, int chart = -1, int metric = -1) const;
    D2D1_RECT_F plot_rect(std::size_t chart) const;
    D2D1_RECT_F chart_rect(std::size_t chart) const;
    D2D1_RECT_F strip_rect() const { return strip_; }
    D2D1_RECT_F remove_rect() const { return remove_; }  // empty unless there is something to remove

    // The box whose mean, min and max are marked in its chart.
    void toggle_marks(int chart, int metric);
    bool marks(int chart, int metric) const { return marked_chart_ == chart && marked_metric_ == metric; }

    std::optional<Range> selection() const;
    // What a chart showed when last drawn or moved.
    Range chart_time(std::size_t chart) const { return chart < ranges_.size() ? ranges_[chart] : Range{}; }
    // The chart whose window the timeline shows and the keys move.
    int active_chart() const { return active_; }
    // The chart whose time base key was pressed last.
    int menu_chart() const { return menu_chart_; }
    CsvOptions export_options(int command, const Session& session) const;
    std::wstring statistics_text(const Session& session) const;
    void set_notice(std::wstring text) { notice_ = std::move(text); }

private:
    enum class Drag { None, Select, Pan, Channel, Chip, Note, Edge, Window, WindowLeft, WindowRight, Slider, Step };
    struct Hit {
        Target target;
        bool enabled;
    };
    struct Axis;
    // The scale a channel had on a chart when it was drawn.
    struct Scale {
        Metric metric;
        double bottom, top;
    };
    // A note as it is laid out on one frame.
    struct Placed {
        std::size_t note;
        int chart;
        D2D1_POINT_2F anchor;  // the point of the trace it is about
        bool on_trace;
        D2D1_RECT_F box;  // its text
    };
    // A filtered trace or a tuning, kept until the log or the filter changes.
    struct LogState {
        std::size_t size = 0;
        double first = 0, last = 0;
        bool operator==(const LogState&) const = default;
    };
    struct Filtered {
        Metric metric;
        Span span;
        FilterChain chain;
        LogState log;
        std::vector<double> values;
    };
    struct Tuned {
        Metric metric;
        FilterChain before;
        LogState log;
        KalmanTuning tuning;
    };
    static LogState state_of(const History& history);
    const std::vector<double>& filtered(const History& history, Metric metric, Span span, const FilterChain& chain);
    // What the Kalman filter after the steps `before` chooses for a channel.
    KalmanTuning tuning(const History& history, Metric metric, const FilterChain& before);
    std::wstring tuning_text(const Model& model);

    // Whether the panel edits the chosen chart's own filters.
    bool panel_own() const;
    // The chain a change in the panel goes to; a chart that followed gets its own.
    FilterChain& edit_chain();
    void open_panel(bool chart_tab);
    // The chart that shows what the panel does, -1 for none.
    int inspected_chart() const;
    Metric inspected_metric(std::size_t chart) const;
    void draw_panel(const Model& model, D2D1_RECT_F area);
    // One step as a card; returns where it ends.
    float draw_step(const Model& model, std::size_t index, D2D1_RECT_F card);
    void draw_step_response(const Model& model, D2D1_RECT_F area);
    void panel_hit(D2D1_RECT_F r, int command, int step = -1, int value = -1, bool enabled = true);
    // A click or Enter on a part of a step; false if it is none.
    bool press_step(const Target& target);
    void slide(float x);
    void set_value(std::size_t step, std::size_t value, double to);
    void nudge(std::size_t step, std::size_t value, int notches);
    bool panel_command(int command, const Session& session);
    // Below a chart: what its filters took away, and the legend of its traces.
    void draw_residual(const Model& model, std::size_t index, const D2D1_RECT_F& area);
    bool draw_legend(Metric metric, const D2D1_RECT_F& room, bool between, bool backed = false);
    // Whether the picked step's own result differs from the chain's.
    bool picked_between(const FilterChain& chain) const;
    void commit_value(const Editing& editing, std::wstring text);
    void commit_preset(const std::wstring& name);

    void draw_command_bar(const Model& model, float width);
    void draw_channels(const Model& model, D2D1_RECT_F area);
    void draw_charts(const Model& model, D2D1_RECT_F area);
    // One chart. `right_axes` makes room for the same number of scales on all.
    void draw_chart(const Model& model, std::size_t index, D2D1_RECT_F box, int right_axes, bool times);
    void draw_results(const Model& model, D2D1_RECT_F area);
    void draw_summary(const Model& model, D2D1_RECT_F area);
    void draw_list(const Model& model, D2D1_RECT_F area);
    void draw_drag();
    // The whole log with the window of the chosen chart, to scroll and resize.
    void draw_timeline(const Model& model, D2D1_RECT_F area);
    // On a chart, where the chosen chart is looking.
    void draw_elsewhere(const Model& model, std::size_t index, const D2D1_RECT_F& plot, const D2D1_RECT_F& taken);
    // Charts that show the same time, grouped; the chosen chart's group first.
    struct Window {
        Range range;
        std::vector<int> charts;
    };
    std::vector<Window> windows(const Session& session) const;
    // Notes and section names, on top of all charts.
    void draw_annotations(const Model& model);
    // Tint and borders of the sections, behind the traces.
    void draw_section_bands(const D2D1_RECT_F& plot);
    void draw_bubble(const Placed& placed, bool strong);
    void draw_pin(float x, float y, std::size_t number, bool strong = false);
    void draw_tag(D2D1_RECT_F r, const std::wstring& text, bool strong);
    void draw_selection_keys();
    // Lays the texts of all notes out; false if they do not fit.
    bool place_notes(const Model& model, const std::vector<D2D1_RECT_F>& taken, std::vector<Placed>& placed);
    // The chart a note's text belongs on, -1 if its time is nowhere on screen.
    int home_of(const Note& note) const;
    // Where a channel's trace on a chart is at a time.
    std::optional<D2D1_POINT_2F> anchor_of(std::size_t chart, Metric metric, double time, const Session& session);
    Metric nearest_metric(std::size_t chart, double time, float y, const Session& session);
    // Scrolls the charts that do not show this time.
    void show_time(Range range, const Session& session);
    std::optional<std::size_t> selected_section() const;

    void key_button(D2D1_RECT_F r, const std::wstring& label, int command, bool lit = false, bool enabled = true);
    // Joined keys of which one is selected. Returns the right edge.
    float segmented(float x, float y, const std::vector<std::wstring>& labels, int first_command, int selected,
                    float cell, int disabled = -1);
    float chip_width(Metric metric);
    void chip(float x, float y, Metric metric, float alpha = 1.0f);
    void add_hit(D2D1_RECT_F r, int command, int chart = -1, int metric = -1, bool enabled = true);
    bool hovered(const D2D1_RECT_F& r) const;
    const Hit* hit_at(float x, float y) const;
    // The chart under a point; size() for the new-chart strip, -1 elsewhere.
    static constexpr int kOnRemove = -2;  // a drop target besides the charts and the strip
    int drop_target(float x, float y) const;
    bool removing() const;
    std::vector<std::size_t> charts_with(Metric metric) const;
    bool leaves(int chart, Metric metric) const;  // letting go here would take it off that chart
    void draw_drop_field(const D2D1_RECT_F& area, bool over, COLORREF lit, const wchar_t* text);

    Range full_range(const Session& session) const;
    // What one chart shows; -1 is the window's own time base.
    Range chart_range(int chart, const Session& session) const;
    // From the earliest to the latest time on any chart.
    Range visible_range(const Session& session) const;
    // What mean, min and max of a channel refer to.
    Range statistics_range(const Session& session, Metric metric) const;
    bool same_times(const Session& session) const;
    bool scrolled_back() const;
    int effective_scope() const;
    void update_ranges(const Session& session);
    // Whether a chart's right edge follows new readings; -1 is the window itself.
    bool chart_live(int chart) const;
    void set_window(int chart, double from, double span, const Session& session);
    // After the user moved this chart: the others follow, if they are in step.
    void moved(int chart, const Session& session);
    void keep_in_step(const Session& session);
    void go_live();
    void toggle_sync(const Session& session);
    void zoom(int chart, double factor, double anchor, const Session& session);
    // The charts that keys act on: the one under the pointer, else the chosen one,
    // or all of them when they are not in step.
    std::vector<int> keyed_views() const;
    std::wstring span_text(double span) const;
    float to_x(const D2D1_RECT_F& plot, double t) const;
    int chart_under_plot(float x, float y) const;

    Painter paint_;
    Settings settings_;
    Theme theme_ = make_theme(false);

    double span_ = 300;  // seconds shown; 0 = the whole log
    bool live_ = true;   // the right edge follows new readings
    double from_ = 0;    // left edge when not live
    std::optional<Range> selection_;
    int scope_ = 0;  // 0 window, 1 selection, 2 whole log
    bool panel_open_ = false;
    bool panel_tab_chart_ = false;  // the panel is on the chosen chart's tab
    std::size_t picked_ = 0;        // the step whose values are shown
    std::size_t dragged_step_ = 0;
    int menu_step_ = 0;
    float panel_scroll_ = 0;
    float panel_overflow_ = 0;
    D2D1_RECT_F panel_{};
    D2D1_RECT_F steps_area_{};  // the part of the panel that scrolls
    std::vector<D2D1_RECT_F> cards_;
    FilterChain grabbed_chain_;
    int marked_chart_ = -1;
    int marked_metric_ = -1;
    std::wstring notice_;
    std::vector<Filtered> filtered_;
    std::vector<Tuned> tuned_;

    std::vector<Hit> hits_;
    std::vector<D2D1_RECT_F> boxes_;  // charts
    std::vector<D2D1_RECT_F> plots_;
    D2D1_RECT_F strip_{};
    D2D1_RECT_F remove_{};  // beside the strip while a channel on a chart is dragged
    D2D1_RECT_F track_{};  // the time axis of the timeline
    int active_ = 0;       // whose window the timeline shows
    int driver_ = 0;       // the chart scrolled last: the others stay in step with it
    D2D1_RECT_F list_{};
    float list_scroll_ = 0;
    float list_overflow_ = 0;
    Range shown_{0, 1};          // of the chart being drawn
    std::vector<Range> ranges_;  // of each chart
    std::vector<std::vector<Scale>> scales_;

    Annotations annotations_;
    std::optional<Editing> editing_;
    int results_tab_ = 0;  // 0 summary, 1 notes and sections
    bool crowded_ = false;
    int toolbar_chart_ = -1;  // where the keys for a fresh selection appear
    std::optional<std::size_t> lit_note_;  // chosen in the list or being dragged
    std::size_t first_section_ = 0, first_note_ = 0;  // first rows of the list
    D2D1_RECT_F list_area_{};
    float list_split_ = 0;
    um::Note grabbed_note_;    // as it was when the drag started
    double grabbed_edge_ = 0;  // likewise
    double grab_offset_ = 0;   // seconds between pointer and note
    int menu_chart_ = 0;
    int press_chart_ = 0;
    int pointed_chart_ = -1;
    bool interactive_ = true;
    Target focus_;
    std::optional<D2D1_POINT_2F> pointer_;

    Drag drag_ = Drag::None;
    Target grabbed_;
    D2D1_POINT_2F press_{};
    double press_time_ = 0;
    double press_from_ = 0;
    double press_to_ = 0;
    bool moved_ = false;
};

const wchar_t* metric_name(Metric m);
const wchar_t* metric_unit(Metric m);
// Digits after the point that the meter resolves.
int metric_decimals(DeviceType type, Metric m);
// Channels a meter of this kind measures, in the order of the channel list.
std::vector<Metric> channels_of(DeviceType type);

}  // namespace um::ui
