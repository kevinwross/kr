#pragma once

#include <kr32/core/machine.h>

#include <cstdint>
#include <string>
#include <vector>

namespace kr32::debug {

// A function range from `krc --dump-symbols` (or `kr32 debug`'s listing):
//   function main 0x00010000-0x00010070 frame=24 type=i32
// `frame` is the bytes the prologue subtracted; the saved R7 sits at [R7+frame]
// and the return address at [R7+frame+4] (docs/abi.md).
struct FaultSymbol {
    std::string name;
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::uint32_t frame = 0;
};

std::vector<FaultSymbol> load_fault_symbols(const std::string& path);

// Sorts by start. Duplicate ranges keep the first.
void sort_fault_symbols(std::vector<FaultSymbol>& symbols);

const FaultSymbol* symbol_for(const std::vector<FaultSymbol>& symbols, std::uint32_t pc);

// "name" at the function's first byte, "name+0x0012" inside it, empty outside.
std::string fault_label(const std::vector<FaultSymbol>& symbols, std::uint32_t pc);

struct FaultFrame {
    std::uint32_t pc = 0;
    std::string label;
    bool candidate = false;
};

// Frame #0 is `fault_pc`; each following frame is a caller, found at
// [fp+frame] / [fp+frame+4]. The walk stops at a zero return address, an
// unknown or frame-less function, an out-of-RAM or non-rising FP, or 16 frames.
// `note` explains an early stop; it is empty when the chain reached zero.
std::vector<FaultFrame> unwind_fault(const core::Machine& machine,
                                     const std::vector<FaultSymbol>& symbols,
                                     std::uint32_t fault_pc,
                                     std::uint32_t fp,
                                     std::string& note);

// Appends the words above `sp` that land inside a known function as candidates.
// A local holding a code address looks the same, so these are marked.
void scan_stack(const core::Machine& machine,
                const std::vector<FaultSymbol>& symbols,
                std::uint32_t sp,
                std::vector<FaultFrame>& frames,
                std::uint32_t window = 256);

}  // namespace kr32::debug
