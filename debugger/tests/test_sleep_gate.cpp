#include "test_framework.h"

#include "krdbg/sleep_gate.h"

#include <chrono>

// The debugger serves a guest sleep in short recoverable frames: the request
// reports waiting immediately, each wait_slice() blocks at most one slice and
// reports whether the deadline is still ahead, and the whole wait still takes
// the guest's requested time.
KRDBG_TEST(sleep_gate_yields_in_slices_and_completes) {
    krdbg::SleepGate gate;
    CHECK(!gate.waiting());
    CHECK(!gate.wait_slice());

    gate.request(0);
    CHECK(!gate.waiting());
    CHECK(!gate.wait_slice());

    const auto start = std::chrono::steady_clock::now();
    gate.request(40);
    CHECK(gate.waiting());
    int slices = 0;
    while (gate.wait_slice(std::chrono::milliseconds(5))) {
        ++slices;
        if (slices > 100) {
            break;
        }
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    CHECK(!gate.waiting());
    CHECK(slices >= 1);
    CHECK(elapsed >= 30);
    CHECK(elapsed < 2000);
    CHECK(!gate.wait_slice());

    // reset() drops a pending request without waiting.
    gate.request(1000);
    CHECK(gate.waiting());
    gate.reset();
    CHECK(!gate.waiting());
    CHECK(!gate.wait_slice());

    // wait_fully() is the blocking contract for direct target.run() callers.
    const auto full_start = std::chrono::steady_clock::now();
    gate.request(25);
    gate.wait_fully();
    const auto full_elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  std::chrono::steady_clock::now() - full_start)
                                  .count();
    CHECK(!gate.waiting());
    CHECK(full_elapsed >= 15);
}
