#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

#include "backend/peephole.h"
#include "ir/ir.h"
#include "krc/target/target.h"

namespace krc::backend {

// The kr232 code generator. This first step reaches the backend and emits a
// prologue and epilogue for every function, so the dispatch path from the CLI to
// an object file exists and can be tested before instruction selection lands.
class Kr232Backend {
public:
    Kr232Backend(const ir::Module& module, const target::TargetProfile& profile,
                 OptimizationLevel level = OptimizationLevel::O0);

    // Emits the assembly text for the module, or the reason it could not.
    [[nodiscard]] std::optional<std::string> emit(std::string& error) const;

    // The textual `.debug_info` bridge for the functions this backend emitted.
    [[nodiscard]] const std::string& debug_info() const { return debug_info_; }

    // The frame size the ABI lays out for a function: exactly the operand the
    // emitter passes to ENTER, with the parameter and return-pointer slots
    // included and the saved frame-pointer word excluded (ENTER allocates from
    // [FP] down). A declaration emits no body and reports zero. The emitter and
    // this accessor read one layout computation, so the reported frame is the
    // emitted frame.
    [[nodiscard]] std::uint32_t frame_bytes(const ir::Function& function) const;

    // Upper bound on the frame bytes cloning `instruction` into another function
    // reserves: one four-byte slot for an ordinary value, two for an eight-byte
    // value or the rounded size for an alloca, plus a slot of alignment slack. The
    // size-inline budget uses it to decide whether a body's frame growth can widen
    // a caller access.
    [[nodiscard]] std::uint32_t inline_slot_bytes(
        const ir::Instruction& instruction) const;

    // The largest frame offset `[r13-offset]` can name directly. A caller whose
    // frame stays at or below it cannot widen an access.
    static constexpr std::uint32_t kDirectFrameLimit = 128;

private:
    // Appends the KDBG type directives for a type and everything it references.
    void add_debug_type(ir::TypePtr type) const;

    const ir::Module& module_;
    OptimizationLevel level_;
    mutable std::string debug_info_;
    mutable std::string debug_directives_;
    mutable std::unordered_set<std::string> debug_types_;
};

// The argument-move peephole that folds `mov rT, r6` (T in R2-R5) into its
// producer. It refuses the fold unless R6 is dead after the move: a later store
// or copy may still name R6, and moving the producer into R2-R5 would then leave
// R6 holding a stale value. Exposed beside the kr232_cfg text passes so the
// liveness guard can be tested directly.
[[nodiscard]] std::string coalesce_argument_moves(std::string_view assembly);

// Fuses a zero-displacement integer load/store with an adjacent base-register
// add/sub into a compact post-increment or pre-decrement addressing mode. The
// pass is conservative: it refuses halfword accesses (no compact form),
// same-register base/data, displaced addresses, debug-line boundaries and
// cases where the removed update's flags are still needed.
[[nodiscard]] std::string fold_auto_increment_addresses(std::string_view assembly);

}  // namespace krc::backend
