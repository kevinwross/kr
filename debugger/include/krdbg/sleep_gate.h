#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <thread>

namespace krdbg {

// A guest sleep (SYS 64) that the debugger serves in short slices instead of
// blocking the UI thread for the whole duration. The adapter's sleep hook calls
// request(); step_instruction() returns a "sleep" Budget stop so the surface can
// repaint (showing any line printed before the sleep), and wait_slice() then
// waits at most one slice per frame until the deadline. A non-debug runner does
// not install a hook and keeps its blocking sleep.
class SleepGate {
public:
    void request(std::uint32_t milliseconds) {
        if (milliseconds == 0) {
            return;
        }
        deadline_ = Clock::now() + std::chrono::milliseconds(milliseconds);
        waiting_ = true;
    }

    [[nodiscard]] bool waiting() const noexcept { return waiting_; }

    // Waits at most `slice`; true means the guest sleep is still in progress.
    bool wait_slice(std::chrono::milliseconds slice = std::chrono::milliseconds(20)) {
        if (!waiting_) {
            return false;
        }
        const auto now = Clock::now();
        if (now >= deadline_) {
            waiting_ = false;
            return false;
        }
        // Sleep the exact remaining time, not a floor to whole milliseconds:
        // a sub-millisecond remainder must still yield. Flooring made
        // wait_slice() return true without sleeping for that remainder, so a
        // caller looped until the deadline in a tight spin (deterministic on
        // Linux, where the krdbg_unit sleep-gate test hit its slice cap).
        const auto remaining = deadline_ - now;
        const auto wait = std::min<Clock::duration>(remaining, slice);
        if (wait.count() > 0) {
            std::this_thread::sleep_for(wait);
        }
        if (Clock::now() >= deadline_) {
            waiting_ = false;
            return false;
        }
        return true;
    }

    // For callers that want the old blocking run() contract (tests, host-side
    // helpers): wait out the rest of the sleep without yielding.
    void wait_fully() {
        if (!waiting_) {
            return;
        }
        const auto now = Clock::now();
        if (now < deadline_) {
            std::this_thread::sleep_for(deadline_ - now);
        }
        waiting_ = false;
    }

    void reset() noexcept {
        waiting_ = false;
        deadline_ = Clock::time_point{};
    }

private:
    using Clock = std::chrono::steady_clock;
    bool waiting_ = false;
    Clock::time_point deadline_{};
};

} // namespace krdbg
