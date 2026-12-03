#include "krdbg/disassembly.h"

#include <cstdint>
#include <cstdio>
#include <string>

namespace krdbg {
namespace {

const FunctionInfo* function_at(const DebugInfo& info, std::uint64_t address) {
    for (const FunctionInfo& function : info.functions) {
        if (address >= function.begin && address < function.end) {
            return &function;
        }
    }
    return nullptr;
}

const SymbolInfo* symbol_at(const DebugInfo& info, std::uint64_t address) {
    for (const SymbolInfo& symbol : info.symbols) {
        if (symbol.address == address && !symbol.name.empty()) {
            return &symbol;
        }
    }
    return nullptr;
}

std::string function_offset(const FunctionInfo& function, std::uint64_t address) {
    char offset[32] = {};
    std::snprintf(offset, sizeof offset, "+0x%llx",
                  static_cast<unsigned long long>(address - function.begin));
    return function.name + offset;
}

std::string target_comment(const DebugInfo& info,
                           const InstructionView& instruction,
                           std::uint64_t address) {
    if (address == 0) {
        return {};
    }
    if (const FunctionInfo* target = function_at(info, address)) {
        if (!target->name.empty()) {
            if (address == target->begin) {
                return target->name;
            }
            if (instruction.has_target) {
                const FunctionInfo* current = function_at(info, instruction.address);
                if (current == target) {
                    return {};
                }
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

std::string instruction_comment(const DebugInfo& info,
                                const InstructionView& instruction) {
    if (instruction.has_target) {
        return target_comment(info, instruction, instruction.target);
    }
    if (instruction.has_constant) {
        return target_comment(info, instruction, instruction.constant);
    }
    if (instruction.has_frame_offset) {
        return frame_comment(info, instruction);
    }
    return {};
}

}  // namespace krdbg
