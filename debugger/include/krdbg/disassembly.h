#pragma once

#include <string>
#include <string_view>

#include "krdbg/debug_info.h"
#include "krdbg/target.h"

namespace krdbg {

// A resolved constant member access on a named base. `comment` is the rendered
// expression (`this->tail_`, `node->value`, `point.x`); `type` is the member's
// declared type so a caller can continue a chain. Both stay empty/invalid when
// the base is empty, `base_type` is not a struct/union, no member lives at
// `offset`, or more than one member claims that offset.
struct MemberAccess {
    TypeId type = kInvalidType;
    std::string comment;
};

// Resolves the field of `base_type` at `offset`. `base_type` is the aggregate
// type itself (for a pointer base, its pointee); `base_is_pointer` selects the
// `->` or `.` separator. Inherited members flattened by the producer as
// `base.<name>` render as the source-level member name.
[[nodiscard]] MemberAccess member_access(const DebugInfo& info,
                                         std::string_view base,
                                         TypeId base_type,
                                         bool base_is_pointer,
                                         std::uint32_t offset);

// A short label for a disassembly row, resolved from the debug payload:
// function/global names for branches and absolute address operands, a direct
// frame-slot variable name for `[fp-N]` loads and stores, and an
// adapter-resolved member expression (`node->value`, `this->tail_`). The
// innermost function containing the instruction owns both function and frame
// resolution, because runtime stubs can carry ranges that overlap user code.
// Returns an empty string when the payload cannot name the operand
// unambiguously.
[[nodiscard]] std::string instruction_comment(const DebugInfo& info,
                                              const InstructionView& instruction);

}  // namespace krdbg
