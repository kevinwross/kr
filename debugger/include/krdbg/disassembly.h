#pragma once

#include <string>

#include "krdbg/debug_info.h"
#include "krdbg/target.h"

namespace krdbg {

// A short label for a disassembly row, resolved from the debug payload:
// function/global names for branches and absolute address operands, and a
// direct frame-slot variable name for `[fp-N]` loads and stores. Returns an
// empty string when the payload cannot name the operand unambiguously.
[[nodiscard]] std::string instruction_comment(const DebugInfo& info,
                                              const InstructionView& instruction);

}  // namespace krdbg
