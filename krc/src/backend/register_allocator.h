#pragma once

// The shared value allocator. KR32 uses it for caller-saved homes; KR232 uses it
// for its long-range callee-saved pool (R8/R9/R10/R12), caller homes (R2/R4/R5;
// its backend filters those through a per-instruction CFG clobber model and
// spills a callee colour's sole owner around calls when that is cheaper), and a
// weighted profitability model. KR216 remains frame-per-value: its two-operand
// lowering and scratch budget make a register home neutral there. The liveness
// model is the same for every caller; each backend decides which values it can
// honour and how it saves the chosen colours.

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ir/ir.h"

namespace krc::backend {

struct RegisterAllocation {
    std::unordered_map<const ir::Value*, std::uint32_t> registers;
    std::unordered_set<const ir::Value*> spilled;
};

// Builds per-instruction liveness, an interference graph, and greedily colours
// it in degree order. `allowed_registers` is the ordered physical register set
// available to this function. When `eligible` is non-null, only values in the
// set are tracked: every other value is invisible to liveness and interference,
// takes no colour, and cannot force an eligible value to spill. A backend that
// will only honour part of the allocation passes its candidate set here so the
// values it drops do not consume the registers it does use; `nullptr` keeps the
// whole-function behaviour and is the KR232 path.
[[nodiscard]] bool allocate_registers(
    const ir::Function& function, const std::vector<std::uint32_t>& allowed_registers,
    RegisterAllocation& allocation, std::string& error,
    const std::unordered_set<const ir::Value*>* eligible = nullptr);

// The same-block subset of an allocation a backend can honour: a value keeps its
// register only when its definition and every use sit in one block with no call
// between them, where the shared block-level liveness needs no call-clobber
// reasoning. Word-sized integers and pointers qualify; a wide value travels as a
// register pair and an aggregate is copied word by word, so neither does.
//
// `call_like` names the instructions, besides `Call` and `Invoke`, that the
// target lowers to a call and therefore clobbers registers — on KR32 that is a
// wide integer division or remainder, which becomes a helper call. The backend
// knows its own lowering; this helper does not, so the set is passed in rather
// than guessed.
//
// The KR32 backend calls this first and then applies its own cross-block
// caller-saved filter, which checks call clobbers and EH edges, so the safety
// argument for the shared block-level liveness lives here rather than being
// restated in an emitter. KR232 applies its own per-instruction clobber filter in
// its backend instead. KR216 does not use it: that target has one spare register,
// a two-operand ALU and four scratch registers already spoken for, so an
// allocated value cannot be written in place without first reloading its
// operands through scratch registers — four instructions either way. That is
// recorded as a measurement in `implementation.md`, not as an assumption, per
// ADR 0049 point 4.
void keep_local_allocations(const ir::Function& function,
                            const RegisterAllocation& allocation,
                            const std::unordered_set<const ir::Value*>& call_like,
                            std::unordered_map<const ir::Value*, std::uint32_t>& kept);
}  // namespace krc::backend
