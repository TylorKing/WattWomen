// What the user writes on a log: short notes at a moment, and named sections of
// time that do not overlap. No Windows dependency.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "analysis.h"

namespace um {

struct Note {
    double time = 0;  // seconds since the epoch
    // Where it was written: the chart, the trace it points at, and the height of
    // its text in the plot (0 top, 1 bottom).
    int chart = 0;
    Metric metric = Metric::Voltage;
    double level = 0.5;
    std::string text;  // UTF-8, one line
    bool operator==(const Note&) const = default;
};

struct Section {
    double from = 0;
    double to = 0;
    std::string name;  // UTF-8, one line
    bool operator==(const Section&) const = default;
};

class Annotations {
public:
    static constexpr double kShortest = 1.0;  // seconds a section lasts at least
    // Far more than anyone writes by hand; they keep a damaged file from stalling the window.
    static constexpr std::size_t kMost = 2000;         // notes, and also sections
    static constexpr std::size_t kLongestText = 500;   // bytes of a note or section name

    // Both are kept in order of time; a note or section is named by its place.
    const std::vector<Note>& notes() const { return notes_; }
    const std::vector<Section>& sections() const { return sections_; }
    bool empty() const { return notes_.empty() && sections_.empty(); }
    // Goes up with every change.
    std::uint64_t revision() const { return revision_; }
    void clear();

    // Returns where the note is now.
    std::size_t add_note(Note note);
    std::size_t change_note(std::size_t index, Note note);
    bool remove_note(std::size_t index);

    // The longest part of `wanted` that no section covers, if it is long enough.
    std::optional<Range> free_part(Range wanted) const;
    // Takes that part of `wanted`. Nothing happens if there is none.
    std::optional<std::size_t> add_section(Range wanted, std::string name);
    bool rename_section(std::size_t index, std::string name);
    bool remove_section(std::size_t index);
    // Moves the start or the end of a section. It stops at its neighbours; a
    // neighbour that touched it at that edge moves along.
    bool move_edge(std::size_t index, bool end, double time);
    // The section that holds this moment.
    std::optional<std::size_t> section_at(double time) const;

private:
    std::vector<Note> notes_;
    std::vector<Section> sections_;
    std::uint64_t revision_ = 0;
};

}  // namespace um
