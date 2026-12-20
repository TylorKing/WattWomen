// Recorded data for one measuring session.
#pragma once

#include "analysis.h"

namespace um {

class Session {
public:
    // 24 hours at one reading per second, enough for long charge and discharge tests.
    static constexpr std::size_t kMaxHistory = 24 * 60 * 60;

    // Records a reading. Returns false while paused (the reading is discarded).
    bool add(const Reading& reading);
    // Forgets the history. The paused state is kept.
    void clear() { history_.clear(); }
    // Takes the readings of a saved log.
    void restore(History history);

    bool paused() const { return paused_; }
    void set_paused(bool paused) { paused_ = paused; }

    const History& history() const { return history_; }
    const Reading* last() const { return history_.empty() ? nullptr : &history_.back(); }

private:
    History history_;
    bool paused_ = false;
};

}  // namespace um
