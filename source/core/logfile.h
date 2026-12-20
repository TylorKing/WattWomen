// The .umlog file: every reading, what was written on it and how it was shown.
// Plain UTF-8 text. No Windows dependency.
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "analysis.h"
#include "annotations.h"
#include "charts.h"

namespace um {

// How the window showed the log. Indexes are those of the window's choices.
struct ViewState {
    // With each chart's own time, and where it is if the charts are not in step.
    ChartLayout charts = ChartLayout::standard();
    int time_base = 2;
    FilterChain filters;  // of the charts without their own
    bool dark = false;
    // The time shown by the charts without their own time base.
    double span = 300;
    bool live = true;
    double from = 0;
    std::optional<Range> selection;
    int scope = 0;
    int marked_chart = -1;
    int marked_metric = -1;
    int results_tab = 0;
    bool sync = true;  // the charts scroll together
    int active = 0;    // the chart whose window the timeline shows
    // The window, in DIPs; 0 = not recorded.
    int width = 0;
    int height = 0;
    bool maximized = false;
    bool operator==(const ViewState&) const;
};

struct Document {
    ViewState view;
    History history;
    Annotations annotations;
};

std::string write_log(const ViewState& view, const History& history, const Annotations& annotations);
// Empty if the text is not a complete log file; `problem` then says why.
std::optional<Document> read_log(std::string_view text, std::string* problem = nullptr);

}  // namespace um
