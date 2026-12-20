#include "session.h"

#include <utility>

namespace um {

void Session::restore(History history) {
    history_ = std::move(history);
    while (history_.size() > kMaxHistory) history_.pop_front();
    paused_ = false;
}

bool Session::add(const Reading& reading) {
    if (paused_) return false;
    history_.push_back(reading);
    while (history_.size() > kMaxHistory) history_.pop_front();
    return true;
}

}  // namespace um
