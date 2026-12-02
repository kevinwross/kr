#pragma once

// The kr216 trace instruments (gaps.md G-003): the family's five trace kinds in
// the family's line shapes, at kr216's instruction width. The kinds mean what they
// mean on kr32/kr232; the kotlin differ only where the machine has fewer fields.
//
//   --trace        one line per instruction: 0xPC: 0xWORD
//   --trace-tail   at stop: the last 4096 PCs, one `  pc=0x....` line each
//   --trace-leave  a RET whose popped return address is outside the image
//   --trace-sp     an SP change into the null page or to an odd address
//   --trace-fault  a trap raised during the run
//
// The class is separate from the engine so its formats are testable without a
// window or a guest image.

#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

#include "kr216/machine.h"

namespace kr216::vm {

struct TraceOptions {
    bool instructions = false;
    bool tail = false;
    bool leave = false;
    bool sp = false;
    bool fault = false;

    [[nodiscard]] bool any() const noexcept {
        return instructions || tail || leave || sp || fault;
    }
};

class Trace {
public:
    explicit Trace(TraceOptions options, std::FILE* out = stdout)
        : options_(options), out_(out) {}

    [[nodiscard]] bool enabled() const noexcept { return options_.any(); }

    // Samples the state before one machine step.
    void before_step(const Machine& machine);

    // Compares the state after one step. `ranges` are the executable address
    // ranges of the loaded image; `trap_valid_before` says whether a trap was
    // already recorded when the step began.
    void after_step(const Machine& machine,
                    const std::vector<std::pair<std::uint16_t, std::uint16_t>>& ranges,
                    std::uint16_t sp_before, std::uint16_t fp_before,
                    bool trap_valid_before);

    // Prints the tail at the end of the run.
    void finish();

private:
    TraceOptions options_;
    std::FILE* out_ = nullptr;
    std::vector<std::uint16_t> recent_pc_;
    std::uint16_t pc_before_ = 0;
    bool leave_candidate_ = false;
    std::uint16_t leave_target_ = 0;
    std::uint16_t leave_sp_ = 0;
};

} // namespace kr216::vm
