// Waits for a WinRT async operation while staying cancellable and time limited.
#pragma once

#include <winrt/Windows.Foundation.h>

#include <atomic>
#include <chrono>
#include <thread>

namespace um::ble {

struct Cancelled {};
struct TimedOut {};

template <typename Async>
auto await_result(Async const& operation, const std::atomic<bool>& cancel, std::chrono::milliseconds limit) {
    using winrt::Windows::Foundation::AsyncStatus;
    const auto deadline = std::chrono::steady_clock::now() + limit;
    // Poll the status: wait_for() installs a completion handler, and an operation
    // accepts only one, so calling it in a loop throws on the second round.
    while (operation.Status() == AsyncStatus::Started) {
        if (cancel) {
            operation.Cancel();
            throw Cancelled{};
        }
        if (std::chrono::steady_clock::now() > deadline) {
            operation.Cancel();
            throw TimedOut{};
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (cancel) throw Cancelled{};
    return operation.GetResults();
}

}  // namespace um::ble
