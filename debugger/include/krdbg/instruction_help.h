#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace krdbg {

// The three VMs whose disassemblers the debugger shows. `Any` is for a caller
// with no active-target identity (tests, tooling, a generic viewer): shared
// entries win, and a mnemonic that only one target emits is still found.
enum class InstructionTarget { Any, Kr32, Kr216, Kr232 };

// Accepts the project/catalog target ids ("kr32", "kr216", "kr232") in any
// case, and also the layout names ("KR32", "KR216", "KR232"). An empty string,
// "any", or an unknown id maps to InstructionTarget::Any.
[[nodiscard]] InstructionTarget instruction_target_from_id(std::string_view id);

// The descriptive help for one mnemonic. `name` is a Title Case descriptive
// name ("Branch Not Equal", "Load Byte Unsigned", "Add with Carry"); `signature`
// is the canonical placeholder form the disassembler's operands stand in for
// ("bne <offset>", "ld <dest>, <src>"); `description` explains the operation
// in one sentence and is written to read on its own under the signature.
struct InstructionHelp {
    std::string name;
    std::string signature;
    std::string description;
};

// Looks up help for a mnemonic, ignoring ASCII case. With a concrete target, a
// target-specific entry wins and otherwise a shared (Any) entry is used; a
// target-specific entry is never returned for a different target. With Any, a
// shared entry wins and a mnemonic only one VM emits still resolves. Returns
// nullopt only when the mnemonic has no explicit entry in the table.
[[nodiscard]] std::optional<InstructionHelp> instruction_help(
    std::string_view mnemonic,
    InstructionTarget target = InstructionTarget::Any);

// Convenience overload for callers that hold the active target's id
// ("kr32"/"KR32"/...), as IHostServices::active_target() does.
[[nodiscard]] std::optional<InstructionHelp> instruction_help(
    std::string_view mnemonic, std::string_view target_id);

// True when instruction_help(mnemonic, target) has an explicit entry.
[[nodiscard]] bool has_instruction_help(
    std::string_view mnemonic,
    InstructionTarget target = InstructionTarget::Any);

// Formats the disassembly tooltip for `actual`, the text the row renders
// (mnemonic and operands exactly as shown). The result is:
//
//     <actual>
//     <signature>
//     <description>
//
// `mnemonic` is the token used for lookup and `actual` is kept verbatim, so a
// caller does not have to reconstruct the operands. When `actual` is empty the
// signature is the first line and the result is two lines. A mnemonic without
// an explicit entry returns `actual` plus a single generic "unknown
// instruction" line; it never degrades to a bare raw-mnemonic tooltip.
[[nodiscard]] std::string format_instruction_help(
    std::string_view actual,
    std::string_view mnemonic,
    InstructionTarget target = InstructionTarget::Any);

// Convenience overload taking the active target's id.
[[nodiscard]] std::string format_instruction_help(
    std::string_view actual,
    std::string_view mnemonic,
    std::string_view target_id);

// One explicit table record, exposed so tests and tooling can audit the whole
// table (nonempty fields, Title Case names, uniqueness, no orphan overrides)
// without hard-coding a second copy of it. The UI needs only the lookups above.
struct InstructionHelpEntry {
    std::string_view mnemonic;  // normalized lowercase lookup spelling
    InstructionTarget target;   // Any for a shared entry, else the VM it serves
    InstructionHelp help;
};

// Every explicit entry in table order.
[[nodiscard]] std::vector<InstructionHelpEntry> instruction_help_entries();

}  // namespace krdbg
