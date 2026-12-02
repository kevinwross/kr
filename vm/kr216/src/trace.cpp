#include "trace.h"

#include <algorithm>

namespace kr216::vm {
namespace {

// Vectors reserved for host-service ranges: the trace prints the family field
// `vector=` with the trap code, which is kr216's vector number.
constexpr std::size_t kTailLimit = 4096;
constexpr std::uint8_t kRetOpcode = 0x70;

bool in_ranges(const std::vector<std::pair<std::uint16_t, std::uint16_t>>& ranges,
               std::uint16_t address) {
    for (const auto& range : ranges) {
        if (address >= range.first && address < range.second) {
            return true;
        }
    }
    return false;
}

} // namespace

void Trace::before_step(const Machine& machine) {
    if (!options_.any() || out_ == nullptr) {
        return;
    }
    pc_before_ = machine.state().r[14];
    if (options_.instructions) {
        std::fprintf(out_, "0x%04X: 0x%04X\n", static_cast<unsigned>(pc_before_),
                     static_cast<unsigned>(machine.read_memory_word(pc_before_)));
    }
    if (options_.tail) {
        if (recent_pc_.size() == kTailLimit) {
            recent_pc_.erase(recent_pc_.begin());
        }
        recent_pc_.push_back(pc_before_);
    }
    leave_candidate_ = false;
    if (options_.leave && machine.read_memory(pc_before_) == kRetOpcode) {
        leave_sp_ = machine.state().r[15];
        leave_target_ = machine.read_memory_word(leave_sp_);
        leave_candidate_ = true;
    }
}

void Trace::after_step(
    const Machine& machine,
    const std::vector<std::pair<std::uint16_t, std::uint16_t>>& ranges,
    std::uint16_t sp_before, std::uint16_t fp_before, bool trap_valid_before) {
    if (!options_.any() || out_ == nullptr) {
        return;
    }
    (void)fp_before;
    if (options_.fault && !trap_valid_before && machine.trap().valid) {
        const Trap& trap = machine.trap();
        // kr216's trap record carries no separate fault `code` word; the vector is
        // the trap number, so the family line is emitted without that field.
        std::fprintf(out_, "fault pc=0x%04X vector=%u address=0x%04X\n",
                     static_cast<unsigned>(trap.pc),
                     static_cast<unsigned>(trap.code),
                     static_cast<unsigned>(trap.address));
    }
    const std::uint16_t sp_after = machine.state().r[15];
    if (options_.sp && sp_after != sp_before &&
        (sp_after < 0x0100 || (sp_after & 1U) != 0U)) {
        std::fprintf(out_, "sp-lost at pc=0x%04X: 0x%04X -> 0x%04X\n",
                     static_cast<unsigned>(pc_before_),
                     static_cast<unsigned>(sp_before),
                     static_cast<unsigned>(sp_after));
    }
    if (options_.leave && leave_candidate_ && !in_ranges(ranges, leave_target_)) {
        std::fprintf(out_, "leave at pc=0x%04X -> pc=0x%04X sp=0x%04X\n",
                     static_cast<unsigned>(pc_before_),
                     static_cast<unsigned>(machine.state().r[14]),
                     static_cast<unsigned>(leave_sp_));
        for (int word = 0; word <= 6; ++word) {
            const std::uint16_t address =
                static_cast<std::uint16_t>(leave_sp_ + 2 * word);
            std::fprintf(out_, "  [sp+%2d] = 0x%04X\n", 2 * word,
                         static_cast<unsigned>(machine.read_memory_word(address)));
        }
    }
}

void Trace::finish() {
    if (!options_.tail || out_ == nullptr) {
        return;
    }
    std::fprintf(out_, "tail: last %zu instruction addresses, oldest first\n",
                 recent_pc_.size());
    for (const std::uint16_t address : recent_pc_) {
        std::fprintf(out_, "  pc=0x%04X\n", static_cast<unsigned>(address));
    }
}

} // namespace kr216::vm
