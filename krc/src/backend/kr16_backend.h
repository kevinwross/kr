#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "ir/ir.h"
#include "krc/target/target.h"
#include "backend/peephole.h"

namespace krc::backend {

// The byte offset a constant-index `getelementptr` adds under the KR16 record
// layout: each field is rounded to its own alignment, arrays advance by element
// size, and nested records follow the same rule. Exposed so the unit suite can
// pin the offset without executing a fixture. A dynamic index is an error.
[[nodiscard]] bool kr16_gep_offset(const ir::Instruction& instruction,
                                   std::uint32_t& offset, std::string& error);

// The constant-index byte offset and the element scale for a GEP whose last
// index is a runtime value (for example `base[index].field`). Same layout rules
// as `kr16_gep_offset`.
[[nodiscard]] bool kr16_dynamic_gep_scale(const ir::Instruction& instruction,
                                          std::uint32_t& offset,
                                          std::uint32_t& scale,
                                          std::string& error);

// Emits the scalar KR16 assembly subset. Aggregates, globals, and floating
// point are rejected with a diagnostic until their ABI is defined.
class Kr16Backend {
  public:
    // The constructor's default is `-O0` so a direct caller can request the
    // unoptimised path without naming it. `krc` passes the level explicitly, and
    // its own default is `-O1` (ADR 0060).
    Kr16Backend(const ir::Module& module, const target::TargetProfile& profile,
                OptimizationLevel level = OptimizationLevel::O0);

    [[nodiscard]] std::optional<std::string> emit(std::string& error) const;
    // The textual `.debug_info` bridge for the functions this backend emitted.
    // Same record format as Kr32Backend's; `attach_kdbg` converts it while
    // linking, and a `.kr16` carries the result as `.kdbg`.
    [[nodiscard]] const std::string& debug_info() const { return debug_info_; }
    // The frame this function needs, in bytes, for `--dump-stats` (S4's metric).
    [[nodiscard]] std::uint32_t frame_bytes(const ir::Function& function) const;


  private:
    struct FrameLayout {
        std::uint32_t frame_size = 0;
        std::unordered_map<const ir::Value*, std::uint32_t> slots;
        std::unordered_map<const ir::Instruction*, std::uint32_t> allocas;
        // An aggregate return is copied to a caller-owned destination passed as a
        // hidden stack argument (ADR 0048). The callee keeps it here.
        std::uint32_t return_pointer = 0;
        bool has_return_pointer = false;
    };

    [[nodiscard]] FrameLayout layout_function(const ir::Function& function,
                                              std::string& error) const;
    void emit_function(std::string& out, const ir::Function& function,
                       const FrameLayout& layout, std::string& error) const;
    // Adds a T record, and a C record with its M members for a record type, once
    // per type name.
    void add_debug_type(ir::TypePtr type) const;
    // Adds an L record for `label`, registering its file in the source table on
    // first use.
    void add_debug_line(const std::string& label, const ir::DebugLocation& location) const;

    const ir::Module& module_;
    const target::TargetProfile& profile_;
    OptimizationLevel level_ = OptimizationLevel::O0;
    // The comparisons of the function currently being emitted whose only use is
    // a conditional branch, so the branch carries the comparison and the boolean
    // is never materialised.
    mutable std::unordered_set<const ir::Instruction*> folded_conditions_;
    // The KDBG bridge being built by the current `emit` call. Mutable because the
    // emitter is const; every field is cleared at the start of `emit`, so two
    // builds in one process cannot observe each other.
    mutable std::string debug_info_;
    mutable std::unordered_map<std::string, std::uint32_t> debug_sources_;
    mutable std::unordered_set<std::string> debug_types_;
    mutable std::uint32_t next_debug_source_ = 0;
};

}  // namespace krc::backend
