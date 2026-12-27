#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "backend/peephole.h"
#include "ir/ir.h"
#include "krc/target/target.h"

namespace krc::backend {

// The byte offset a constant-index `getelementptr` adds under the kr216 record
// layout: each field is rounded to its own alignment, arrays advance by element
// size, and nested records follow the same rule. Exposed so the unit suite can
// pin the offset without executing a fixture. A dynamic index is an error.
[[nodiscard]] bool kr216_gep_offset(const ir::Instruction& instruction,
                                    std::uint32_t& offset, std::string& error);

// The address arithmetic a `getelementptr` performs under the kr216 layout.
// Constant indices contribute byte offsets; any number of array-element indices
// may be dynamic, and each contributes `index * element_size`. Exposed so the
// unit suite can pin the lowering without executing a fixture.
struct Kr216DynamicGepIndex {
    std::uint32_t element_size = 0;
    std::size_t operand = 0;
};

struct Kr216GepAddress {
    std::uint32_t offset = 0;
    bool dynamic = false;
    // The first dynamic term, kept for the single-index diagnostics and tests.
    std::uint32_t element_size = 0;
    std::size_t dynamic_operand = 0;
    std::vector<Kr216DynamicGepIndex> dynamic_indices;
};

[[nodiscard]] bool kr216_gep_address(const ir::Instruction& instruction,
                                     Kr216GepAddress& address,
                                     std::string& error);

// Emits assembly for docs/abi-kr216.md: 16- and 32-bit integer scalars,
// pointers, arrays and memory-class aggregates, with ENTER/LEAVE frames, R2-R5
// arguments and the R6 aggregate destination. Floating point uses F0/F1 with
// FLDS/FLD and FSTS/FST; 64-bit integers and exception handling call the runtime
// helpers the ABI names. Every value that has a defining instruction owns a
// frame slot; a ConstantFloat owns none and is materialised where it is used.
class Kr216Backend {
public:
    // `source_name` is the translation unit's recorded name, used only to make the
    // bridge labels per object (see make_debug_label_prefix).
    Kr216Backend(const ir::Module& module, const target::TargetProfile& profile,
                 OptimizationLevel level = OptimizationLevel::O0,
                 std::string source_name = {});

    [[nodiscard]] std::optional<std::string> emit(std::string& error) const;
    [[nodiscard]] const std::string& debug_info() const { return debug_info_; }
    [[nodiscard]] std::uint32_t frame_bytes(const ir::Function& function) const;

    // Upper bound on the frame bytes cloning `instruction` into another function
    // reserves: one two-byte slot for a scalar, the whole rounded size for a wide
    // value or an alloca, plus a slot of alignment slack. The size-inline budget
    // uses it to decide whether a body's frame growth can widen a caller access.
    [[nodiscard]] std::uint32_t inline_slot_bytes(
        const ir::Instruction& instruction) const;

    // The largest frame offset an `[SP+k]` access can name directly. A caller
    // whose frame stays at or below it cannot widen an access.
    static constexpr std::uint32_t kDirectFrameLimit = 127;

private:
    struct FrameLayout {
        std::unordered_map<const ir::Value*, std::uint32_t> slots;
        std::unordered_map<const ir::Instruction*, std::uint32_t> allocas;
        // Stores that the parameter prologue already performs through the ABI
        // parameter home; the emitter drops them and emits no code for them.
        std::unordered_set<const ir::Instruction*> coalesced_stores;
        std::uint32_t return_pointer = 0;
        bool has_return_pointer = false;
        std::uint32_t eh_scratch = 0;
        bool has_eh_scratch = false;
        std::uint32_t frame_size = 0;
    };

    [[nodiscard]] FrameLayout layout_function(const ir::Function& function,
                                              std::string& error) const;
    // A stable per-object prefix for every label the bridge resolves (function
    // begin/end, line, scope and internal-global labels). The linker keys bridge
    // labels by bare name, first definition wins, so two translation units that
    // define the same internal name would otherwise resolve one another's
    // records. Derived from source_name and the module's symbols, never from a
    // pointer or an address, so it is deterministic.
    [[nodiscard]] std::string make_debug_label_prefix() const;
    void emit_function(std::string& out, const ir::Function& function,
                       const FrameLayout& layout, std::size_t debug_function_index,
                       std::string& error) const;
    void add_debug_type(ir::TypePtr type) const;
    // Adds an L record for `label`, registering its file in the source table on
    // first use.
    void add_debug_line(const std::string& label, const ir::DebugLocation& location) const;

    const ir::Module& module_;
    const target::TargetProfile& profile_;
    OptimizationLevel level_ = OptimizationLevel::O0;
    std::string source_name_;
    mutable std::string debug_info_;
    mutable std::string debug_label_prefix_;
    mutable std::unordered_map<std::string, std::uint32_t> debug_sources_;
    mutable std::unordered_set<std::string> debug_types_;
    mutable std::uint32_t next_debug_source_ = 0;
    struct EhRegion {
        std::string start;
        std::string end;
        std::string pad;
    };
    mutable std::vector<EhRegion> eh_regions_;
};

// Folds a register-indirect SP/FP frame address back into a direct
// `[SP+N]`/`[FP+N]` operand. The setup shapes are `MOV Rd, SP|FP` (optionally
// followed by ADD/SUB of a constant, or by `LD Rs, #imm; ADD Rd, Rs`), the
// store-side `LD Rs, #imm; ADD Rs, SP`, and `LEA Rd, [SP|FP+d]` (optionally
// chained with further constant ADDs). A setup whose only readers are memory
// accesses through the register is folded into direct operands -- but only when
// every setup line can go, because a direct operand is a byte larger than the
// compact `[Rd]` form. A setup the access form cannot spell (a load/store has
// only a signed-byte displacement, and a float access has no 16-bit form) is
// collapsed to one `LEA` instead. Exposed so the unit suite can pin the text
// transform line by line.
[[nodiscard]] std::string fold_frame_addresses(std::string_view assembly);

// Reuses one R7 frame base across consecutive far accesses the emitter spells as
// `MOV R7, SP; LD R6, #imm; ADD R7, R6`, replacing later setups with
// `ADD R7, #delta`/`SUB R7, #delta` while the delta fits the immediate. The
// emitter uses that spelling only where the flags are dead, so the inserted
// arithmetic cannot erase a carry; flag-live multi-word add/sub accesses use
// `LEA` and are not recognised. Exposed so the unit suite can pin the transform.
[[nodiscard]] std::string reuse_frame_addresses(std::string_view assembly);

// Fuses a zero-displacement KR216 load/store with an adjacent base-register
// add/sub into the compact post-increment or pre-decrement form. It allows the
// address scratch R7 because reuse_frame_addresses produces the profitable
// far-frame sequences, and rejects labels (including .Ldbg.*), same-register
// base/data, displaced addresses, and cases where the removed update's flags
// are still live.
[[nodiscard]] std::string fold_kr216_auto_increment_addresses(std::string_view assembly);

}  // namespace krc::backend
