#include "annotations.h"

#include <algorithm>
#include <cmath>

namespace um {

void Annotations::clear() {
    if (empty()) return;
    notes_.clear();
    sections_.clear();
    ++revision_;
}

std::size_t Annotations::add_note(Note note) {
    note.level = std::isfinite(note.level) ? std::clamp(note.level, 0.0, 1.0) : 0.5;
    const auto at = std::upper_bound(notes_.begin(), notes_.end(), note.time,
                                     [](double t, const Note& n) { return t < n.time; });
    const auto index = static_cast<std::size_t>(at - notes_.begin());
    notes_.insert(at, std::move(note));
    ++revision_;
    return index;
}

std::size_t Annotations::change_note(std::size_t index, Note note) {
    if (index >= notes_.size() || notes_[index] == note) return index;
    notes_.erase(notes_.begin() + static_cast<std::ptrdiff_t>(index));
    return add_note(std::move(note));
}

bool Annotations::remove_note(std::size_t index) {
    if (index >= notes_.size()) return false;
    notes_.erase(notes_.begin() + static_cast<std::ptrdiff_t>(index));
    ++revision_;
    return true;
}

std::optional<Range> Annotations::free_part(Range wanted) const {
    if (!(wanted.to > wanted.from)) return std::nullopt;
    Range best{0, 0};
    const auto offer = [&best](double from, double to) {
        if (to - from > best.to - best.from) best = {from, to};
    };
    double from = wanted.from;
    for (const Section& s : sections_) {
        if (s.to <= from) continue;
        if (s.from >= wanted.to) break;
        offer(from, s.from);
        from = s.to;
    }
    offer(from, wanted.to);
    if (best.to - best.from < kShortest) return std::nullopt;
    return best;
}

std::optional<std::size_t> Annotations::add_section(Range wanted, std::string name) {
    const auto part = free_part(wanted);
    if (!part || sections_.size() >= kMost) return std::nullopt;
    const auto at = std::upper_bound(sections_.begin(), sections_.end(), part->from,
                                     [](double t, const Section& s) { return t < s.from; });
    const auto index = static_cast<std::size_t>(at - sections_.begin());
    sections_.insert(at, {part->from, part->to, std::move(name)});
    ++revision_;
    return index;
}

bool Annotations::rename_section(std::size_t index, std::string name) {
    if (index >= sections_.size() || sections_[index].name == name) return false;
    sections_[index].name = std::move(name);
    ++revision_;
    return true;
}

bool Annotations::remove_section(std::size_t index) {
    if (index >= sections_.size()) return false;
    sections_.erase(sections_.begin() + static_cast<std::ptrdiff_t>(index));
    ++revision_;
    return true;
}

bool Annotations::move_edge(std::size_t index, bool end, double time) {
    if (index >= sections_.size() || !std::isfinite(time)) return false;
    Section& s = sections_[index];
    Section* other = nullptr;  // the neighbour on that side
    if (end && index + 1 < sections_.size()) other = &sections_[index + 1];
    if (!end && index > 0) other = &sections_[index - 1];
    const bool touching = other && (end ? other->from == s.to : other->to == s.from);

    double low, high;
    if (end) {
        low = s.from + kShortest;
        high = !other ? std::numeric_limits<double>::infinity() : touching ? other->to - kShortest : other->from;
    } else {
        high = s.to - kShortest;
        low = !other ? -std::numeric_limits<double>::infinity() : touching ? other->from + kShortest : other->to;
    }
    if (low > high) return false;
    double& edge = end ? s.to : s.from;
    const double moved = std::clamp(time, low, high);
    if (moved == edge) return false;
    edge = moved;
    if (touching) (end ? other->from : other->to) = moved;
    ++revision_;
    return true;
}

std::optional<std::size_t> Annotations::section_at(double time) const {
    for (std::size_t i = 0; i < sections_.size(); ++i) {
        if (time >= sections_[i].from && time <= sections_[i].to) return i;
    }
    return std::nullopt;
}

}  // namespace um
