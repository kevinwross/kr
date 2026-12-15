#include "krdbg/disassembly.h"

#include <cstdint>
#include <cstdio>
#include <string>

#include "debug_info_util.h"

namespace krdbg {
namespace {

// The innermost function whose range contains `address`. Debug payloads can
// carry overlapping ranges: hand-written runtime stubs merged with the C
// library's strong definitions can span the user text, so first-match lookup
// would attribute every user instruction to a runtime function. The shared
// `detail::find_function` is the same resolver locals/stepping use.
const FunctionInfo* function_at(const DebugInfo& info, std::uint64_t address) {
    return detail::find_function(info, address);
}

const SymbolInfo* symbol_at(const DebugInfo& info, std::uint64_t address) {
    for (const SymbolInfo& symbol : info.symbols) {
        if (symbol.address == address && !symbol.name.empty()) {
            return &symbol;
        }
    }
    return nullptr;
}

const TypeInfo* type_at(const DebugInfo& info, TypeId type) {
    return type < info.types.size() ? &info.types[type] : nullptr;
}

const MemberInfo* member_at(const DebugInfo& info, const TypeInfo& type,
                            std::uint32_t offset, int depth) {
    const MemberInfo* found = nullptr;
    for (const MemberInfo& member : type.members) {
        if (member.offset != offset || member.name.empty()) {
            continue;
        }
        if (found != nullptr && found->name != member.name) {
            // Two differently named members share the offset; no scope or
            // object provenance can pick one.
            return nullptr;
        }
        found = &member;
    }
    if (found != nullptr) {
        return found;
    }
    if (type.base != kInvalidType && depth < 8) {
        if (const TypeInfo* base = type_at(info, type.base)) {
            return member_at(info, *base, offset, depth + 1);
        }
    }
    return nullptr;
}

// Inherited members are flattened by the producer with a `base.` component
// (`KRAbsList`'s `base.tail_`); a source-level expression names the member
// without that synthetic component.
std::string member_name(const DebugInfo& info, const TypeInfo& type,
                        std::string name) {
    const TypeInfo* current = &type;
    while (current != nullptr && current->base != kInvalidType &&
           name.rfind("base.", 0) == 0) {
        name.erase(0, 5);
        current = type_at(info, current->base);
    }
    return name;
}

std::string function_offset(const FunctionInfo& function, std::uint64_t address) {
    char offset[32] = {};
    std::snprintf(offset, sizeof offset, "+0x%llx",
                  static_cast<unsigned long long>(address - function.begin));
    return function.name + offset;
}

// True when another function starts inside this function's range. A payload can
// carry one F range whose begin comes from a weak definition and whose end
// belongs to a strong definition, spanning every function between them; such a
// range cannot name an interior address unambiguously.
bool function_overlaps_another(const DebugInfo& info, std::size_t index) {
    const FunctionInfo& function = info.functions[index];
    for (std::size_t other = 0; other < info.functions.size(); ++other) {
        if (other == index) {
            continue;
        }
        const FunctionInfo& candidate = info.functions[other];
        if (candidate.begin > function.begin && candidate.begin < function.end) {
            return true;
        }
    }
    return false;
}

std::string target_comment(const DebugInfo& info,
                           const InstructionView& instruction,
                           std::uint64_t address) {
    if (address == 0) {
        return {};
    }
    if (const FunctionInfo* target = function_at(info, address)) {
        const std::size_t target_index =
            static_cast<std::size_t>(target - info.functions.data());
        const FunctionInfo* current = function_at(info, instruction.address);
        // A broad runtime range can cover user code and the branch's own
        // address (weak stubs merged with a strong definition). It is not a
        // distinct call/branch target; fall through to the symbol table
        // instead of naming the enclosing function with an offset.
        const bool enclosing =
            current != nullptr && current != target &&
            target->begin <= instruction.address &&
            instruction.address < target->end;
        // An interior address of an overlapping range belongs to whichever
        // strong function the payload failed to record; leave it unlabelled
        // unless the target is the recorded range start.
        const bool ambiguous =
            function_overlaps_another(info, target_index) &&
            address != target->begin;
        if (!enclosing && !ambiguous && !target->name.empty()) {
            if (address == target->begin) {
                return target->name;
            }
            if (instruction.has_target && current == target) {
                return {};
            }
            return function_offset(*target, address);
        }
    }
    if (const SymbolInfo* symbol = symbol_at(info, address)) {
        return symbol->name;
    }
    return {};
}

std::string frame_comment(const DebugInfo& info,
                          const InstructionView& instruction) {
    const FunctionInfo* function = function_at(info, instruction.address);
    if (function == nullptr || function->name.empty()) {
        return {};
    }
    const std::string_view identity = function->identity();
    std::string name;
    for (const VariableInfo& variable : info.variables) {
        if (variable.function != identity || variable.name.empty() ||
            variable.location.kind != LocationKind::FrameOffset ||
            variable.location.frame_offset != instruction.frame_offset ||
            (variable.flags & VariableSlotUnusable) != 0) {
            continue;
        }
        if (!name.empty() && name != variable.name) {
            // Two different variables share the slot; the debug payload cannot
            // pick one without knowing the live scope at this instruction.
            return {};
        }
        name = variable.name;
    }
    return name;
}

}  // namespace

MemberAccess member_access(const DebugInfo& info, std::string_view base,
                           TypeId base_type, bool base_is_pointer,
                           std::uint32_t offset) {
    MemberAccess access;
    if (base.empty()) {
        return access;
    }
    const TypeInfo* type = type_at(info, base_type);
    if (type == nullptr ||
        (type->kind != TypeKind::Struct && type->kind != TypeKind::Union)) {
        return access;
    }
    const MemberInfo* member = member_at(info, *type, offset, 0);
    if (member == nullptr) {
        return access;
    }
    std::string name = member_name(info, *type, member->name);
    if (name.empty()) {
        return access;
    }
    access.type = member->type;
    access.comment.assign(base);
    access.comment += base_is_pointer ? "->" : ".";
    access.comment += name;
    return access;
}

std::string instruction_comment(const DebugInfo& info,
                                const InstructionView& instruction) {
    if (instruction.has_target) {
        return target_comment(info, instruction, instruction.target);
    }
    if (instruction.has_constant) {
        return target_comment(info, instruction, instruction.constant);
    }
    if (!instruction.member.empty()) {
        return instruction.member;
    }
    if (instruction.has_frame_offset) {
        return frame_comment(info, instruction);
    }
    return {};
}

}  // namespace krdbg
