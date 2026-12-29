#include "backend/kr32_backend.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "backend/peephole.h"
#include "backend/register_allocator.h"
#include "debug/debug_record_text.h"

namespace krc::backend {

namespace {

const char* value_kind_text(ir::ValueKind kind) {
    switch (kind) {
    case ir::ValueKind::ConstantFloat:
        return "floating-point";
    case ir::ValueKind::ConstantDataArray:
        return "data-array";
    case ir::ValueKind::ConstantAddressArray:
        return "address-array";
    default:
        return "unsupported";
    }
}

// A register named the way the emitter names it, as a machine operand.
machine::Operand register_from_name(std::string_view name) {
    if (name.size() > 1 && name.front() == 'R') {
        int number = 0;
        for (const auto character : name.substr(1)) {
            if (character < '0' || character > '9') {
                return machine::Operand::named(std::string(name));
            }
            number = number * 10 + (character - '0');
        }
        return machine::Operand::physical(number);
    }
    return machine::Operand::named(std::string(name));
}


std::uint64_t round_up(std::uint64_t value, std::uint64_t alignment) {
    if (alignment <= 1) {
        return value;
    }
    return (value + alignment - 1) / alignment * alignment;
}

std::string register_name(std::size_t index) {
    std::string name = "R";
    name += std::to_string(index);
    return name;
}

// A recorded source variable is the alloca IRGen named `<variable>.addr`; a
// shadowed declaration keeps a numeric suffix after the marker (`x.addr.4`). The
// spelling decides whether the backend writes a `V` record for the object, which
// is the same rule `src/ir/passes.cpp` uses to refuse promoting one.
bool is_recorded_variable_name(const std::string& name) {
    const auto marker = name.find(".addr");
    if (marker == std::string::npos) {
        return false;
    }
    const std::string tail = name.substr(marker + 5);
    if (tail.empty()) {
        return true;
    }
    return tail.front() == '.' && tail.size() > 1 &&
           std::all_of(tail.begin() + 1, tail.end(), [](char character) {
               return std::isdigit(static_cast<unsigned char>(character)) != 0;
           });
}

// A 64-bit integer is wider than the KR32 word. Such a value occupies two
// consecutive frame words, low word first, and travels in the R0/R1 register
// pair, which plan.md §10.2 specifies for 64-bit arguments and returns.
bool is_wide(ir::TypePtr type) {
    return type && type->kind == ir::TypeKind::Integer && type->bits > 32;
}

// Instructions that lower to a call and therefore clobber the caller-saved
// scratch set. The atomic lock/unlock intrinsics call the runtime hash-lock
// helpers; wide division and remainder call the __krc_*di3 helpers.
bool is_call_like(const ir::Instruction& instruction) {
    if (instruction.opcode == ir::Opcode::Call ||
        instruction.opcode == ir::Opcode::Invoke) {
        return true;
    }
    if (instruction.opcode == ir::Opcode::Intrinsic &&
        (instruction.intrinsic == ir::Intrinsic::AtomicLock ||
         instruction.intrinsic == ir::Intrinsic::AtomicUnlock)) {
        return true;
    }
    if (!is_wide(instruction.type)) {
        return false;
    }
    return instruction.opcode == ir::Opcode::UDiv ||
           instruction.opcode == ir::Opcode::SDiv ||
           instruction.opcode == ir::Opcode::URem ||
           instruction.opcode == ir::Opcode::SRem;
}

// The GPRs a folded address may name directly as its base: the three
// callee-saved allocator homes and the four caller-saved homes. R0/R1/R2 are
// lowering scratch, R4/R5 carry aggregates and indirect-call targets, and R7/R11
// are the frame and thread pointers, so none of those is a stable address base.
bool is_address_base_register(std::uint32_t reg) {
    return (reg >= 8 && reg <= 10) || (reg >= 12 && reg <= 15);
}

// A value the KR32 emitter can hold in an R12-R15 home: a word integer or
// pointer produced by an instruction. Alloca values are frame addresses, Phi
// values are written on edges, and wide, floating and aggregate values travel
// other paths; none of those is an allocation candidate, so the shared allocator
// must not colour them.
bool is_allocatable_value(const ir::Instruction& instruction) {
    if (instruction.opcode == ir::Opcode::Phi ||
        instruction.opcode == ir::Opcode::Alloca) {
        return false;
    }
    if (!instruction.type) {
        return false;
    }
    if (instruction.type->kind != ir::TypeKind::Integer &&
        instruction.type->kind != ir::TypeKind::Pointer) {
        return false;
    }
    return instruction.type->bits <= 32;
}

// Every block a terminator can reach. `switch` keeps its case targets beside the
// default in `successors`, but reading both here costs nothing and cannot miss
// an edge if a producer sets only one of the two.
std::vector<const ir::BasicBlock*> branch_targets(const ir::Instruction& terminator) {
    std::vector<const ir::BasicBlock*> targets;
    for (const auto* successor : terminator.successors) {
        if (successor != nullptr) {
            targets.push_back(successor);
        }
    }
    for (const auto& entry : terminator.switch_cases) {
        if (entry.second != nullptr) {
            targets.push_back(entry.second);
        }
    }
    if (terminator.default_successor != nullptr) {
        targets.push_back(terminator.default_successor);
    }
    return targets;
}

// Keeps the caller-saved allocations the shared allocator produced for values
// that cross blocks, when no call-like instruction sits on a path from the
// definition to a use. The shared liveness model knows nothing about calls, so
// a value that lives in an R12-R15 home across a call would be clobbered.
// Candidates are never phi operands (see `compute_allocation`), so the shared
// model's omission of phi-edge uses does not affect this walk. Functions with EH
// edges are refused whole for the same reason `allocate_callee_saved` refuses
// them: the unwinder enters a landing pad with its own register state.
void keep_cross_block_allocations(
    const ir::Function& function, const RegisterAllocation& allocation,
    const std::unordered_set<const ir::Value*>& call_like,
    std::unordered_map<const ir::Value*, std::uint32_t>& kept) {
    if (function.blocks.empty() || allocation.registers.empty()) {
        return;
    }
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (instruction && (instruction->opcode == ir::Opcode::Invoke ||
                                instruction->opcode == ir::Opcode::LandingPad)) {
                return;
            }
        }
    }
    const std::size_t block_count = function.blocks.size();
    std::unordered_map<const ir::BasicBlock*, std::size_t> block_index;
    for (std::size_t index = 0; index < block_count; ++index) {
        if (function.blocks[index]) {
            block_index.emplace(function.blocks[index].get(), index);
        }
    }
    std::vector<std::vector<std::size_t>> successors(block_count);
    for (std::size_t index = 0; index < block_count; ++index) {
        const auto& block = function.blocks[index];
        if (!block || !block->terminator()) {
            continue;
        }
        for (const auto* target : branch_targets(*block->terminator())) {
            const auto found = block_index.find(target);
            if (found != block_index.end()) {
                successors[index].push_back(found->second);
            }
        }
    }
    std::unordered_set<const ir::Value*> tracked;
    for (const auto& entry : allocation.registers) {
        tracked.insert(entry.first);
    }
    std::vector<std::unordered_set<const ir::Value*>> uses(block_count);
    std::vector<std::unordered_set<const ir::Value*>> defs(block_count);
    std::unordered_map<const ir::Value*, std::size_t> use_count;
    for (std::size_t index = 0; index < block_count; ++index) {
        const auto& block = function.blocks[index];
        if (!block) {
            continue;
        }
        std::unordered_set<const ir::Value*> defined_so_far;
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            for (const auto* operand : instruction->operands) {
                if (operand != nullptr && tracked.count(operand) != 0) {
                    ++use_count[operand];
                    if (defined_so_far.count(operand) == 0) {
                        uses[index].insert(operand);
                    }
                }
            }
            if (tracked.count(instruction.get()) != 0) {
                defs[index].insert(instruction.get());
                defined_so_far.insert(instruction.get());
            }
        }
    }
    std::vector<std::unordered_set<const ir::Value*>> live_in(block_count);
    std::vector<std::unordered_set<const ir::Value*>> live_out(block_count);
    bool changed = true;
    while (changed) {
        changed = false;
        for (std::size_t reverse = 0; reverse < block_count; ++reverse) {
            const auto index = block_count - 1 - reverse;
            std::unordered_set<const ir::Value*> outgoing;
            for (const auto successor : successors[index]) {
                outgoing.insert(live_in[successor].begin(), live_in[successor].end());
            }
            std::unordered_set<const ir::Value*> incoming = uses[index];
            for (const auto value : outgoing) {
                if (defs[index].count(value) == 0) {
                    incoming.insert(value);
                }
            }
            if (outgoing != live_out[index]) {
                live_out[index] = std::move(outgoing);
                changed = true;
            }
            if (incoming != live_in[index]) {
                live_in[index] = std::move(incoming);
                changed = true;
            }
        }
    }
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            const auto found = allocation.registers.find(instruction.get());
            if (found == allocation.registers.end() ||
                kept.count(instruction.get()) != 0 ||
                use_count.find(instruction.get()) == use_count.end()) {
                continue;
            }
            bool crosses_call = false;
            for (std::size_t index = 0; index < block_count && !crosses_call; ++index) {
                const auto& candidate_block = function.blocks[index];
                if (!candidate_block) {
                    continue;
                }
                bool live = live_out[index].count(instruction.get()) != 0;
                for (auto iterator = candidate_block->instructions.rbegin();
                     iterator != candidate_block->instructions.rend(); ++iterator) {
                    const auto& current = *iterator;
                    if (!current) {
                        continue;
                    }
                    const bool is_definition = current.get() == instruction.get();
                    if (!is_definition && live && call_like.count(current.get()) != 0) {
                        crosses_call = true;
                        break;
                    }
                    if (is_definition) {
                        live = false;
                    } else {
                        for (const auto* operand : current->operands) {
                            if (operand == instruction.get()) {
                                live = true;
                                break;
                            }
                        }
                    }
                }
            }
            if (crosses_call) {
                continue;
            }
            kept.emplace(instruction.get(), found->second);
        }
    }
}

std::string wide_helper_name(ir::Opcode opcode) {
    switch (opcode) {
    case ir::Opcode::UDiv:
        return "__krc_udivdi3";
    case ir::Opcode::SDiv:
        return "__krc_sdivdi3";
    case ir::Opcode::URem:
        return "__krc_umoddi3";
    case ir::Opcode::SRem:
        return "__krc_smoddi3";
    default:
        return {};
    }
}

const char* const kWideHelpers[] = {"__krc_udivdi3", "__krc_sdivdi3", "__krc_umoddi3",
                                    "__krc_smoddi3"};

std::string load_opcode(ir::TypePtr type) {
    if (!type || type->kind != ir::TypeKind::Integer) {
        return "LOAD";
    }
    switch (type->bits) {
    case 1:
        // A bool is one byte, never a word: a word load would fold the
        // neighbouring padding bytes into the value.
        return "LOAD8U";
    case 8:
        return type->is_signed ? "LOAD8S" : "LOAD8U";
    case 16:
        return type->is_signed ? "LOAD16S" : "LOAD16U";
    default:
        return "LOAD";
    }
}

std::string store_opcode(ir::TypePtr type) {
    if (!type || type->kind != ir::TypeKind::Integer) {
        return "STORE";
    }
    switch (type->bits) {
    case 1:
        return "STORE8";
    case 8:
        return "STORE8";
    case 16:
        return "STORE16";
    default:
        return "STORE";
    }
}

// The KR32 ALU class takes its second operand either from the register named by
// bits 16..13 or from the 11-bit inline field, sign-extended. A constant in that
// field (-1024..1023) therefore need not be materialised into a register first;
// the bound is the assembler's own inline-immediate test
// (docs/targets/kr32.md: "inline 11-bit immediates with extension words").
bool fits_inline_literal(std::int64_t value) {
    return value >= -1024 && value <= 1023;
}

// Returns the literal an instruction can carry inline, or null when the operand
// has to reach it through a register. An out-of-range constant keeps the
// register form deliberately: an extension-word operand is a separate change
// with its own measurement, so this one covers the inline field only.
const ir::ConstantInt* inline_literal(const ir::Value* value) {
    if (!value || value->kind != ir::ValueKind::ConstantInt) {
        return nullptr;
    }
    const auto* constant = static_cast<const ir::ConstantInt*>(value);
    return fits_inline_literal(constant->value) ? constant : nullptr;
}

// The literal form of a comparison against a constant, and the predicate that
// literal belongs to.
struct InlineCompare {
    ir::ICmpPredicate predicate = ir::ICmpPredicate::Eq;
    std::int64_t literal = 0;
};

// The inline form of `left <predicate> right` when `right` is a constant.
//
// The inline field is a signed 11-bit immediate (fits_inline_literal), so a bound
// of 1024 - or the signed boundary -1025 - cannot be named directly and reached
// the ALU through a materialised register. The comparison it belongs to has an
// equivalent adjacent form that names the neighbour: `x < 1024` is `x <= 1023`,
// `x <= -1025` is `x < -1024`, and likewise for the unsigned and `>` pairs; the
// integer domain is discrete, so the neighbouring constant changes only which
// predicate tests it. The rewrite is taken only when the original literal misses
// the field and the neighbour fits it, so a comparison whose literal already fits
// - or whose neighbour also does not - keeps exactly the form the IR wrote.
std::optional<InlineCompare> inline_compare(ir::ICmpPredicate predicate,
                                            const ir::Value* right) {
    // A null pointer constant is zero in every lowering this backend has: it is the
    // value `load_value` materialises, and it is the value the IR means. Naming it
    // inline is the same form an integer zero takes (`CMP rd, #0`), so the compare
    // does not build the zero in a register first. `ConstantUndef` compares the same
    // way `load_value` lowers it.
    if (right != nullptr && (right->kind == ir::ValueKind::ConstantNull ||
                             right->kind == ir::ValueKind::ConstantUndef)) {
        return InlineCompare{predicate, 0};
    }
    const auto* constant = dynamic_cast<const ir::ConstantInt*>(right);
    if (!constant) {
        return std::nullopt;
    }
    if (fits_inline_literal(constant->value)) {
        return InlineCompare{predicate, constant->value};
    }
    ir::ICmpPredicate moved = predicate;
    std::int64_t step = 0;
    switch (predicate) {
    case ir::ICmpPredicate::Ult:
        moved = ir::ICmpPredicate::Ule;
        step = -1;
        break;
    case ir::ICmpPredicate::Ule:
        moved = ir::ICmpPredicate::Ult;
        step = 1;
        break;
    case ir::ICmpPredicate::Ugt:
        moved = ir::ICmpPredicate::Uge;
        step = 1;
        break;
    case ir::ICmpPredicate::Uge:
        moved = ir::ICmpPredicate::Ugt;
        step = -1;
        break;
    case ir::ICmpPredicate::Slt:
        moved = ir::ICmpPredicate::Sle;
        step = -1;
        break;
    case ir::ICmpPredicate::Sle:
        moved = ir::ICmpPredicate::Slt;
        step = 1;
        break;
    case ir::ICmpPredicate::Sgt:
        moved = ir::ICmpPredicate::Sge;
        step = 1;
        break;
    case ir::ICmpPredicate::Sge:
        moved = ir::ICmpPredicate::Sgt;
        step = -1;
        break;
    case ir::ICmpPredicate::Eq:
    case ir::ICmpPredicate::Ne:
        // Equality has no adjacent form: both operands are named, not bounded.
        return std::nullopt;
    }
    if ((step < 0 && constant->value == std::numeric_limits<std::int64_t>::min()) ||
        (step > 0 && constant->value == std::numeric_limits<std::int64_t>::max())) {
        return std::nullopt;
    }
    const auto adjacent = constant->value + step;
    if (!fits_inline_literal(adjacent)) {
        return std::nullopt;
    }
    return InlineCompare{moved, adjacent};
}

std::string condition_for(ir::ICmpPredicate predicate) {
    switch (predicate) {
    case ir::ICmpPredicate::Eq:
        return "JZ";
    case ir::ICmpPredicate::Ne:
        return "JNZ";
    case ir::ICmpPredicate::Ugt:
        return "JHI";
    case ir::ICmpPredicate::Uge:
        return "JCS";
    case ir::ICmpPredicate::Ult:
        return "JCC";
    case ir::ICmpPredicate::Ule:
        return "JLS";
    case ir::ICmpPredicate::Sgt:
        return "JGT";
    case ir::ICmpPredicate::Sge:
        return "JGE";
    case ir::ICmpPredicate::Slt:
        return "JLT";
    case ir::ICmpPredicate::Sle:
        return "JLE";
    }
    return "JMP";
}

// A signed 64-bit comparison reduces to an unsigned comparison of the low words
// when the high words are equal: the sign bit of the low word is a magnitude bit
// of the 64-bit value. Eq and Ne are already sign-independent, and an unsigned
// predicate stays unsigned.
ir::ICmpPredicate unsigned_equivalent(ir::ICmpPredicate predicate) {
    switch (predicate) {
    case ir::ICmpPredicate::Sgt:
        return ir::ICmpPredicate::Ugt;
    case ir::ICmpPredicate::Sge:
        return ir::ICmpPredicate::Uge;
    case ir::ICmpPredicate::Slt:
        return ir::ICmpPredicate::Ult;
    case ir::ICmpPredicate::Sle:
        return ir::ICmpPredicate::Ule;
    default:
        return predicate;
    }
}

// The predicate that is true exactly when `predicate` is false. A branch whose
// true successor is the fall-through block tests the other edge instead of jumping
// over the fall-through: the same decision, with one branch instead of two.
ir::ICmpPredicate inverted_predicate(ir::ICmpPredicate predicate) {
    switch (predicate) {
    case ir::ICmpPredicate::Eq:
        return ir::ICmpPredicate::Ne;
    case ir::ICmpPredicate::Ne:
        return ir::ICmpPredicate::Eq;
    case ir::ICmpPredicate::Ugt:
        return ir::ICmpPredicate::Ule;
    case ir::ICmpPredicate::Uge:
        return ir::ICmpPredicate::Ult;
    case ir::ICmpPredicate::Ult:
        return ir::ICmpPredicate::Uge;
    case ir::ICmpPredicate::Ule:
        return ir::ICmpPredicate::Ugt;
    case ir::ICmpPredicate::Sgt:
        return ir::ICmpPredicate::Sle;
    case ir::ICmpPredicate::Sge:
        return ir::ICmpPredicate::Slt;
    case ir::ICmpPredicate::Slt:
        return ir::ICmpPredicate::Sge;
    case ir::ICmpPredicate::Sle:
        return ir::ICmpPredicate::Sgt;
    }
    return predicate;
}

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

// `LEA Rn, [R7 + d]` / `[R7 - d]`, the frame-address form this backend emits.
// The displacement is the operand's signed 32-bit value; a missing displacement
// means zero.
bool parse_lea_frame(std::string_view text, std::string& reg, std::int32_t& offset) {
    constexpr std::string_view prefix = "LEA ";
    if (text.substr(0, prefix.size()) != prefix) {
        return false;
    }
    text.remove_prefix(prefix.size());
    const auto comma = text.find(',');
    if (comma == std::string_view::npos) {
        return false;
    }
    const auto name = trimmed(text.substr(0, comma));
    if (name.size() < 2 || name.front() != 'R') {
        return false;
    }
    text = trimmed(text.substr(comma + 1));
    if (text.size() < 2 || text.front() != '[' || text.back() != ']') {
        return false;
    }
    text.remove_prefix(1);
    text.remove_suffix(1);
    text = trimmed(text);
    constexpr std::string_view base = "R7";
    if (text.substr(0, base.size()) != base) {
        return false;
    }
    text.remove_prefix(base.size());
    text = trimmed(text);
    std::int32_t value = 0;
    if (!text.empty()) {
        if (text.size() < 2 || (text.front() != '+' && text.front() != '-')) {
            return false;
        }
        const bool negative = text.front() == '-';
        text.remove_prefix(1);
        text = trimmed(text);
        if (text.empty()) {
            return false;
        }
        std::int64_t magnitude = 0;
        for (const auto character : text) {
            if (character < '0' || character > '9') {
                return false;
            }
            magnitude = magnitude * 10 + (character - '0');
            if (magnitude > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) + 1) {
                return false;
            }
        }
        value = static_cast<std::int32_t>(negative ? -magnitude : magnitude);
    }
    reg = std::string(name);
    offset = value;
    return true;
}

// `ADD Rn, Rn, #k`: the constant advance this fold consumes.
bool parse_add_immediate(std::string_view text, std::string& reg, std::int32_t& addend) {
    constexpr std::string_view prefix = "ADD ";
    if (text.substr(0, prefix.size()) != prefix) {
        return false;
    }
    text.remove_prefix(prefix.size());
    const auto first = text.find(',');
    if (first == std::string_view::npos) {
        return false;
    }
    const auto destination = trimmed(text.substr(0, first));
    text = trimmed(text.substr(first + 1));
    const auto second = text.find(',');
    if (second == std::string_view::npos) {
        return false;
    }
    const auto source = trimmed(text.substr(0, second));
    text = trimmed(text.substr(second + 1));
    if (destination != source || text.empty() || text.front() != '#') {
        return false;
    }
    text.remove_prefix(1);
    const bool negative = !text.empty() && text.front() == '-';
    if (negative) {
        text.remove_prefix(1);
    }
    if (text.empty()) {
        return false;
    }
    std::int64_t magnitude = 0;
    for (const auto character : text) {
        if (character < '0' || character > '9') {
            return false;
        }
        magnitude = magnitude * 10 + (character - '0');
        if (magnitude > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max()) + 1) {
            return false;
        }
    }
    addend = static_cast<std::int32_t>(negative ? -magnitude : magnitude);
    reg = std::string(destination);
    return true;
}

}  // namespace

// A frame address materialised by `LEA Rd, [R7 + d]` and then advanced by a
// constant `ADD Rd, Rd, #k` is one effective address: the pair folds into the
// LEA with the summed displacement. Both instructions compute at the target's
// 32-bit address width and neither touches the flags, so the folded LEA is the
// same computation (and the assembler reaches the same extension word for the
// summed displacement that the two instructions used between them).
//
// The window looks through `.Ldbg.` line labels, which carry no control flow;
// any other label ends it, because a branch target between the two instructions
// would enter at the ADD. A pair that is not adjacent after that is left alone.
// This covers the shapes the GEP lowering does not fold itself: a constant added
// to a frame address by a separate IR instruction, such as a `bitcast` of an
// alloca followed by `getelementptr`.
std::string fold_lea_add(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trimmed(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' && candidate.rfind(".Ldbg.", 0) == 0)) {
                ++at;
                continue;
            }
            break;
        }
        return at;
    };
    std::vector<bool> dead(lines.size(), false);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        std::string reg;
        std::int32_t offset = 0;
        if (!parse_lea_frame(trimmed(lines[index]), reg, offset)) {
            continue;
        }
        const auto next = next_instruction(index + 1);
        if (next >= lines.size()) {
            continue;
        }
        std::string add_reg;
        std::int32_t addend = 0;
        if (!parse_add_immediate(trimmed(lines[next]), add_reg, addend) || add_reg != reg) {
            continue;
        }
        const auto folded = static_cast<std::int32_t>(static_cast<std::uint32_t>(offset) +
                                                      static_cast<std::uint32_t>(addend));
        const auto magnitude = static_cast<std::int64_t>(folded);
        lines[index] = "        LEA " + reg + ", [R7 " + (folded < 0 ? "- " : "+ ") +
                       std::to_string(magnitude < 0 ? -magnitude : magnitude) + "]";
        dead[next] = true;
        index = next;
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

Kr32Backend::Kr32Backend(const ir::Module& module, const target::TargetProfile& profile,
                         OptimizationLevel level)
    : module_(module), profile_(profile), level_(level) {}

std::uint64_t Kr32Backend::size_of(ir::TypePtr type, std::string& error) const {
    if (!type) {
        error = "missing IR type in backend";
        return 0;
    }
    switch (type->kind) {
    case ir::TypeKind::Void:
        return 0;
    case ir::TypeKind::Integer:
    case ir::TypeKind::Float:
        return type->bits == 0 ? (type->kind == ir::TypeKind::Float ? 8 : 4)
                               : (type->bits + 7) / 8;
    case ir::TypeKind::Pointer:
        return profile_.pointer_bits / 8;
    case ir::TypeKind::Array:
        return size_of(type->element, error) * type->count;
    case ir::TypeKind::Struct: {
        if (type->has_explicit_layout()) {
            return type->explicit_size;
        }
        std::uint64_t offset = 0;
        std::uint64_t alignment = 1;
        for (const auto field : type->fields) {
            const auto field_alignment = align_of(field);
            alignment = std::max(alignment, field_alignment);
            offset = (offset + field_alignment - 1) / field_alignment * field_alignment;
            offset += size_of(field, error);
        }
        return (offset + alignment - 1) / alignment * alignment;
    }
    case ir::TypeKind::Union: {
        std::uint64_t size = 0;
        for (const auto field : type->fields) {
            size = std::max(size, size_of(field, error));
        }
        return size;
    }
    case ir::TypeKind::Function:
        error = "function values have no object size";
        return 0;
    }
    return 0;
}

std::uint64_t Kr32Backend::align_of(ir::TypePtr type) const {
    if (!type) {
        return 1;
    }
    switch (type->kind) {
    case ir::TypeKind::Void:
        return 1;
    case ir::TypeKind::Integer:
    case ir::TypeKind::Float:
        return std::max<std::uint64_t>(1, (type->bits + 7) / 8);
    case ir::TypeKind::Pointer:
        return profile_.pointer_bits / 8;
    case ir::TypeKind::Array:
        return align_of(type->element);
    case ir::TypeKind::Struct: {
        if (type->has_explicit_layout() && type->explicit_alignment != 0) {
            return type->explicit_alignment;
        }
        std::uint64_t alignment = 1;
        for (const auto field : type->fields) {
            alignment = std::max(alignment, align_of(field));
        }
        return alignment;
    }
    case ir::TypeKind::Union: {
        std::uint64_t alignment = 1;
        for (const auto field : type->fields) {
            alignment = std::max(alignment, align_of(field));
        }
        return alignment;
    }
    case ir::TypeKind::Function:
        return 1;
    }
    return 1;
}

// A memory-class aggregate return is copied to a caller-owned destination
// supplied in R4, which does not consume an argument register:
// docs/abi.md, KR32.
bool Kr32Backend::is_memory_class_return(ir::TypePtr type) const {
    if (!type || (type->kind != ir::TypeKind::Struct && type->kind != ir::TypeKind::Union)) {
        return false;
    }
    std::string error;
    const auto size = size_of(type, error);
    return error.empty() && size > 8;
}

// The signed 32-bit range of an encoded displacement. A constant GEP term
// outside it is not folded: the general GEP path materialises the index and
// uses the machine's 32-bit multiply/add, as kr232 does.
constexpr std::int64_t kGepDisplacementLimit = 2147483647LL;

std::optional<std::int32_t> scaled_gep_offset(const ir::ConstantInt& constant,
                                              std::uint64_t stride) {
    if (stride == 0 || constant.value == 0) {
        return 0;
    }
    if (stride > static_cast<std::uint64_t>(kGepDisplacementLimit)) {
        return std::nullopt;
    }
    const auto stride64 = static_cast<std::int64_t>(stride);
    if (constant.value > kGepDisplacementLimit / stride64 ||
        constant.value < -kGepDisplacementLimit / stride64) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(constant.value * stride64);
}

std::optional<std::int32_t> Kr32Backend::constant_gep_offset(
    const ir::Instruction& instruction, std::string& error) const {
    if (instruction.operands.empty() || !instruction.source_type) {
        return std::nullopt;
    }
    ir::TypePtr current = instruction.source_type;
    std::int64_t pending = 0;
    for (std::size_t index = 1; index < instruction.operands.size(); ++index) {
        std::uint64_t stride = 1;
        if (current && (current->kind == ir::TypeKind::Struct ||
                        current->kind == ir::TypeKind::Union) &&
            index > 1) {
            const auto* constant =
                dynamic_cast<const ir::ConstantInt*>(instruction.operands[index]);
            if (!constant || constant->value < 0 ||
                static_cast<std::size_t>(constant->value) >= current->fields.size()) {
                error = "invalid aggregate member index";
                return std::nullopt;
            }
            std::uint64_t offset = 0;
            if (current->kind == ir::TypeKind::Struct) {
                if (current->has_explicit_layout()) {
                    offset = current->field_offsets[static_cast<std::size_t>(
                        constant->value)];
                } else {
                    for (std::int64_t field = 0; field < constant->value; ++field) {
                        const auto field_alignment = align_of(
                            current->fields[static_cast<std::size_t>(field)]);
                        offset = (offset + field_alignment - 1) / field_alignment *
                                 field_alignment;
                        offset += size_of(current->fields[static_cast<std::size_t>(field)],
                                          error);
                    }
                    const auto field_alignment = align_of(
                        current->fields[static_cast<std::size_t>(constant->value)]);
                    offset = (offset + field_alignment - 1) / field_alignment * field_alignment;
                }
            }
            if (!error.empty()) {
                return std::nullopt;
            }
            current = current->fields[static_cast<std::size_t>(constant->value)];
            if (offset > static_cast<std::uint64_t>(kGepDisplacementLimit) ||
                pending > kGepDisplacementLimit - static_cast<std::int64_t>(offset)) {
                return std::nullopt;
            }
            pending += static_cast<std::int64_t>(offset);
            continue;
        }
        if (index == 1) {
            stride = size_of(current, error);
        } else if (current && current->kind == ir::TypeKind::Array) {
            current = current->element;
            stride = size_of(current, error);
        } else if (current && current->kind == ir::TypeKind::Pointer) {
            current = current->element;
            stride = size_of(current, error);
        }
        if (!error.empty()) {
            return std::nullopt;
        }
        const auto* constant =
            dynamic_cast<const ir::ConstantInt*>(instruction.operands[index]);
        if (!constant) {
            // A dynamic index is not a constant displacement; the emitter's
            // general GEP path owns it.
            return std::nullopt;
        }
        const auto term = scaled_gep_offset(*constant, stride);
        if (!term) {
            return std::nullopt;
        }
        if (pending > kGepDisplacementLimit - *term ||
            pending < -kGepDisplacementLimit - *term) {
            return std::nullopt;
        }
        pending += *term;
    }
    return static_cast<std::int32_t>(pending);
}

std::string Kr32Backend::block_label(const ir::Function& function,
                                     const ir::BasicBlock& block) const {
    return ".L" + function.name + "." + block.name;
}

std::string Kr32Backend::escape_string(const std::vector<std::uint8_t>& bytes) const {
    std::string result;
    for (const auto byte : bytes) {
        if (!result.empty()) {
            result += ", ";
        }
        result += std::to_string(static_cast<unsigned>(byte));
    }
    return result;
}

std::unordered_map<const ir::Instruction*, const ir::Instruction*>
Kr32Backend::parameter_alloca_aliases(const ir::Function& function) const {
    std::unordered_map<const ir::Instruction*, const ir::Instruction*> aliases;
    // The IR promotion at `-O2`/`-Os` would delete the recorded variable's debug
    // home, while a parameter's `V` record already names its ABI home. The alias
    // is therefore a lowering for every optimised level: the object and its
    // pointer word disappear, the copy store is already written by the prologue,
    // and every load or store through the alloca addresses the ABI home. `-O0`
    // stays frame-per-value.
    if (!optimizes(level_) || function.parameters.empty() ||
        (function.type != nullptr && function.type->variadic) ||
        function.blocks.empty()) {
        return aliases;
    }
    std::unordered_set<const ir::Value*> parameters;
    for (const auto& parameter : function.parameters) {
        if (parameter != nullptr && parameter->type != nullptr &&
            (parameter->type->kind == ir::TypeKind::Integer ||
             parameter->type->kind == ir::TypeKind::Pointer) &&
            !is_wide(parameter->type)) {
            parameters.insert(parameter.get());
        }
    }
    if (parameters.empty()) {
        return aliases;
    }
    const ir::BasicBlock* entry = function.blocks.front().get();
    // A block that is itself a branch target can run more than once; the
    // first-access ordering below assumes the entry block runs once.
    for (const auto& block : function.blocks) {
        if (!block || !block->terminator()) {
            continue;
        }
        for (const auto* target : branch_targets(*block->terminator())) {
            if (target == entry) {
                return aliases;
            }
        }
    }
    std::unordered_map<const ir::Instruction*, std::size_t> entry_position;
    for (std::size_t index = 0; index < entry->instructions.size(); ++index) {
        entry_position.emplace(entry->instructions[index].get(), index);
    }
    struct Access {
        const ir::Instruction* instruction = nullptr;
        bool store = false;
    };
    std::unordered_map<const ir::Instruction*, std::vector<Access>> accesses;
    std::unordered_set<const ir::Instruction*> escaped;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr) {
                continue;
            }
            for (std::size_t index = 0; index < instruction->operands.size(); ++index) {
                const auto* alloca =
                    dynamic_cast<const ir::Instruction*>(instruction->operands[index]);
                if (alloca == nullptr || alloca->opcode != ir::Opcode::Alloca) {
                    continue;
                }
                const bool load = instruction->opcode == ir::Opcode::Load && index == 0 &&
                                  instruction->operands[0] == alloca;
                const bool store = instruction->opcode == ir::Opcode::Store && index == 1 &&
                                   instruction->operands[1] == alloca;
                if ((!load && !store) || instruction->is_volatile) {
                    escaped.insert(alloca);
                    continue;
                }
                accesses[alloca].push_back({instruction.get(), store});
            }
            for (const auto& incoming : instruction->incoming) {
                const auto* alloca = dynamic_cast<const ir::Instruction*>(incoming.first);
                if (alloca != nullptr && alloca->opcode == ir::Opcode::Alloca) {
                    escaped.insert(alloca);
                }
            }
        }
    }
    std::unordered_map<const ir::Value*, std::size_t> claimed;
    for (const auto& instruction : entry->instructions) {
        if (instruction == nullptr || instruction->opcode != ir::Opcode::Alloca ||
            instruction->allocated_type == nullptr || instruction->is_volatile ||
            escaped.count(instruction.get()) != 0) {
            continue;
        }
        const auto access_it = accesses.find(instruction.get());
        if (access_it == accesses.end() || access_it->second.empty()) {
            continue;
        }
        const ir::Value* source = nullptr;
        for (const auto& parameter : function.parameters) {
            if (parameter != nullptr && parameters.count(parameter.get()) != 0 &&
                instruction->name == parameter->name + ".addr") {
                source = parameter.get();
                break;
            }
        }
        // The object is the parameter's own storage: IRGen names it
        // `<parameter>.addr`, allocates the parameter's type, and the debug
        // record for that name is the parameter's `V` record, which already
        // points at the ABI home. A narrower object fits inside the four-byte
        // home; a wider one, a float (whose slot is read differently) or an
        // aggregate is refused.
        if (source == nullptr ||
            !ir::same_type(instruction->allocated_type, source->type)) {
            continue;
        }
        std::string size_error;
        const auto size = size_of(source->type, size_error);
        if (!size_error.empty() || size > 4) {
            continue;
        }
        // The first access to the object must be the copy store of the
        // parameter. A load before it would read the parameter home where the
        // separate object was uninitialised; an earlier store would make the
        // parameter home hold something the parameter never had.
        std::vector<const ir::Instruction*> entry_accesses;
        for (const auto& access : access_it->second) {
            if (access.instruction->parent == entry) {
                entry_accesses.push_back(access.instruction);
            }
        }
        std::sort(entry_accesses.begin(), entry_accesses.end(),
                  [&](const ir::Instruction* left, const ir::Instruction* right) {
                      return entry_position.at(left) < entry_position.at(right);
                  });
        if (entry_accesses.empty()) {
            continue;
        }
        const ir::Instruction* copy_store = entry_accesses.front();
        if (copy_store->opcode != ir::Opcode::Store || copy_store->operands.size() < 2 ||
            copy_store->operands[0] != source ||
            copy_store->operands[1] != instruction.get()) {
            continue;
        }
        // Any later store of a different value overwrites the same word the
        // parameter's SSA home reads. It is safe only when every use of the
        // parameter value precedes the first such store and none is in another
        // block; otherwise the alias would change what the parameter reads.
        bool has_other_store = false;
        std::size_t first_other_store = std::numeric_limits<std::size_t>::max();
        for (const auto& access : access_it->second) {
            if (!access.store || access.instruction == copy_store) {
                continue;
            }
            const ir::Value* stored = access.instruction->operands.empty()
                                          ? nullptr
                                          : access.instruction->operands[0];
            if (stored == source) {
                continue;
            }
            has_other_store = true;
            if (access.instruction->parent == entry) {
                const auto position = entry_position.find(access.instruction);
                if (position != entry_position.end()) {
                    first_other_store = std::min(first_other_store, position->second);
                }
            }
        }
        if (has_other_store) {
            bool uses_ok = true;
            for (const auto& block : function.blocks) {
                if (block.get() == entry) {
                    continue;
                }
                for (const auto& other : block->instructions) {
                    if (other == nullptr) {
                        continue;
                    }
                    for (const auto* operand : other->operands) {
                        if (operand == source) {
                            uses_ok = false;
                        }
                    }
                    for (const auto& incoming : other->incoming) {
                        if (incoming.first == source) {
                            uses_ok = false;
                        }
                    }
                }
            }
            if (uses_ok && first_other_store != std::numeric_limits<std::size_t>::max()) {
                for (const auto& other : entry->instructions) {
                    if (other == nullptr || other.get() == copy_store) {
                        continue;
                    }
                    bool uses_source = false;
                    for (const auto* operand : other->operands) {
                        if (operand == source) {
                            uses_source = true;
                        }
                    }
                    for (const auto& incoming : other->incoming) {
                        if (incoming.first == source) {
                            uses_source = true;
                        }
                    }
                    if (!uses_source) {
                        continue;
                    }
                    const auto position = entry_position.find(other.get());
                    if (position != entry_position.end() &&
                        position->second >= first_other_store) {
                        uses_ok = false;
                    }
                }
            }
            if (!uses_ok) {
                continue;
            }
        }
        ++claimed[source];
        aliases.emplace(instruction.get(), copy_store);
    }
    // Two allocas for one parameter would alias one home twice: refuse both
    // rather than pick which one owns it.
    for (auto alias = aliases.begin(); alias != aliases.end();) {
        const ir::Value* source = alias->second->operands[0];
        if (claimed[source] != 1) {
            alias = aliases.erase(alias);
        } else {
            ++alias;
        }
    }
    return aliases;
}

Kr32Backend::FrameLayout Kr32Backend::layout_function(const ir::Function& function) const {
    FrameLayout layout;
    std::string error;

    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if ((instruction->opcode != ir::Opcode::Call &&
                 instruction->opcode != ir::Opcode::Invoke) ||
                instruction->operands.empty()) {
                continue;
            }
            auto callee_type = instruction->operands[0]->type;
            if (callee_type && callee_type->kind == ir::TypeKind::Pointer) {
                callee_type = callee_type->element;
            }
            if (!callee_type || callee_type->kind != ir::TypeKind::Function) {
                continue;
            }
            const auto fixed = callee_type->parameters.size();
            std::size_t integer_arguments = 0;
            for (const auto& parameter : callee_type->parameters) {
                if (!parameter || ir::is_float(parameter)) {
                    continue;
                }
                if (parameter->kind == ir::TypeKind::Struct) {
                    std::string size_error;
                    const auto size = size_of(parameter, size_error);
                    if (size_error.empty()) {
                        integer_arguments += (size + 3) / 4;
                    }
                } else {
                    integer_arguments += is_wide(parameter) ? 2 : 1;
                }
            }
            const std::size_t fixed_stack_words =
                integer_arguments > 4 ? integer_arguments - 4 : 0;
            std::size_t outgoing = fixed_stack_words * 4;
            if (instruction->operands.size() > fixed + 1) {
                const auto extras = instruction->operands.size() - fixed - 1;
                outgoing = std::max<std::size_t>(outgoing,
                                                 fixed_stack_words * 4 +
                                                     extras * 8);
            }
            layout.outgoing_size = std::max<std::uint32_t>(
                layout.outgoing_size, static_cast<std::uint32_t>(outgoing));
        }
    }

    std::uint32_t offset = layout.outgoing_size;
    layout.float_temp = offset;
    offset += 8;
    if (is_memory_class_return(function.type ? function.type->return_type : nullptr)) {
        offset = static_cast<std::uint32_t>(round_up(offset, 4));
        layout.return_pointer = offset;
        layout.has_return_pointer = true;
        offset += 4;
    }
    const bool needs_eh_scratch = std::any_of(
        function.blocks.begin(), function.blocks.end(),
        [](const std::unique_ptr<ir::BasicBlock>& block) {
            return std::any_of(block->instructions.begin(), block->instructions.end(),
                               [](const std::unique_ptr<ir::Instruction>& instruction) {
                                   return instruction->opcode == ir::Opcode::LandingPad;
                               });
        });
    if (needs_eh_scratch) {
        offset = static_cast<std::uint32_t>(round_up(offset, 4));
        layout.eh_scratch = offset;
        layout.has_eh_scratch = true;
        offset += 8;
    }
    for (const auto& parameter : function.parameters) {
        const auto alignment = static_cast<std::uint32_t>(align_of(parameter->type));
        offset = static_cast<std::uint32_t>(round_up(offset, alignment));
        layout.slots.emplace(parameter.get(), offset);
        offset += static_cast<std::uint32_t>(std::max<std::uint64_t>(4, size_of(parameter->type, error)));
    }

    // At every optimised level a parameter alloca whose only writes are the
    // parameter's own copy store aliases the parameter's ABI home. The decision
    // is taken after the home is placed and before any alloca reserves, and it
    // removes both words the duplicate home used: the object and the alloca's
    // own pointer slot, which nothing reads once its copy store is suppressed.
    for (const auto& [alloca, store] : parameter_alloca_aliases(function)) {
        const auto home = layout.slots.find(store->operands[0]);
        if (home == layout.slots.end()) {
            continue;
        }
        layout.coalesced_allocas.insert(alloca);
        layout.coalesced_stores.insert(store);
        layout.alloca_offsets.emplace(alloca, home->second);
    }

    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode == ir::Opcode::Alloca) {
                if (layout.coalesced_allocas.count(instruction.get()) != 0) {
                    continue;
                }
                const auto object_size = size_of(instruction->allocated_type, error);
                const auto object_alignment = align_of(instruction->allocated_type);
                offset = static_cast<std::uint32_t>(round_up(offset, object_alignment));
                layout.alloca_offsets.emplace(instruction.get(), offset);
                offset += static_cast<std::uint32_t>(object_size);
            }
            if (!instruction->type || ir::is_void(instruction->type)) {
                continue;
            }
            // A value the allocator keeps in a register never touches its slot:
            // `load_value` and `store_value` both take the register path for it.
            // A GEP or bitcast whose address chain folded into a base+displacement
            // access likewise emits no code and needs no slot. Not reserving one
            // is the cheapest frame-byte saving available, and it needs no
            // liveness argument of its own — the allocator or the address plan
            // already made that decision.
            if (allocated_registers_.find(instruction.get()) !=
                    allocated_registers_.end() ||
                folded_address_instructions_.count(instruction.get()) != 0) {
                continue;
            }
            const auto alignment = static_cast<std::uint32_t>(align_of(instruction->type));
            offset = static_cast<std::uint32_t>(round_up(offset, alignment));
            layout.slots.emplace(instruction.get(), offset);
            offset += static_cast<std::uint32_t>(
                std::max<std::uint64_t>(ir::is_float(instruction->type) ? 8 : 4,
                                        size_of(instruction->type, error)));
        }
    }
    for (std::size_t index = 0; index < callee_saved_.size() && index < 3; ++index) {
        offset = static_cast<std::uint32_t>(round_up(offset, 4));
        layout.callee_saved_offsets[index] = offset;
        offset += 4;
    }
    // The public call convention is 16-byte alignment (docs/abi.md). A caller
    // has SP 16-aligned at CALL; CALL pushes a 4-byte return address and the
    // prologue pushes R7, leaving SP at 8 mod 16, so the frame must be 8 mod 16
    // to put SP back on a 16-byte boundary before this function calls anything
    // (D-053, audit A11).
    layout.frame_size =
        static_cast<std::uint32_t>(round_up(static_cast<std::uint64_t>(offset) + 8, 16) - 8);
    return layout;
}

std::optional<std::uint32_t> Kr32Backend::value_slot(
    const ir::Function& function, const FrameLayout& layout, const ir::Value* value,
    std::string& error) const {
    static_cast<void>(function);
    const auto found = layout.slots.find(value);
    if (found == layout.slots.end()) {
        error = "value '" + value->name + "' has no frame slot";
        return std::nullopt;
    }
    return found->second;
}

void Kr32Backend::load_value(std::string& out, const ir::Function& function,
                             const FrameLayout& layout, const ir::Value* value,
                             std::string_view reg) const {
    if (value && is_wide(value->type)) {
        if (reg != "R0") {
            fail("KR32: a 64-bit value must be loaded into the R0/R1 pair");
            return;
        }
        load_wide(out, function, layout, value);
        return;
    }
    if (!value) {
        emit_move(out, register_from_name(reg), machine::Operand::immediate(0));
        return;
    }
    switch (value->kind) {
    case ir::ValueKind::ConstantInt:
        emit_move(out, register_from_name(reg),
                  machine::Operand::immediate(
                      static_cast<const ir::ConstantInt*>(value)->value));
        return;
    case ir::ValueKind::ConstantNull:
    case ir::ValueKind::ConstantUndef:
        emit_move(out, register_from_name(reg), machine::Operand::immediate(0));
        return;
    case ir::ValueKind::Function:
    case ir::ValueKind::Global:
        emit_symbol_address(out, register_from_name(reg), value->name);
        return;
    case ir::ValueKind::ConstantFloat:
    case ir::ValueKind::ConstantDataArray:
    case ir::ValueKind::ConstantAddressArray: {
        fail("KR32: an unsupported " + std::string(value_kind_text(value->kind)) +
             " constant cannot be loaded into integer register " + std::string(reg));
        return;
    }
    case ir::ValueKind::Parameter:
    case ir::ValueKind::Instruction:
        break;
    }
    if (value->kind == ir::ValueKind::Instruction) {
        const auto* instruction = static_cast<const ir::Instruction*>(value);
        if (instruction->opcode == ir::Opcode::Alloca) {
            const auto object = layout.alloca_offsets.find(instruction);
            if (object != layout.alloca_offsets.end()) {
                machine::Instruction lea;
                lea.opcode = machine::Opcode::Lea;
                lea.operands = {register_from_name(reg),
                                machine::Operand::frame_offset(object->second)};
                emit_machine(out, lea);
                return;
            }
        }
    }
    // An allocated value lives in a register for the whole of its block, so
    // reading it is a move rather than a frame access (ADR 0049).
    if (value->kind == ir::ValueKind::Instruction) {
        const auto allocated = allocated_registers_.find(value);
        if (allocated != allocated_registers_.end()) {
            const auto home = register_name(allocated->second);
            if (home != reg) {
                emit_move(out, register_from_name(reg), register_from_name(home));
            }
            return;
        }
    }
    std::string error;
    const auto slot = value_slot(function, layout, value, error);
    if (!slot) {
        fail("KR32: " + error);
        return;
    }
    // The slot read: the densest emit site in the backend, and the one allocation
    // exists to remove.
    machine::Instruction load;
    load.opcode = machine::Opcode::Load;
    load.operands = {register_from_name(reg), machine::Operand::frame_offset(*slot)};
    emit_machine(out, load);
    annotate_source(value);
}

void Kr32Backend::store_value(std::string& out, const ir::Function& function,
                              const FrameLayout& layout, const ir::Instruction& instruction,
                              std::string_view reg) const {
    // An allocated value is kept in its register, so writing it is a move at
    // most, and nothing at all when the value is already there.
    const auto allocated = allocated_registers_.find(&instruction);
    if (allocated != allocated_registers_.end()) {
        const auto home = register_name(allocated->second);
        if (home != reg) {
            out += "        MOV " + home + ", " + std::string(reg) + "\n";
        }
        return;
    }
    if (is_wide(instruction.type)) {
        if (reg != "R0") {
            fail("KR32: a 64-bit result must be stored from the R0/R1 pair");
            return;
        }
        store_wide(out, function, layout, instruction);
        return;
    }
    std::string error;
    const auto slot = value_slot(function, layout, &instruction, error);
    if (!slot) {
        fail("KR32: " + error);
        return;
    }
    machine::Instruction store;
    store.opcode = machine::Opcode::Store;
    // Destination first, the assembler's textual order: `STORE [R7 + slot], reg`.
    store.operands = {machine::Operand::frame_offset(*slot), register_from_name(reg)};
    emit_machine(out, store);
    annotate_destination(&instruction);
}

void Kr32Backend::load_wide(std::string& out, const ir::Function& function,
                            const FrameLayout& layout, const ir::Value* value) const {
    if (!value) {
        out += "        MOV R0, #0\n";
        out += "        MOV R1, #0\n";
        return;
    }
    if (value->kind == ir::ValueKind::ConstantInt) {
        const auto constant =
            static_cast<std::uint64_t>(static_cast<const ir::ConstantInt*>(value)->value);
        out += "        MOV R0, #" +
               std::to_string(static_cast<std::int32_t>(constant & 0xFFFFFFFFu)) + "\n";
        out += "        MOV R1, #" +
               std::to_string(static_cast<std::int32_t>(constant >> 32)) + "\n";
        return;
    }
    if (value->kind == ir::ValueKind::ConstantNull ||
        value->kind == ir::ValueKind::ConstantUndef) {
        out += "        MOV R0, #0\n";
        out += "        MOV R1, #0\n";
        return;
    }
    if (value->kind == ir::ValueKind::ConstantFloat ||
        value->kind == ir::ValueKind::ConstantDataArray ||
        value->kind == ir::ValueKind::ConstantAddressArray) {
        fail("KR32: an unsupported " + std::string(value_kind_text(value->kind)) +
             " constant cannot be loaded as a 64-bit integer");
        return;
    }
    if (value->kind == ir::ValueKind::Function || value->kind == ir::ValueKind::Global) {
        out += "        LEA R0, [" + value->name + "]\n";
        out += "        MOV R1, #0\n";
        return;
    }
    std::string error;
    const auto slot = value_slot(function, layout, value, error);
    if (!slot) {
        fail("KR32: " + error);
        return;
    }
    out += "        LOAD R0, [R7 + " + std::to_string(*slot) + "]\n";
    out += "        LOAD R1, [R7 + " + std::to_string(*slot + 4) + "]\n";
}

void Kr32Backend::load_low_word(std::string& out, const ir::Function& function,
                                const FrameLayout& layout, const ir::Value* value,
                                std::string_view reg) const {
    if (!value || !is_wide(value->type)) {
        load_value(out, function, layout, value, reg);
        return;
    }
    // The low word alone addresses an object or decides a branch for every
    // value the KR32 address space can hold.
    if (value->kind == ir::ValueKind::ConstantInt) {
        const auto constant =
            static_cast<std::uint64_t>(static_cast<const ir::ConstantInt*>(value)->value);
        out += "        MOV " + std::string(reg) + ", #" +
               std::to_string(static_cast<std::int32_t>(constant & 0xFFFFFFFFu)) + "\n";
        return;
    }
    if (value->kind == ir::ValueKind::Function || value->kind == ir::ValueKind::Global) {
        out += "        LEA " + std::string(reg) + ", [" + value->name + "]\n";
        return;
    }
    if (value->kind == ir::ValueKind::ConstantNull ||
        value->kind == ir::ValueKind::ConstantUndef) {
        out += "        MOV " + std::string(reg) + ", #0\n";
        return;
    }
    if (value->kind == ir::ValueKind::ConstantFloat ||
        value->kind == ir::ValueKind::ConstantDataArray ||
        value->kind == ir::ValueKind::ConstantAddressArray) {
        fail("KR32: an unsupported " + std::string(value_kind_text(value->kind)) +
             " constant cannot be loaded into integer register " + std::string(reg));
        return;
    }
    std::string error;
    const auto slot = value_slot(function, layout, value, error);
    if (!slot) {
        fail("KR32: " + error);
        return;
    }
    out += "        LOAD " + std::string(reg) + ", [R7 + " + std::to_string(*slot) + "]\n";
}

void Kr32Backend::store_wide(std::string& out, const ir::Function& function,
                             const FrameLayout& layout,
                             const ir::Instruction& instruction) const {
    std::string error;
    const auto slot = value_slot(function, layout, &instruction, error);
    if (!slot) {
        fail("KR32: " + error);
        return;
    }
    out += "        STORE [R7 + " + std::to_string(*slot) + "], R0\n";
    out += "        STORE [R7 + " + std::to_string(*slot + 4) + "], R1\n";
}

// Lowers a 64-bit binary operation onto the 32-bit word pair. The pair is
// R0/R1 (low/high) for the first operand and R2/R3 for the second; R4..R6 are
// scratch. Division and remainder are runtime libcalls because the ISA has no
// 64-bit divide (plan.md §10.1, §14.7).
void Kr32Backend::emit_wide_binary(std::string& out, const ir::Function& function,
                                   const FrameLayout& layout,
                                   const ir::Instruction& instruction) const {
    load_wide(out, function, layout, instruction.operands[1]);
    out += "        MOV R2, R0\n";
    out += "        MOV R3, R1\n";
    load_wide(out, function, layout, instruction.operands[0]);

    const auto shift_labels = [&](const std::string& suffix) {
        const auto serial = wide_label_counter_++;
        const auto stem = ".L" + function.name + ".wide." + std::to_string(serial);
        return std::make_pair(stem + "." + suffix, stem + ".done");
    };

    switch (instruction.opcode) {
    case ir::Opcode::Add:
        out += "        ADD R0, R0, R2\n";
        out += "        SLTU R4, R0, R2\n";
        out += "        ADD R1, R1, R3\n";
        out += "        ADD R1, R1, R4\n";
        break;
    case ir::Opcode::Sub:
        out += "        SLTU R4, R0, R2\n";
        out += "        SUB R0, R0, R2\n";
        out += "        SUB R1, R1, R3\n";
        out += "        SUB R1, R1, R4\n";
        break;
    case ir::Opcode::Mul:
        out += "        MUL R4, R0, R3\n";
        out += "        MUL R5, R1, R2\n";
        out += "        MULHU R6, R0, R2\n";
        out += "        ADD R4, R4, R5\n";
        out += "        ADD R1, R4, R6\n";
        out += "        MUL R0, R0, R2\n";
        break;
    case ir::Opcode::And:
    case ir::Opcode::Or:
    case ir::Opcode::Xor: {
        const auto mnemonic = instruction.opcode == ir::Opcode::And
                                  ? "AND"
                                  : (instruction.opcode == ir::Opcode::Or ? "OR" : "XOR");
        out += "        " + std::string(mnemonic) + " R0, R0, R2\n";
        out += "        " + std::string(mnemonic) + " R1, R1, R3\n";
        break;
    }
    case ir::Opcode::Shl:
    case ir::Opcode::LShr:
    case ir::Opcode::AShr: {
        const auto labels = shift_labels("wide");
        out += "        CMP R2, #0\n";
        out += "        JZ " + labels.second + "\n";
        out += "        CMP R2, #32\n";
        out += "        JCS " + labels.first + "\n";
        // A count of 1..31 mixes both words; 32..63 keeps one word and fills
        // the other. The ISA masks shift counts to five bits, so the count of
        // zero and the count of 32 and above need their own paths.
        out += "        MOV R4, #32\n";
        out += "        SUB R4, R4, R2\n";
        if (instruction.opcode == ir::Opcode::Shl) {
            out += "        SHR R4, R0, R4\n";
            out += "        SHL R0, R0, R2\n";
            out += "        SHL R1, R1, R2\n";
            out += "        OR R1, R1, R4\n";
        } else if (instruction.opcode == ir::Opcode::LShr) {
            out += "        SHL R4, R1, R4\n";
            out += "        SHR R0, R0, R2\n";
            out += "        SHR R1, R1, R2\n";
            out += "        OR R0, R0, R4\n";
        } else {
            out += "        SHL R4, R1, R4\n";
            out += "        SHR R0, R0, R2\n";
            out += "        SAR R1, R1, R2\n";
            out += "        OR R0, R0, R4\n";
        }
        out += "        JMP " + labels.second + "\n";
        out += labels.first + ":\n";
        out += "        SUB R2, R2, #32\n";
        if (instruction.opcode == ir::Opcode::Shl) {
            out += "        SHL R1, R0, R2\n";
            out += "        MOV R0, #0\n";
        } else if (instruction.opcode == ir::Opcode::LShr) {
            out += "        SHR R0, R1, R2\n";
            out += "        MOV R1, #0\n";
        } else {
            out += "        SAR R0, R1, R2\n";
            out += "        SAR R1, R1, #31\n";
        }
        out += labels.second + ":\n";
        break;
    }
    case ir::Opcode::UDiv:
    case ir::Opcode::SDiv:
    case ir::Opcode::URem:
    case ir::Opcode::SRem:
        out += "        CALL " + wide_helper_name(instruction.opcode) + "\n";
        break;
    default:
        fail("KR32: unsupported 64-bit operation '" +
             std::string(ir::opcode_name(instruction.opcode)) + "'");
        break;
    }
    store_wide(out, function, layout, instruction);
}

// Compares the high words first under the signed predicate; when they are equal,
// the low word decides under the unsigned equivalent, since the high equal words
// make the low word's top bit a magnitude bit rather than a sign bit.
void Kr32Backend::emit_wide_icmp(std::string& out, const ir::Function& function,
                                 const FrameLayout& layout,
                                 const ir::Instruction& instruction) const {
    load_wide(out, function, layout, instruction.operands[1]);
    out += "        MOV R2, R0\n";
    out += "        MOV R3, R1\n";
    load_wide(out, function, layout, instruction.operands[0]);
    const auto serial = wide_label_counter_++;
    const auto stem = ".L" + function.name + ".icmp64." + std::to_string(serial);
    const auto low_label = stem + ".low";
    const auto high_label = stem + ".high";
    const auto done_label = stem + ".done";
    const auto condition = condition_for(instruction.icmp_predicate);
    const auto inverse = condition_for(inverted_predicate(instruction.icmp_predicate));
    const auto low_predicate = unsigned_equivalent(instruction.icmp_predicate);
    const auto low_condition = condition_for(low_predicate);
    const auto low_inverse = condition_for(inverted_predicate(low_predicate));
    out += "        MOV R4, #0\n";
    out += "        CMP R1, R3\n";
    if (machine::mnemonic_to_opcode(condition) &&
        machine::mnemonic_to_opcode(inverse)) {
        // A high word that differs decides the comparison; an equal high word defers
        // to the low word. Each path tests the false predicate and falls through to
        // the 1, so no path carries a `Jcond` followed by a `JMP`.
        out += "        JNZ " + high_label + "\n";
        out += low_label + ":\n";
        out += "        CMP R0, R2\n";
        out += "        " + low_inverse + " " + done_label + "\n";
        out += "        MOV R4, #1\n";
        out += "        JMP " + done_label + "\n";
        out += high_label + ":\n";
        out += "        " + inverse + " " + done_label + "\n";
        out += "        MOV R4, #1\n";
        out += done_label + ":\n";
        store_value(out, function, layout, instruction, "R4");
        return;
    }
    const auto true_label = stem + ".true";
    out += "        JZ " + low_label + "\n";
    out += "        " + condition + " " + true_label + "\n";
    out += "        JMP " + done_label + "\n";
    out += low_label + ":\n";
    out += "        CMP R0, R2\n";
    out += "        " + low_condition + " " + true_label + "\n";
    out += "        JMP " + done_label + "\n";
    out += true_label + ":\n";
    out += "        MOV R4, #1\n";
    out += done_label + ":\n";
    store_value(out, function, layout, instruction, "R4");
}

std::vector<std::string> Kr32Backend::wide_division_helpers() const {
    std::unordered_set<std::string> used;
    for (const auto& function : module_.functions()) {
        for (const auto& block : function->blocks) {
            for (const auto& instruction : block->instructions) {
                if (!is_wide(instruction->type)) {
                    continue;
                }
                const auto helper = wide_helper_name(instruction->opcode);
                if (!helper.empty()) {
                    used.insert(helper);
                }
            }
        }
    }
    // Emit in the fixed declaration order so the assembly stays byte
    // identical across builds (§15.6).
    std::vector<std::string> helpers;
    for (const auto* helper : kWideHelpers) {
        if (used.contains(helper)) {
            helpers.emplace_back(helper);
        }
    }
    return helpers;
}

void Kr32Backend::load_fp(std::string& out, const ir::Function& function,
                          const FrameLayout& layout, const ir::Value* value,
                          std::string_view reg) const {
    if (!value) {
        emit_zero_float(out, layout, reg, false);
        return;
    }
    if (value->kind == ir::ValueKind::ConstantFloat) {
        const auto number = static_cast<const ir::ConstantFloat*>(value)->value;
        std::uint64_t bits = 0;
        if (value->type && value->type->bits == 32) {
            const auto narrowed = static_cast<float>(number);
            std::uint32_t narrow_bits = 0;
            std::memcpy(&narrow_bits, &narrowed, sizeof(narrow_bits));
            bits = narrow_bits;
        } else {
            std::memcpy(&bits, &number, sizeof(bits));
        }
        emit_move(out, machine::Operand::physical(0),
                  machine::Operand::immediate(static_cast<std::int32_t>(bits)));
        emit_move(out, machine::Operand::physical(1),
                  machine::Operand::immediate(static_cast<std::int32_t>(bits >> 32)));
        emit_store(out, machine::Operand::frame_offset(layout.float_temp),
                   machine::Operand::physical(0));
        emit_store(out, machine::Operand::frame_offset(layout.float_temp + 4),
                   machine::Operand::physical(1));
        emit_load_opcode(out,
                         value->type && value->type->bits == 32 ? "FLOAD.W" : "FLOAD.D",
                         register_from_name(reg),
                         machine::Operand::frame_offset(layout.float_temp));
        return;
    }
    if (value->kind == ir::ValueKind::ConstantNull ||
        value->kind == ir::ValueKind::ConstantUndef) {
        emit_zero_float(out, layout, reg, false);
        return;
    }
    std::string error;
    const auto slot = value_slot(function, layout, value, error);
    if (!slot) {
        fail("KR32: " + error);
        return;
    }
    const auto width = value->type && value->type->bits == 32 ? "FLOAD.W" : "FLOAD.D";
    emit_load_opcode(out, width, register_from_name(reg),
                     machine::Operand::frame_offset(*slot));
}

void Kr32Backend::add_debug_type(ir::TypePtr type) const {
    if (!type || ir::is_void(type)) {
        return;
    }
    auto name = type_to_string(type);
    name.erase(std::remove(name.begin(), name.end(), '%'), name.end());
    std::replace(name.begin(), name.end(), ' ', '_');
    if (!debug_types_.insert(name).second) {
        return;
    }
    std::string error;
    const auto size = size_of(type, error);
    if (!error.empty()) {
        return;
    }
    debug_info_ += "T " + name + " " + std::to_string(size) + std::string(1, '\0');
    const auto name_of = [](ir::TypePtr value) {
        auto text = type_to_string(value);
        text.erase(std::remove(text.begin(), text.end(), '%'), text.end());
        std::replace(text.begin(), text.end(), ' ', '_');
        return text;
    };
    if (type->kind == ir::TypeKind::Struct) {
        // The base field has always existed in the C record; it is written now,
        // with `-` for a type that has no base (docs/symbols.md v1.1). Emit the
        // base's own record first so a reader can follow the name.
        if (type->base_type) {
            add_debug_type(type->base_type);
        }
        debug_info_ += "C " + name + " " + std::to_string(size) + " " +
                       (type->base.empty() ? "-" : type->base) +
                       std::string(1, '\0');
        std::uint64_t offset = 0;
        for (std::size_t index = 0; index < type->fields.size(); ++index) {
            const auto& field = type->fields[index];
            std::string field_error;
            const auto field_size = size_of(field, field_error);
            if (!field_error.empty()) {
                continue;
            }
            std::uint64_t member_offset = offset;
            if (type->has_explicit_layout()) {
                member_offset = type->field_offsets[index];
            } else {
                const auto alignment = align_of(field);
                offset = round_up(offset, alignment);
                member_offset = offset;
            }
            const auto field_name = index < type->field_names.size()
                                        ? type->field_names[index]
                                        : std::to_string(index);
            debug_info_ += "M " + name + " " + field_name + " " +
                           std::to_string(member_offset) + " " + [&] {
                               auto field_type = type_to_string(field);
                               field_type.erase(std::remove(field_type.begin(), field_type.end(),
                                                            '%'),
                                               field_type.end());
                               std::replace(field_type.begin(), field_type.end(), ' ', '_');
                               return field_type;
                           }() + " " + std::to_string(field_size) +
                           std::string(1, '\0');
            add_debug_type(field);
            if (!type->has_explicit_layout()) {
                offset += field_size;
            }
        }
    } else if (type->kind == ir::TypeKind::Array) {
        add_debug_type(type->element);
        debug_info_ += "A " + name + " " + name_of(type->element) + " " +
                       std::to_string(type->count) + std::string(1, '\0');
    } else if (type->kind == ir::TypeKind::Pointer) {
        add_debug_type(type->element);
        debug_info_ += "R " + name + " " + name_of(type->element) +
                       std::string(1, '\0');
    }
}

void Kr32Backend::store_fp(std::string& out, const ir::Function& function,
                           const FrameLayout& layout, const ir::Instruction& instruction,
                           std::string_view reg) const {
    std::string error;
    const auto slot = value_slot(function, layout, &instruction, error);
    if (!slot) {
        fail("KR32: " + error);
        return;
    }
    const auto width = instruction.type && instruction.type->bits == 32 ? "FSTORE.W" : "FSTORE.D";
    emit_store_opcode(out, width, machine::Operand::frame_offset(*slot),
                      register_from_name(reg));
}

namespace {

// Truncate a register to the low `bytes` of the value; `bytes` is 1, 2 or 4.
void normalize_low_bits(std::string& out, std::string_view reg, unsigned bytes) {
    const std::string r(reg);
    if (bytes == 1) {
        out += "        SHL " + r + ", " + r + ", #24\n";
        out += "        SHR " + r + ", " + r + ", #24\n";
    } else if (bytes == 2) {
        out += "        SHL " + r + ", " + r + ", #16\n";
        out += "        SHR " + r + ", " + r + ", #16\n";
    }
}

void sign_extend_low_bits(std::string& out, std::string_view reg, unsigned bytes) {
    const std::string r(reg);
    if (bytes == 1) {
        out += "        SHL " + r + ", " + r + ", #24\n";
        out += "        SAR " + r + ", " + r + ", #24\n";
    } else if (bytes == 2) {
        out += "        SHL " + r + ", " + r + ", #16\n";
        out += "        SAR " + r + ", " + r + ", #16\n";
    }
}

bool is_signed_subword(ir::TypePtr type, unsigned bytes) {
    return type != nullptr && type->kind == ir::TypeKind::Integer &&
           type->is_signed && type->bits == bytes * 8;
}

} // namespace

void Kr32Backend::emit_atomic_load(std::string& out, const ir::Function& function,
                                   const FrameLayout& layout,
                                   const ir::Instruction& instruction) const {
    load_value(out, function, layout, instruction.operands[0], "R0");
    emit_load_opcode(out, load_opcode(instruction.type), machine::Operand::physical(2),
                     machine::Operand::bare_address("R0"));
    store_value(out, function, layout, instruction, "R2");
}

void Kr32Backend::emit_atomic_store(std::string& out, const ir::Function& function,
                                    const FrameLayout& layout,
                                    const ir::Instruction& instruction) const {
    const auto value = instruction.operands[1];
    unsigned bytes = 4;
    std::string error;
    if (value != nullptr && value->type != nullptr) {
        bytes = static_cast<unsigned>(size_of(value->type, error));
    }
    if (bytes == 4) {
        load_value(out, function, layout, instruction.operands[1], "R1");
        load_value(out, function, layout, instruction.operands[0], "R0");
        emit_store_opcode(out, store_opcode(value->type),
                          machine::Operand::bare_address("R0"),
                          machine::Operand::physical(1));
        return;
    }
    const auto serial = atomic_label_counter_++;
    const std::string stem = ".L" + function.name + ".atomic." +
                             std::to_string(serial);
    const std::string loop = stem + ".loop";
    const std::string done = stem + ".done";
    load_value(out, function, layout, instruction.operands[1], "R1");
    load_value(out, function, layout, instruction.operands[0], "R0");
    normalize_low_bits(out, "R1", bytes);
    out += "        MOV R4, R0\n";
    out += "        AND R4, R4, #-4\n";
    out += "        AND R5, R0, #3\n";
    out += "        MOV R6, #3\n";
    out += "        SHL R5, R5, R6\n";
    out += "        SHL R1, R1, R5\n";
    out += loop + ":\n";
    out += "        LL R2, [R4]\n";
    out += "        MOV R3, #255\n";
    if (bytes == 2) {
        out += "        SHL R3, R3, #8\n";
        out += "        OR R3, R3, #255\n";
    }
    out += "        SHL R3, R3, R5\n";
    out += "        NOT R3, R3\n";
    out += "        AND R2, R2, R3\n";
    out += "        OR R2, R2, R1\n";
    out += "        SC [R4], R2\n";
    out += "        JZ " + done + "\n";
    out += "        JMP " + loop + "\n";
    out += done + ":\n";
}

void Kr32Backend::emit_atomic_rmw(std::string& out, const ir::Function& function,
                                  const FrameLayout& layout,
                                  const ir::Instruction& instruction) const {
    unsigned bytes = 4;
    std::string error;
    if (instruction.type != nullptr) {
        bytes = static_cast<unsigned>(size_of(instruction.type, error));
    }
    const auto serial = atomic_label_counter_++;
    const std::string stem = ".L" + function.name + ".atomic." +
                             std::to_string(serial);
    const std::string loop = stem + ".loop";
    const std::string done = stem + ".done";
    load_value(out, function, layout, instruction.operands[1], "R1");
    load_value(out, function, layout, instruction.operands[0], "R0");
    const auto compute = [&](std::string_view destination,
                             std::string_view old_value) {
        const std::string d(destination);
        const std::string o(old_value);
        switch (instruction.intrinsic) {
        case ir::Intrinsic::AtomicExchange:
            out += "        MOV " + d + ", R1\n";
            break;
        case ir::Intrinsic::AtomicFetchAdd:
            out += "        ADD " + d + ", " + o + ", R1\n";
            break;
        case ir::Intrinsic::AtomicFetchSub:
            out += "        SUB " + d + ", " + o + ", R1\n";
            break;
        case ir::Intrinsic::AtomicFetchAnd:
            out += "        AND " + d + ", " + o + ", R1\n";
            break;
        case ir::Intrinsic::AtomicFetchOr:
            out += "        OR " + d + ", " + o + ", R1\n";
            break;
        case ir::Intrinsic::AtomicFetchXor:
            out += "        XOR " + d + ", " + o + ", R1\n";
            break;
        default:
            break;
        }
    };
    if (bytes == 4) {
        out += loop + ":\n";
        out += "        LL R2, [R0]\n";
        compute("R3", "R2");
        out += "        SC [R0], R3\n";
        out += "        JZ " + done + "\n";
        out += "        JMP " + loop + "\n";
        out += done + ":\n";
        store_value(out, function, layout, instruction, "R2");
        return;
    }
    normalize_low_bits(out, "R1", bytes);
    out += "        MOV R4, R0\n";
    out += "        AND R4, R4, #-4\n";
    out += "        AND R5, R0, #3\n";
    out += "        MOV R6, #3\n";
    out += "        SHL R5, R5, R6\n";
    out += loop + ":\n";
    out += "        LL R2, [R4]\n";
    out += "        SHR R0, R2, R5\n";
    normalize_low_bits(out, "R0", bytes);
    compute("R6", "R0");
    normalize_low_bits(out, "R6", bytes);
    out += "        SHL R6, R6, R5\n";
    out += "        MOV R3, #255\n";
    if (bytes == 2) {
        out += "        SHL R3, R3, #8\n";
        out += "        OR R3, R3, #255\n";
    }
    out += "        SHL R3, R3, R5\n";
    out += "        NOT R3, R3\n";
    out += "        AND R2, R2, R3\n";
    out += "        OR R2, R2, R6\n";
    out += "        SC [R4], R2\n";
    out += "        JZ " + done + "\n";
    out += "        JMP " + loop + "\n";
    out += done + ":\n";
    if (is_signed_subword(instruction.type, bytes)) {
        sign_extend_low_bits(out, "R0", bytes);
    }
    store_value(out, function, layout, instruction, "R0");
}

void Kr32Backend::emit_atomic_compare_exchange(
    std::string& out, const ir::Function& function, const FrameLayout& layout,
    const ir::Instruction& instruction) const {
    const auto* element = instruction.operands[0]->type != nullptr
                              ? instruction.operands[0]->type->element
                              : nullptr;
    unsigned bytes = 4;
    std::string error;
    if (element != nullptr) {
        bytes = static_cast<unsigned>(size_of(element, error));
    }
    const auto serial = atomic_label_counter_++;
    const std::string stem = ".L" + function.name + ".atomic." +
                             std::to_string(serial);
    const std::string loop = stem + ".loop";
    const std::string fail = stem + ".fail";
    const std::string success = stem + ".success";
    const std::string done = stem + ".done";
    load_value(out, function, layout, instruction.operands[2], "R1");
    load_value(out, function, layout, instruction.operands[1], "R2");
    load_value(out, function, layout, instruction.operands[0], "R0");
    if (bytes == 4) {
        out += "        LOAD R4, [R2]\n";
        out += loop + ":\n";
        out += "        LL R3, [R0]\n";
        out += "        CMP R3, R4\n";
        out += "        JNZ " + fail + "\n";
        out += "        SC [R0], R1\n";
        out += "        JZ " + success + "\n";
        out += "        JMP " + loop + "\n";
        out += fail + ":\n";
        out += "        STORE [R2], R3\n";
        out += "        MOV R5, #0\n";
        out += "        JMP " + done + "\n";
        out += success + ":\n";
        out += "        MOV R5, #1\n";
        out += done + ":\n";
        store_value(out, function, layout, instruction, "R5");
        return;
    }
    normalize_low_bits(out, "R1", bytes);
    out += "        MOV R4, R0\n";
    out += "        AND R4, R4, #-4\n";
    out += "        AND R5, R0, #3\n";
    out += "        MOV R6, #3\n";
    out += "        SHL R5, R5, R6\n";
    out += loop + ":\n";
    out += "        LL R3, [R4]\n";
    out += "        SHR R0, R3, R5\n";
    normalize_low_bits(out, "R0", bytes);
    if (bytes == 1) {
        out += "        LOAD8U R6, [R2]\n";
    } else {
        out += "        LOAD16U R6, [R2]\n";
    }
    out += "        CMP R0, R6\n";
    out += "        JNZ " + fail + "\n";
    out += "        MOV R6, R1\n";
    normalize_low_bits(out, "R6", bytes);
    out += "        SHL R6, R6, R5\n";
    out += "        MOV R0, #255\n";
    if (bytes == 2) {
        out += "        SHL R0, R0, #8\n";
        out += "        OR R0, R0, #255\n";
    }
    out += "        SHL R0, R0, R5\n";
    out += "        NOT R0, R0\n";
    out += "        AND R3, R3, R0\n";
    out += "        OR R3, R3, R6\n";
    out += "        SC [R4], R3\n";
    out += "        JZ " + success + "\n";
    out += "        JMP " + loop + "\n";
    out += fail + ":\n";
    if (bytes == 1) {
        out += "        STORE8 [R2], R0\n";
    } else {
        out += "        STORE16 [R2], R0\n";
    }
    out += "        MOV R6, #0\n";
    out += "        JMP " + done + "\n";
    out += success + ":\n";
    out += "        MOV R6, #1\n";
    out += done + ":\n";
    store_value(out, function, layout, instruction, "R6");
}

void Kr32Backend::emit_load_linked(std::string& out, const ir::Function& function,
                                   const FrameLayout& layout,
                                   const ir::Instruction& instruction) const {
    load_value(out, function, layout, instruction.operands[0], "R0");
    out += "        LL R1, [R0]\n";
    store_value(out, function, layout, instruction, "R1");
}

void Kr32Backend::emit_store_conditional(std::string& out, const ir::Function& function,
                                         const FrameLayout& layout,
                                         const ir::Instruction& instruction) const {
    const auto serial = atomic_label_counter_++;
    const std::string done = ".L" + function.name + ".atomic." +
                             std::to_string(serial) + ".done";
    load_value(out, function, layout, instruction.operands[1], "R1");
    load_value(out, function, layout, instruction.operands[0], "R0");
    out += "        SC [R0], R1\n";
    out += "        MOV R2, #1\n";
    out += "        JZ " + done + "\n";
    out += "        MOV R2, #0\n";
    out += done + ":\n";
    store_value(out, function, layout, instruction, "R2");
}

void Kr32Backend::emit_syscall_intrinsic(std::string& out,
                                         const ir::Function& function,
                                         const FrameLayout& layout,
                                         const ir::Instruction& instruction) const {
    load_value(out, function, layout, instruction.operands[1], "R0");
    load_value(out, function, layout, instruction.operands[2], "R1");
    load_value(out, function, layout, instruction.operands[3], "R2");
    const auto* vector =
        dynamic_cast<const ir::ConstantInt*>(instruction.operands[0]);
    const auto number = vector == nullptr ? 0 : vector->value;
    out += "        SYSCALL #" + std::to_string(number) + "\n";
    store_value(out, function, layout, instruction, "R0");
}

void Kr32Backend::emit_intrinsic(std::string& out, const ir::Function& function,
                                 const FrameLayout& layout,
                                 const ir::Instruction& instruction) const {
    // Each intrinsic takes record pointers and leaves a tile in T0. The tile
    // file is caller-saved, an intrinsic is an expression temporary, and the
    // sources are read before the destination is written, so a fixed T0-T3
    // assignment is enough and no tile allocation is required.
    const auto trace_argument = [&](std::size_t index, std::string_view reg) {
        load_value(out, function, layout, instruction.operands[index], reg);
    };
    const auto load_tile = [&](std::size_t index, std::string_view tile,
                               std::string_view opcode) {
        trace_argument(index, "R0");
        out += "        " + std::string(opcode) + " " + std::string(tile) + ", [R0]\n";
    };
    const auto store_result = [&](std::string_view tile, std::string_view opcode) {
        const auto slot = layout.slots.find(&instruction);
        if (slot == layout.slots.end()) {
            fail("KR32: intrinsic result has no frame slot");
            return;
        }
        out += "        LEA R1, [R7 + " + std::to_string(slot->second) + "]\n";
        // Tile stores are destination first like the integer and float stores:
        // `MSTORE [addr], Td`.
        out += "        " + std::string(opcode) + " [R1], " + std::string(tile) + "\n";
    };

    switch (instruction.intrinsic) {
    case ir::Intrinsic::MatrixMultiply:
        load_tile(0, "T1", "MLOAD");
        load_tile(1, "T2", "MLOAD");
        out += "        MMUL T0, T1, T2\n";
        store_result("T0", "MSTORE");
        break;
    case ir::Intrinsic::MatrixMultiplyAdd:
        load_tile(2, "T0", "MLOAD");
        load_tile(0, "T1", "MLOAD");
        load_tile(1, "T2", "MLOAD");
        out += "        MMAC T0, T1, T2\n";
        store_result("T0", "MSTORE");
        break;
    case ir::Intrinsic::MatrixTranspose:
        load_tile(0, "T1", "MLOAD");
        out += "        MTRANS T0, T1\n";
        store_result("T0", "MSTORE");
        break;
    case ir::Intrinsic::MatrixVectorTransform:
        // MVEC leaves the product in column 0, so the result is transposed
        // back into the row-major vector the caller sees and stored as four
        // floats.
        load_tile(0, "T1", "MLOAD");
        load_tile(1, "T2", "VLOAD");
        out += "        MTRANS T3, T2\n";
        out += "        MVEC T0, T1, T3\n";
        out += "        MTRANS T3, T0\n";
        store_result("T3", "VSTORE");
        break;
    case ir::Intrinsic::VectorDot:
        load_tile(0, "T0", "MLOAD");
        load_tile(1, "T1", "VLOAD");
        out += "        VDOT F0, T0, T1\n";
        store_fp(out, function, layout, instruction, "F0");
        break;
    case ir::Intrinsic::TransformPush:
        load_tile(0, "T0", "MLOAD");
        out += "        MPUSH T0\n";
        break;
    case ir::Intrinsic::TransformPop:
        out += "        MPOP T0\n";
        trace_argument(0, "R1");
        out += "        MSTORE [R1], T0\n";
        break;
    case ir::Intrinsic::TransformDrop:
        out += "        MDROP\n";
        break;
    case ir::Intrinsic::LoadLinked:
        emit_load_linked(out, function, layout, instruction);
        break;
    case ir::Intrinsic::StoreConditional:
        emit_store_conditional(out, function, layout, instruction);
        break;
    case ir::Intrinsic::Fence:
        out += "        FENCE\n";
        break;
    case ir::Intrinsic::AtomicLoad:
        emit_atomic_load(out, function, layout, instruction);
        break;
    case ir::Intrinsic::AtomicStore:
        emit_atomic_store(out, function, layout, instruction);
        break;
    case ir::Intrinsic::AtomicExchange:
    case ir::Intrinsic::AtomicFetchAdd:
    case ir::Intrinsic::AtomicFetchSub:
    case ir::Intrinsic::AtomicFetchAnd:
    case ir::Intrinsic::AtomicFetchOr:
    case ir::Intrinsic::AtomicFetchXor:
        emit_atomic_rmw(out, function, layout, instruction);
        break;
    case ir::Intrinsic::AtomicCompareExchange:
        emit_atomic_compare_exchange(out, function, layout, instruction);
        break;
    case ir::Intrinsic::AtomicLock:
        load_value(out, function, layout, instruction.operands[0], "R0");
        out += "        CALL __krc_atomic_lock\n";
        break;
    case ir::Intrinsic::AtomicUnlock:
        load_value(out, function, layout, instruction.operands[0], "R0");
        out += "        CALL __krc_atomic_unlock\n";
        break;
    case ir::Intrinsic::Syscall:
        emit_syscall_intrinsic(out, function, layout, instruction);
        break;
    case ir::Intrinsic::None:
        fail("KR32: unnamed intrinsic cannot be emitted");
        break;
    }
}

std::uint32_t Kr32Backend::frame_bytes(const ir::Function& function) const {
    // The same order `emit` uses: the allocation decides which values need a slot,
    // so reporting the layout without it would report a frame the compiler does not
    // emit.
    compute_allocation(function);
    return layout_function(function).frame_size;
}

void Kr32Backend::fail(std::string message) const {
    if (emit_error_.empty()) {
        emit_error_ = std::move(message);
    }
}

std::optional<std::string> Kr32Backend::emit(std::string& error) const {
    std::string out = "; KR32 assembly generated by krc\n";
    emit_error_.clear();
    debug_info_.clear();
    debug_sources_.clear();
    debug_types_.clear();
    next_debug_source_ = 0;
    wide_label_counter_ = 0;
    atomic_label_counter_ = 0;

    // KR32 has eight floating-point argument registers, F0-F7. A ninth fixed FP
    // parameter would be loaded into callee-saved F8 (and the prologue would
    // ignore it), so reject the definition and every call site before emitting
    // anything: a diagnostic is better than a silent miscompile and clobber.
    const auto fixed_fp_parameters = [](ir::TypePtr type) -> std::size_t {
        if (!type || type->kind != ir::TypeKind::Function) {
            return 0;
        }
        std::size_t count = 0;
        for (const auto& parameter : type->parameters) {
            if (parameter && ir::is_float(parameter)) {
                ++count;
            }
        }
        return count;
    };
    for (const auto& function : module_.functions()) {
        if (!function || function->declaration) {
            continue;
        }
        const auto parameters = fixed_fp_parameters(function->type);
        if (parameters > 8) {
            error = "function '" + function->name + "' has " +
                    std::to_string(parameters) +
                    " fixed floating-point parameters; KR32 passes at most eight in F0-F7";
            return std::nullopt;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction ||
                    (instruction->opcode != ir::Opcode::Call &&
                     instruction->opcode != ir::Opcode::Invoke) ||
                    instruction->operands.empty()) {
                    continue;
                }
                const auto* callee = instruction->operands[0];
                if (!callee || !callee->type) {
                    continue;
                }
                ir::TypePtr callee_type = callee->type;
                if (callee_type->kind == ir::TypeKind::Pointer) {
                    callee_type = callee_type->element;
                }
                const auto arguments = fixed_fp_parameters(callee_type);
                if (arguments <= 8) {
                    continue;
                }
                error = callee->kind == ir::ValueKind::Function
                            ? "call to '" + callee->name + "' passes " +
                                  std::to_string(arguments) +
                                  " fixed floating-point arguments; KR32 passes at most eight in F0-F7"
                            : "indirect call passes " +
                                  std::to_string(arguments) +
                                  " fixed floating-point arguments; KR32 passes at most eight in F0-F7";
                return std::nullopt;
            }
        }
    }

    for (const auto& helper : wide_division_helpers()) {
        out += "        .extern " + helper + "\n";
    }
    // Emitted only by a landing pad's resume, but declared unconditionally:
    // an unused .extern is harmless and keeps the call site simple.
    out += "        .extern _Unwind_Resume\n";
    // The runtime lock helpers for wide atomics; unused declarations are harmless.
    out += "        .extern __krc_atomic_lock\n";
    out += "        .extern __krc_atomic_unlock\n";

    for (const auto& global : module_.globals()) {
        if (global->external) {
            out += "        .extern " + global->name + "\n";
            continue;
        }
        // The IR global carries the alignment IRGen gave the declaration (its
        // natural type alignment, raised by `alignas`); a synthesized global may
        // have none, so the type's own alignment stands in, capped at the widest
        // alignment a scalar can use. A fixed four aligned a `double` to four and
        // put it at an address four past the section base.
        const auto natural =
            std::min<std::uint64_t>(global->element_type ? align_of(global->element_type) : 1, 8);
        const auto alignment = std::max<std::uint64_t>(
            static_cast<std::uint64_t>(global->alignment), natural);
        const char* section_directive = ".data";
        if (global->section == ir::GlobalSection::InitArray) {
            section_directive = ".init_array";
        } else if (global->section == ir::GlobalSection::FiniArray) {
            section_directive = ".fini_array";
        }
        out += "        ";
        out += section_directive;
        out += "\n";
        out += "        .align " + std::to_string(alignment) + "\n";
        out += global->name + ":\n";
        if (global->name.empty() || global->name.front() != '.') {
            if (global->weak) {
                out += "        .weak " + global->name + "\n";
            } else if (!global->internal) {
                out += "        .global " + global->name + "\n";
            }
        }
        if (global->initializer &&
            global->initializer->kind == ir::ValueKind::ConstantDataArray) {
            const auto* data = static_cast<const ir::ConstantDataArray*>(global->initializer);
            out += "        .byte " + escape_string(data->bytes) + "\n";
        } else if (global->initializer &&
                   global->initializer->kind == ir::ValueKind::ConstantAddressArray) {
            const auto* addresses =
                static_cast<const ir::ConstantAddressArray*>(global->initializer);
            for (const auto* element : addresses->elements) {
                if (element && (element->kind == ir::ValueKind::Function ||
                                element->kind == ir::ValueKind::Global)) {
                    out += "        .word " + element->name + "\n";
                } else {
                    out += "        .word 0\n";
                }
            }
        } else if (global->initializer &&
                   global->initializer->kind == ir::ValueKind::ConstantInt) {
            const auto constant = static_cast<std::uint64_t>(
                static_cast<const ir::ConstantInt*>(global->initializer)->value);
            // An initialized narrow scalar is exactly its own bytes: emitting a
            // word for an i8/i16 global made the linker advance four bytes and
            // wasted/padded the object instead of honouring the declared size
            // and the `.align` that follows.
            const auto size = size_of(global->element_type, error);
            if (!error.empty()) {
                return std::nullopt;
            }
            std::uint32_t offset = 0;
            for (; offset + 4 <= size; offset += 4) {
                out += "        .word " +
                       std::to_string(static_cast<std::int32_t>(
                           (constant >> (offset * 8)) & 0xFFFFFFFFu)) +
                       "\n";
            }
            for (; offset < size; ++offset) {
                out += "        .byte " +
                       std::to_string(static_cast<unsigned>(
                           (constant >> (offset * 8)) & 0xFF)) +
                       "\n";
            }
        } else {
            const auto size = size_of(global->element_type, error);
            if (!error.empty()) {
                return std::nullopt;
            }
            out += "        .zero " + std::to_string(size) + "\n";
        }
    }

    for (const auto& function : module_.functions()) {
        if (function->declaration) {
            out += "        .extern " + function->name + "\n";
        }
    }
    // Each definition emits its own `.text.<function>` section, so section GC
    // can drop a function inside the translation unit. The assembly starts in
    // `.data` (or the base `.text` when there are no globals); `emit_function`
    // selects its section before its first label.
    //
    // The front end can leave several definitions under one name in a module
    // (repeated weak template instantiations such as std::atomic's helpers and
    // kr32::thread::yield). Emitting all of them produced duplicate labels and
    // duplicate `.text.<function>` bodies, which the M-28 duplicate check
    // correctly rejects. Before that check the KRO symbol table took the first
    // definition's offset, so every call resolved to the first body; emitting
    // only the first definition keeps exactly that behaviour and makes the
    // emitted labels unambiguous. (The duplicate definitions are a front-end
    // issue: a name should identify one function.)
    std::unordered_set<std::string> emitted_definitions;
    for (const auto& function : module_.functions()) {
        if (function->declaration) {
            continue;
        }
        if (!emitted_definitions.insert(function->name).second) {
            continue;
        }
        // The allocation comes first: a value that lives in a register needs no
        // frame slot, and assigning one anyway is the cheapest frame bytes there
        // are to give back. `emit_function` computes it again, which is harmless
        // because the pass is deterministic and clears its map first.
        compute_allocation(*function);
        const auto layout = layout_function(*function);
        emit_function(out, *function, layout);
        if (!emit_error_.empty()) {
            error = emit_error_;
            return std::nullopt;
        }
    }
    for (const auto& global : module_.globals()) {
        if (global->external ||
            global->section != ir::GlobalSection::Default) {
            continue;
        }
        add_debug_type(global->element_type);
        std::string size_error;
        const auto size = size_of(global->element_type, size_error);
        if (!size_error.empty()) {
            continue;
        }
        debug_info_ += "G " + global->name + " " + global->name + " " +
                       [&] {
                           auto global_type = type_to_string(global->element_type);
                           global_type.erase(std::remove(global_type.begin(), global_type.end(),
                                                         '%'),
                                             global_type.end());
                           std::replace(global_type.begin(), global_type.end(), ' ', '_');
                           return global_type;
                       }() + " " + std::to_string(size) + std::string(1, '\0');
    }
    // Identity removal is lowering, so it runs at every level; the `-O1` text
    // pass runs on top of it.
    auto text = peephole(out);
    if (optimizes(level_)) {
        const int passes = is_aggressive(level_) ? 2 : 1;
        for (int pass = 0; pass < passes; ++pass) {
            const auto before = text;
            text = forward_store_loads(text);
            text = remove_dead_moves(text);
            text = fold_address_arithmetic(text);
            text = reuse_constant_registers(text);
            text = coalesce_store_addresses(text);
            text = combine_move_arithmetic(text);
            text = coalesce_load_moves(text);
            text = coalesce_argument_producers(text);
            text = coalesce_store_sources(text);
            text = propagate_copies(text);
            text = remove_redundant_jumps(text);
            text = remove_dead_moves_across_blocks(text);
            // Last: the passes above can make a frame-address LEA and its constant
            // advance adjacent by removing what sat between them, so the fold looks
            // at the settled text rather than at the emitter's line order.
            text = fold_lea_add(text);
            if (pass > 0 && text.size() >= before.size()) {
                text = before;
            }
        }
    }
    if (runs_size_peepholes(level_)) {
        // `-O2` and `-Os`: the emitter copies every computed value out of its
        // scratch register into an argument or return register. The copy is a
        // word per value the optimiser does not need, so it is folded into the
        // producer's destination. Measurement over the corpus and the fixture
        // sweep shows the rewrite only removes bytes at both levels
        // (docs/optimize.md §14.2), so `-O1`, which keeps its historical text,
        // does not run it.
        text = coalesce_producer_moves(text);
    }
    return text;
}

const machine::Function* Kr32Backend::machine_function(std::string_view symbol) const {
    const auto found = machine_functions_.find(std::string(symbol));
    return found == machine_functions_.end() ? nullptr : &found->second;
}

void Kr32Backend::emit_move(std::string& out, const machine::Operand& destination,
                            const machine::Operand& source) const {
    machine::Instruction move;
    move.opcode = machine::Opcode::Mov;
    move.operands = {destination, source};
    emit_machine(out, move);
}

void Kr32Backend::emit_symbol_address(std::string& out,
                                      const machine::Operand& destination,
                                      const std::string& symbol) const {
    // `LEA R0, [memcpy]`: the address of a symbol, which the printer writes as a
    // bracketed name with no displacement.
    auto address = machine::Operand::address(symbol, 0);
    address.displacement = false;
    machine::Instruction lea;
    lea.opcode = machine::Opcode::Lea;
    lea.operands = {destination, address};
    emit_machine(out, lea);
}

void Kr32Backend::emit_compare(std::string& out, const machine::Operand& left,
                               const machine::Operand& right) const {
    machine::Instruction compare;
    compare.opcode = machine::Opcode::Cmp;
    compare.operands = {left, right};
    emit_machine(out, compare);
}

void Kr32Backend::emit_jump(std::string& out, machine::Opcode opcode,
                            const std::string& label) const {
    machine::Instruction jump;
    jump.opcode = opcode;
    jump.operands = {machine::Operand::named(label)};
    emit_machine(out, jump);
}

void Kr32Backend::emit_conditional_branch(std::string& out, std::string_view taken,
                                          std::string_view inverted,
                                          const std::string& true_label,
                                          const std::string& false_label,
                                          bool true_falls_through,
                                          bool false_falls_through) const {
    const auto jump = [&](std::string_view mnemonic, const std::string& label) {
        if (const auto opcode = machine::mnemonic_to_opcode(mnemonic)) {
            emit_jump(out, *opcode, label);
            return;
        }
        // A mnemonic the machine form does not name must still produce the branch
        // the emitter chose, not a substitute; the coverage test reports the gap.
        out += "        " + std::string(mnemonic) + " " + label + "\n";
    };
    // The inverse must be an instruction the machine form can name: the recording is
    // the output, so the selection must not introduce text the representation cannot
    // express. Every KR32 condition has an inverse the form names (including the
    // unsigned JCS/JHI/JLS), so the guard only keeps a future mnemonic from printing
    // an unrecorded instruction: where it cannot name the inverse, the layout keeps
    // the two-instruction form and the text is what it was before the selection.
    const bool inverted_is_expressible =
        machine::mnemonic_to_opcode(inverted).has_value();
    // The false side is tested first because when both successors are the next
    // block they are the same block: branching to it is correct either way.
    if (false_falls_through) {
        jump(taken, true_label);
        return;
    }
    if (true_falls_through && inverted_is_expressible) {
        jump(inverted, false_label);
        return;
    }
    jump(taken, true_label);
    emit_jump(out, machine::Opcode::Jump, false_label);
}

void Kr32Backend::emit_binary(std::string& out, machine::Opcode opcode,
                              const machine::Operand& destination,
                              const machine::Operand& left,
                              const machine::Operand& right) const {
    machine::Instruction binary;
    binary.opcode = opcode;
    binary.operands = {destination, left, right};
    emit_machine(out, binary);
}

void Kr32Backend::emit_store(std::string& out, const machine::Operand& address,
                             const machine::Operand& source) const {
    machine::Instruction store;
    store.opcode = machine::Opcode::Store;
    // The machine form carries the operands in printed order: destination first.
    store.operands = {address, source};
    emit_machine(out, store);
}

void Kr32Backend::emit_store_opcode(std::string& out, std::string_view mnemonic,
                                    const machine::Operand& address,
                                    const machine::Operand& source) const {
    const auto opcode = machine::mnemonic_to_opcode(mnemonic);
    if (!opcode) {
        // An unknown mnemonic must produce the right text, not a substitute: printing
        // `STORE` where the emitter chose `STORE8` would be a silent miscompile, and
        // the coverage test catches the resulting gap. The fallback still prints the
        // destination first, so the text form is the same one every other store uses.
        out += "        " + std::string(mnemonic) + " " + machine::print_operand(address) +
               ", " + machine::print_operand(source) + "\n";
        return;
    }
    machine::Instruction store;
    store.opcode = *opcode;
    store.operands = {address, source};
    emit_machine(out, store);
}

void Kr32Backend::emit_load_opcode(std::string& out, std::string_view mnemonic,
                                   const machine::Operand& destination,
                                   const machine::Operand& address) const {
    const auto opcode = machine::mnemonic_to_opcode(mnemonic);
    if (!opcode) {
        out += "        " + std::string(mnemonic) + " " +
               machine::print_operand(destination) + ", " + machine::print_operand(address) +
               "\n";
        return;
    }
    machine::Instruction load;
    load.opcode = *opcode;
    load.operands = {destination, address};
    emit_machine(out, load);
}

// Both frame slots and register-relative addresses are FrameOffset operands, so
// the byte offset is added to the operand's displacement. Copying full words is
// safe only while a whole word fits in the object; the tail is moved in 16- and
// 8-bit pieces so a 9-, 10- or 11-byte aggregate never over-reads its source or
// over-writes the object after its destination.
void Kr32Backend::emit_aggregate_copy(std::string& out,
                                      machine::Operand destination,
                                      machine::Operand source,
                                      std::uint64_t size) const {
    const auto at = [](machine::Operand operand, std::uint64_t offset) {
        operand.value += static_cast<std::int64_t>(offset);
        return operand;
    };
    std::uint64_t offset = 0;
    for (; offset + 4 <= size; offset += 4) {
        emit_load_opcode(out, "LOAD", machine::Operand::physical(0),
                         at(source, offset));
        emit_store(out, at(destination, offset), machine::Operand::physical(0));
    }
    if (size - offset >= 2) {
        emit_load_opcode(out, "LOAD16U", machine::Operand::physical(0),
                         at(source, offset));
        emit_store_opcode(out, "STORE16", at(destination, offset),
                          machine::Operand::physical(0));
        offset += 2;
    }
    if (offset < size) {
        emit_load_opcode(out, "LOAD8U", machine::Operand::physical(0),
                         at(source, offset));
        emit_store_opcode(out, "STORE8", at(destination, offset),
                          machine::Operand::physical(0));
    }
}

// A register-class aggregate travels in consecutive argument or return registers.
// A whole word per register is safe only while a whole word remains; the tail is
// loaded or stored in 16- and 8-bit pieces. A 3-byte tail needs its third byte at
// bits 16-23, which composes through one scratch register.
void Kr32Backend::emit_aggregate_register_load(std::string& out,
                                               std::uint32_t slot,
                                               std::size_t first_register,
                                               std::uint64_t size,
                                               unsigned scratch_register) const {
    std::uint64_t offset = 0;
    std::size_t index = 0;
    while (offset < size) {
        const auto target = machine::Operand::physical(
            static_cast<int>(first_register + index));
        const auto remaining = size - offset;
        if (remaining >= 4) {
            emit_load_opcode(out, "LOAD", target,
                             machine::Operand::frame_offset(slot + offset));
            offset += 4;
        } else if (remaining >= 2) {
            emit_load_opcode(out, "LOAD16U", target,
                             machine::Operand::frame_offset(slot + offset));
            offset += 2;
            if (offset < size) {
                const auto scratch = machine::Operand::physical(
                    static_cast<int>(scratch_register));
                emit_load_opcode(out, "LOAD8U", scratch,
                                 machine::Operand::frame_offset(slot + offset));
                emit_binary(out, machine::Opcode::Shl, scratch, scratch,
                            machine::Operand::immediate(16));
                emit_binary(out, machine::Opcode::Or, target, target, scratch);
                offset += 1;
            }
        } else {
            emit_load_opcode(out, "LOAD8U", target,
                             machine::Operand::frame_offset(slot + offset));
            offset += 1;
        }
        ++index;
    }
}

void Kr32Backend::emit_aggregate_register_store(std::string& out,
                                                std::uint32_t slot,
                                                std::size_t first_register,
                                                std::uint64_t size,
                                                unsigned scratch_register) const {
    std::uint64_t offset = 0;
    std::size_t index = 0;
    while (offset < size) {
        const auto source = machine::Operand::physical(
            static_cast<int>(first_register + index));
        const auto remaining = size - offset;
        if (remaining >= 4) {
            emit_store_opcode(out, "STORE",
                              machine::Operand::frame_offset(slot + offset), source);
            offset += 4;
        } else if (remaining >= 2) {
            emit_store_opcode(out, "STORE16",
                              machine::Operand::frame_offset(slot + offset), source);
            offset += 2;
            if (offset < size) {
                const auto scratch = machine::Operand::physical(
                    static_cast<int>(scratch_register));
                emit_move(out, scratch, source);
                emit_binary(out, machine::Opcode::Shr, scratch, scratch,
                            machine::Operand::immediate(16));
                emit_store_opcode(out, "STORE8",
                                  machine::Operand::frame_offset(slot + offset),
                                  scratch);
                offset += 1;
            }
        } else {
            emit_store_opcode(out, "STORE8",
                              machine::Operand::frame_offset(slot + offset), source);
            offset += 1;
        }
        ++index;
    }
}

void Kr32Backend::emit_call(std::string& out, const std::string& symbol) const {
    machine::Instruction call;
    call.opcode = machine::Opcode::Call;
    call.operands = {machine::Operand::named(symbol)};
    emit_machine(out, call);
}

void Kr32Backend::emit_lea(std::string& out, const machine::Operand& destination,
                           const machine::Operand& address) const {
    machine::Instruction lea;
    lea.opcode = machine::Opcode::Lea;
    lea.operands = {destination, address};
    emit_machine(out, lea);
}

void Kr32Backend::emit_convert(std::string& out, machine::Opcode opcode,
                               const machine::Operand& destination,
                               const machine::Operand& source) const {
    machine::Instruction convert;
    convert.opcode = opcode;
    convert.operands = {destination, source};
    emit_machine(out, convert);
}

void Kr32Backend::emit_zero_float(std::string& out, const FrameLayout& layout,
                                  std::string_view reg, bool single) const {
    emit_move(out, machine::Operand::physical(0), machine::Operand::immediate(0));
    emit_move(out, machine::Operand::physical(1), machine::Operand::immediate(0));
    emit_store(out, machine::Operand::frame_offset(layout.float_temp),
               machine::Operand::physical(0));
    emit_store(out, machine::Operand::frame_offset(layout.float_temp + 4),
               machine::Operand::physical(1));
    emit_load_opcode(out, single ? "FLOAD.W" : "FLOAD.D", register_from_name(reg),
                     machine::Operand::frame_offset(layout.float_temp));
}

int Kr32Backend::vreg_for(const ir::Value* value) const {
    if (value == nullptr) {
        return -1;
    }
    const auto found = virtual_registers_.find(value);
    if (found != virtual_registers_.end()) {
        return found->second;
    }
    const auto number = next_virtual_register_++;
    virtual_registers_.emplace(value, number);
    return number;
}

void Kr32Backend::annotate_destination(const ir::Value* value) const {
    if (recording_ == nullptr || recording_->blocks.empty() ||
        recording_->blocks.back().instructions.empty()) {
        return;
    }
    const auto number = vreg_for(value);
    if (number >= 0) {
        recording_->blocks.back().instructions.back().virtual_destination = number;
    }
}

void Kr32Backend::annotate_source(const ir::Value* value) const {
    if (recording_ == nullptr || recording_->blocks.empty() ||
        recording_->blocks.back().instructions.empty()) {
        return;
    }
    const auto number = vreg_for(value);
    if (number >= 0) {
        recording_->blocks.back().instructions.back().virtual_sources.push_back(number);
    }
}

void Kr32Backend::emit_machine(std::string& out,
                               const machine::Instruction& instruction) const {
    out += machine::print_instruction(instruction);
    if (recording_ != nullptr) {
        if (recording_->blocks.empty()) {
            recording_->blocks.emplace_back();
        }
        recording_->blocks.back().instructions.push_back(instruction);
    }
}

void Kr32Backend::add_debug_line(const std::string& label,
                                 const ir::DebugLocation& location) const {
    auto source = debug_sources_.find(location.file);
    if (source == debug_sources_.end()) {
        const auto id = next_debug_source_++;
        source = debug_sources_.emplace(location.file, id).first;
        debug_info_ += "S " + std::to_string(id) + " " + location.file +
                       std::string(1, '\0');
    }
    debug_info_ += "L " + label + " " + std::to_string(source->second) + " " +
                   std::to_string(location.line) + " " +
                   std::to_string(location.column) +
                   (location.breakable ? " 1" : " 0") + std::string(1, '\0');
}

void Kr32Backend::emit_function(std::string& out, const ir::Function& function,
                                const FrameLayout& layout) const {
    compute_allocation(function);
    if (function.linkage == ir::Linkage::External) {
        out += "        .global " + function.name + "\n";
    } else if (function.linkage == ir::Linkage::Weak) {
        out += "        .weak " + function.name + "\n";
    }
    // The function and its `.L` labels belong to their own text section so GC
    // can collect the function without the rest of the unit. `.cpp_except`
    // records for the function follow the body; the linker prunes them with the
    // section.
    out += "        .text." + function.name + "\n";
    out += function.name + ":\n";
    // The entry label sits before the prologue, so a breakpoint on the
    // definition's line stops before the frame is created. The symbol and this
    // label share an address (ADR 0061).
    const std::string begin_label = ".L" + function.name + ".begin";
    out += begin_label + ":\n";
    if (function.definition.valid()) {
        add_debug_line(begin_label, function.definition);
    }
    // The first converted emit site. The machine instructions are built and printed by
    // one call each, so the text and the recorded form cannot drift; the prologue is
    // converted first because every function has one and it is short enough to check
    // by eye as well as by diff.
    auto& recording = machine_functions_[function.name];
    recording.symbol = function.name;
    recording.blocks.clear();
    recording.blocks.emplace_back();
    recording_ = &recording;
    virtual_registers_.clear();
    next_virtual_register_ = 0;

    machine::Instruction push;
    push.opcode = machine::Opcode::Push;
    push.operands = {machine::Operand::physical(7)};
    emit_machine(out, push);

    machine::Instruction adjust;
    adjust.opcode = machine::Opcode::AdjustStack;
    adjust.operands = {machine::Operand::immediate(-static_cast<std::int64_t>(layout.frame_size))};
    emit_machine(out, adjust);

    machine::Instruction frame_base;
    frame_base.opcode = machine::Opcode::Lea;
    // `[SP]` with no displacement: the emitter writes the frame base that way, and
    // `[SP + 0]` is different text, which this record makes explicit rather than
    // discovering it in a diff.
    auto stack_address = machine::Operand::address("SP", 0);
    stack_address.displacement = false;
    frame_base.operands = {machine::Operand::physical(7), stack_address};
    emit_machine(out, frame_base);
    if (layout.has_return_pointer) {
        out += "        STORE [R7 + " + std::to_string(layout.return_pointer) + "], R4\n";
    }
    for (std::size_t index = 0; index < callee_saved_.size() && index < 3; ++index) {
        machine::Instruction save;
        save.opcode = machine::Opcode::Store;
        save.operands = {machine::Operand::frame_offset(
                             layout.callee_saved_offsets[index]),
                         machine::Operand::physical(callee_saved_[index])};
        emit_machine(out, save);
    }

    std::size_t debug_label_counter = 0;
    std::size_t integer_parameter = 0;
    std::size_t fp_parameter = 0;
    for (std::size_t index = 0; index < function.parameters.size(); ++index) {
        const auto* parameter = function.parameters[index].get();
        const auto slot = layout.slots.find(parameter);
        if (slot == layout.slots.end()) {
            continue;
        }
        if (ir::is_float(parameter->type)) {
            if (fp_parameter < 8) {
                const auto width = parameter->type->bits == 32 ? "FSTORE.W" : "FSTORE.D";
                emit_store_opcode(out, width, machine::Operand::frame_offset(slot->second),
                                  machine::Operand::float_register(
                                      static_cast<int>(fp_parameter)));
            }
            fp_parameter++;
        } else if (parameter->type &&
                   parameter->type->kind == ir::TypeKind::Struct) {
            std::string size_error;
            const auto size = size_of(parameter->type, size_error);
            const auto words = (size + 3) / 4;
            if (!size_error.empty()) {
                fail("KR32: cannot lay out aggregate parameter '" + parameter->name +
                     "' of function '" + function.name + "': " + size_error);
                return;
            }
            if (integer_parameter + words > 4) {
                // ADR 0014 leaves a register-class aggregate that does not fit
                // the remaining integer argument registers unsupported and
                // defers stack passing. Refuse it instead of storing nothing
                // and letting the callee read a garbage parameter.
                fail("KR32: aggregate parameter '" + parameter->name +
                     "' of function '" + function.name + "' needs " +
                     std::to_string(words) + " integer argument word(s) but only " +
                     std::to_string(4 - integer_parameter) +
                     " remain; straddling register-class aggregates are unsupported "
                     "(ADR 0014)");
                return;
            }
            emit_aggregate_register_store(out, slot->second, integer_parameter, size,
                                          4);
            integer_parameter += words;
        } else if (is_wide(parameter->type)) {
            for (std::uint64_t word = 0; word < 2; ++word) {
                const auto target = std::to_string(slot->second + word * 4);
                if (integer_parameter < 4) {
                    out += "        STORE [R7 + " + target + "], " +
                           register_name(integer_parameter) + "\n";
                } else {
                    out += "        LOAD R0, [R7 + " +
                           std::to_string(layout.frame_size + 8 +
                                          (integer_parameter - 4) * 4) +
                           "]\n";
                    out += "        STORE [R7 + " + target + "], R0\n";
                }
                integer_parameter++;
            }
        } else if (integer_parameter < 4) {
            // A register parameter arrives in its ABI register and is stored to its
            // slot: the last site in the prologue, and the one that takes a simple
            // function's coverage to the whole of its text.
            machine::Instruction store;
            store.opcode = machine::Opcode::Store;
            store.operands = {machine::Operand::frame_offset(slot->second),
                              register_from_name(register_name(integer_parameter))};
            emit_machine(out, store);
            integer_parameter++;
        } else {
            machine::Instruction load;
            load.opcode = machine::Opcode::Load;
            load.operands = {machine::Operand::physical(0),
                             machine::Operand::frame_offset(
                                 layout.frame_size + 8 + (integer_parameter - 4) * 4)};
            emit_machine(out, load);
            machine::Instruction store;
            store.opcode = machine::Opcode::Store;
            store.operands = {machine::Operand::frame_offset(slot->second),
                              machine::Operand::physical(0)};
            emit_machine(out, store);
            integer_parameter++;
        }
    }
    if (!emit_error_.empty()) {
        return;
    }

    eh_regions_.clear();
    // A comparison whose only use is the conditional branch that tests it does
    // not need a boolean in a frame slot: the branch can consume the comparison
    // directly. That holds only while the comparison has exactly one use, so the
    // uses are counted for the whole function first.
    folded_conditions_.clear();
    {
        std::unordered_map<const ir::Value*, std::size_t> uses;
        for (const auto& block : function.blocks) {
            for (const auto& instruction : block->instructions) {
                for (const auto* operand : instruction->operands) {
                    if (operand) {
                        ++uses[operand];
                    }
                }
            }
        }
        for (const auto& block : function.blocks) {
            for (const auto& instruction : block->instructions) {
                if (instruction->opcode != ir::Opcode::CondBr ||
                    instruction->operands.empty()) {
                    continue;
                }
                const auto* condition =
                    dynamic_cast<const ir::Instruction*>(instruction->operands[0]);
                if (!condition || condition->opcode != ir::Opcode::ICmp ||
                    condition->operands.empty()) {
                    continue;
                }
                // A 64-bit comparison lowers into a sequence whose flags are not
                // the ones a conditional branch tests.
                if (is_wide(condition->operands[0]->type)) {
                    continue;
                }
                if (uses[condition] != 1) {
                    continue;
                }
                folded_conditions_.insert(condition);
            }
        }
    }
    // A pointer-to-pointer bitcast used only as a GEP base is a no-op: resolve
    // the GEP through it and skip the cast. The cast's operand is already live
    // at the cast site, and the GEP follows immediately in the same block.
    elided_casts_.clear();
    if (optimizes(level_)) {
        std::unordered_map<const ir::Value*, std::size_t> uses;
        std::unordered_map<const ir::Instruction*, const ir::Instruction*> previous;
        for (const auto& block : function.blocks) {
            const ir::Instruction* prior = nullptr;
            for (const auto& instruction : block->instructions) {
                if (prior != nullptr) {
                    previous.emplace(instruction.get(), prior);
                }
                prior = instruction.get();
                for (const auto* operand : instruction->operands) {
                    if (operand) {
                        ++uses[operand];
                    }
                }
            }
            prior = nullptr;
        }
        for (const auto& block : function.blocks) {
            for (const auto& instruction : block->instructions) {
                if (!instruction || instruction->opcode != ir::Opcode::GetElementPtr ||
                    instruction->operands.empty()) {
                    continue;
                }
                const ir::Value* base = instruction->operands[0];
                const ir::Instruction* expected_next = instruction.get();
                while (const auto* cast =
                           dynamic_cast<const ir::Instruction*>(base)) {
                    if (cast->opcode != ir::Opcode::BitCast ||
                        previous[expected_next] != cast ||
                        cast->operands.size() != 1 ||
                        cast->operands[0] == nullptr ||
                        cast->operands[0]->type == nullptr || cast->type == nullptr ||
                        uses[cast] != 1 ||
                        cast->operands[0]->type->kind != ir::TypeKind::Pointer ||
                        cast->type->kind != ir::TypeKind::Pointer) {
                        break;
                    }
                    elided_casts_.insert(cast);
                    expected_next = cast;
                    base = cast->operands[0];
                }
            }
        }
    }
    // A boolean-materialisation diamond whose every edge can be decided at its own
    // predecessor does not need the value in a frame slot: see
    // `plan_boolean_diamonds`. Runs after the direct-reader fold so a comparison the
    // branch reads itself was already claimed by it.
    plan_boolean_diamonds(function);
    // The order the blocks print in. `plan_block_layout` keeps one successor of a
    // conditional branch next where the trace can, so that branch falls through
    // instead of jumping over the other edge; the emitter only ever uses the order
    // through `following_block`, so any order is correct.
    plan_block_layout(function);
    for (std::size_t position = 0; position < block_layout_.size(); ++position) {
        const auto* block = block_layout_[position];
        // The blocks print in this order with nothing between them, so the next
        // printed one is where a branch-less terminator falls into.
        const ir::BasicBlock* following_block =
            position + 1 < block_layout_.size() ? block_layout_[position + 1] : nullptr;
        out += block_label(function, *block) + ":\n";
        for (const auto& instruction : block->instructions) {
            if (folded_conditions_.count(instruction.get()) != 0) {
                continue;
            }
            // The comparison, the 0/1 store or the alloca a threaded diamond
            // consumed: the plan decided the edge in the branch itself.
            if (dropped_instructions_.count(instruction.get()) != 0) {
                continue;
            }
            // The `-O1` parameter home: the alloca owns no storage and the copy
            // store writes the value the prologue already wrote to the same
            // address, so neither instruction has code of its own.
            if (layout.coalesced_allocas.count(instruction.get()) != 0 ||
                layout.coalesced_stores.count(instruction.get()) != 0) {
                continue;
            }
            // A GEP or identity pointer cast whose only use is a folded
            // base+displacement access emits no code of its own: the access names
            // the base register (or frame object) directly.
            if (folded_address_instructions_.count(instruction.get()) != 0) {
                continue;
            }
            // A read this loop keeps in its pinned register has no code of its
            // own: every use reads the register, so the frame load disappears.
            if (loop_local_ && loop_local_->loads.count(instruction.get()) != 0) {
                continue;
            }
            // A phi's value is written on the edge into its block, not here.
            if (instruction->opcode == ir::Opcode::Phi) {
                continue;
            }
            if (ir::is_terminator(instruction->opcode)) {
                emit_phi_copies(out, function, layout, *block, *instruction);
                if (!emit_error_.empty()) {
                    return;
                }
            }
            if (instruction->debug.valid()) {
                const auto label = ".Ldbg." + function.name + "." +
                                   std::to_string(debug_label_counter++);
                out += label + ":\n";
                add_debug_line(label, instruction->debug);
            }
            emit_instruction(out, function, layout, *instruction, following_block);
            if (!emit_error_.empty()) {
                return;
            }
            // The last store before the loop seeds the pinned register with the
            // value it just wrote, so the register already holds the variable at
            // the header label the `P` range starts on.
            if (loop_local_ && instruction.get() == loop_local_->init_store) {
                const auto* seed =
                    static_cast<const ir::ConstantInt*>(instruction->operands[0]);
                emit_move(out, register_from_name(register_name(loop_local_->reg)),
                          machine::Operand::immediate(seed->value));
            }
        }
    }

    // The display name is what a debugger shows; the symbol stays mangled
    // (docs/decisions/0030-debug-display-names.md).
    const auto& display_name =
        function.debug_name.empty() ? function.name : function.debug_name;
    // A display name such as `S::operator bool` contains a space; quote it so the
    // linker's F record parser reads it as one field.
    debug_info_ += "F " + krc::debug::encode_debug_name(display_name) + " " +
                   function.name + " .L" + function.name +
                   ".ret " + std::to_string(layout.frame_size) + " " +
                   [&] {
                       auto result = type_to_string(function.type ? function.type->return_type
                                                                 : nullptr);
                       result.erase(std::remove(result.begin(), result.end(), '%'), result.end());
                       std::replace(result.begin(), result.end(), ' ', '_');
                       return result;
                   }() + std::string(1, '\0');
    // The function scope. `W` records name it as the scope of its variables;
    // `-` marks the function-level scope, which has no parent. v1.1.
    debug_info_ += "K " + function.name + " " + function.name + " - " +
                   function.name + " .L" + function.name + ".end" +
                   std::string(1, '\0');
    std::unordered_set<std::string> debug_variable_names;
    for (const auto& parameter : function.parameters) {
        const auto slot = layout.slots.find(parameter.get());
        if (slot == layout.slots.end() || !parameter->type) {
            continue;
        }
        if (!debug_variable_names.insert(function.name + "." + parameter->name).second) {
            continue;
        }
        // A by-value record parameter travels as a hidden pointer (ADR 0066) and
        // IRGen spills that pointer to a compiler-private `<parameter>.indirect`
        // slot; record it as an indirect variable (v1.2, ADR 0067) so the debugger
        // dereferences the slot and shows the live object. The marker, not the
        // pointer type, is what tells this parameter from an ordinary pointer such
        // as `this`.
        const ir::Instruction* indirect_home = nullptr;
        for (const auto& block : function.blocks) {
            for (const auto& member : block->instructions) {
                if (member && member->opcode == ir::Opcode::Alloca &&
                    member->allocated_type == parameter->type &&
                    member->name == parameter->name + ".indirect") {
                    indirect_home = member.get();
                }
            }
        }
        if (indirect_home != nullptr && indirect_home->allocated_type->element) {
            const auto home = layout.alloca_offsets.find(indirect_home);
            const auto element = indirect_home->allocated_type->element;
            std::string size_error;
            const auto size = size_of(element, size_error);
            if (home != layout.alloca_offsets.end() && size_error.empty()) {
                add_debug_type(element);
                auto element_type = type_to_string(element);
                element_type.erase(
                    std::remove(element_type.begin(), element_type.end(), '%'),
                    element_type.end());
                std::replace(element_type.begin(), element_type.end(), ' ', '_');
                debug_info_ += "I " + function.name + " " + parameter->name + " " +
                               std::to_string(home->second) + " " + element_type +
                               " " + std::to_string(size) + std::string(1, '\0');
                debug_info_ += "W " + function.name + " " + parameter->name +
                               " param " + function.name + " 0x0" +
                               std::string(1, '\0');
                continue;
            }
        }
        std::string size_error;
        const auto size = size_of(parameter->type, size_error);
        if (!size_error.empty()) {
            continue;
        }
        add_debug_type(parameter->type);
        auto parameter_type = type_to_string(parameter->type);
        parameter_type.erase(std::remove(parameter_type.begin(), parameter_type.end(), '%'),
                             parameter_type.end());
        std::replace(parameter_type.begin(), parameter_type.end(), ' ', '_');
        debug_info_ += "V " + function.name + " " + parameter->name + " " +
                       std::to_string(slot->second) + " " + parameter_type + " " +
                       std::to_string(size) + std::string(1, '\0');
        debug_info_ += "W " + function.name + " " + parameter->name + " param " +
                       function.name + " 0x0" + std::string(1, '\0');
    }
    std::unordered_set<std::string> parameter_names;
    for (const auto& parameter : function.parameters) {
        parameter_names.insert(parameter->name);
    }
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode != ir::Opcode::Alloca || !instruction->allocated_type) {
                continue;
            }
            const auto object = layout.alloca_offsets.find(instruction.get());
            if (object == layout.alloca_offsets.end()) {
                continue;
            }
            std::string size_error;
            const auto size = size_of(instruction->allocated_type, size_error);
            if (!size_error.empty()) {
                continue;
            }
            // A source variable is the alloca IRGen named `<variable>.addr`. A
            // compiler temporary (`call.temp`, `operator.temp`, `subscript.this`)
            // is not a variable a debugger should list, and a pass that promotes
            // one would leave its record pointing at a dead slot — so the record
            // is emitted for the named ones only (docs/optimize.md E4).
            auto name = instruction->name;
            if (name.size() <= 5 || name.compare(name.size() - 5, 5, ".addr") != 0) {
                continue;
            }
            name.resize(name.size() - 5);
            if (parameter_names.contains(name)) {
                continue;
            }
            if (!debug_variable_names.insert(function.name + "." + name).second) {
                continue;
            }
            add_debug_type(instruction->allocated_type);
            auto variable_type = type_to_string(instruction->allocated_type);
            variable_type.erase(std::remove(variable_type.begin(), variable_type.end(), '%'),
                                variable_type.end());
            std::replace(variable_type.begin(), variable_type.end(), ' ', '_');
            debug_info_ += "V " + function.name + " " + name + " " +
                           std::to_string(object->second) + " " + variable_type + " " +
                           std::to_string(size) + std::string(1, '\0');
            debug_info_ += "W " + function.name + " " + name + " local " +
                           function.name + " 0x0" + std::string(1, '\0');
        }
    }
    // E9: the register-location record for a loop counter this function keeps in
    // a callee-saved register. The frame home above is still written by every
    // assignment, so the two descriptions agree outside the half-open range, and
    // a consumer inside it reads the register. No `W` flag is set: the slot stays
    // usable everywhere, which is what makes the range edges truthful.
    if (loop_local_) {
        debug_info_ += "P " + function.name + " " + loop_local_->name + " R" +
                       std::to_string(loop_local_->reg) + " " +
                       block_label(function, *loop_local_->header) + " " +
                       block_label(function, *loop_local_->exit) +
                       std::string(1, '\0');
    }

    out += ".L" + function.name + ".ret:\n";
    for (std::size_t index = callee_saved_.size(); index > 0; --index) {
        machine::Instruction restore;
        restore.opcode = machine::Opcode::Load;
        restore.operands = {machine::Operand::physical(callee_saved_[index - 1]),
                            machine::Operand::frame_offset(
                                layout.callee_saved_offsets[index - 1])};
        emit_machine(out, restore);
    }
    machine::Instruction release;
    release.opcode = machine::Opcode::AdjustStack;
    release.operands = {
        machine::Operand::immediate(static_cast<std::int64_t>(layout.frame_size))};
    emit_machine(out, release);
    machine::Instruction restore_frame;
    restore_frame.opcode = machine::Opcode::Pop;
    restore_frame.operands = {machine::Operand::physical(7)};
    emit_machine(out, restore_frame);
    machine::Instruction ret;
    ret.opcode = machine::Opcode::Return;
    emit_machine(out, ret);
    out += ".L" + function.name + ".end:\n";

    // The exception descriptor (ADR 0026). Every function gets one, even
    // without a protected call site, because the unwinder needs the frame size
    // of every frame it walks.
    out += "        .cpp_except\n";
    out += "        .align 4\n";
    out += "        .word 0x4845524B\n";
    out += "        .word " + function.name + "\n";
    out += "        .word .L" + function.name + ".end\n";
    out += "        .word " + std::to_string(layout.frame_size) + "\n";
    out += "        .word " + std::to_string(eh_regions_.size()) + "\n";
    for (const auto& region : eh_regions_) {
        out += "        .word " + region.start + "\n";
        out += "        .word " + region.end + "\n";
        out += "        .word " + region.pad + "\n";
    }
    // Back to the function's section for the next emitter (the next function
    // selects its own before its first label).
    out += "        .text." + function.name + "\n";
}

void Kr32Backend::compute_allocation(const ir::Function& function) const {
    allocated_registers_.clear();
    callee_saved_.clear();
    loop_local_.reset();
    folded_accesses_.clear();
    folded_address_instructions_.clear();
    if (!optimizes(level_)) {
        return;
    }
    // R0-R6 carry expression results, arguments, aggregates and returns; R7 is
    // the frame pointer; R8-R10 are callee-saved homes and R11 is the thread
    // pointer; R12-R15 are the caller-saved scratch registers the emitter never
    // writes itself. A value in R12-R15 costs no prologue save/restore, so the
    // caller-saved pool is tried first: `keep_local_allocations` accepts a value
    // whose whole life is one block with no call, `keep_cross_block_allocations`
    // accepts one that crosses blocks when no call-like instruction lies on a
    // path from its definition to a use. A value that does cross a call is left
    // to `allocate_callee_saved`, which gives it R8-R10 and pays the
    // save/restore; `allocate_loop_local` pins a recorded loop counter the same
    // way. No value is ever placed in R7 or R11.
    std::vector<std::uint32_t> allowed;
    for (std::uint32_t index = 12; index <= 15; ++index) {
        allowed.push_back(index);
    }
    // KR32 colours only values it can actually keep. Everything else the shared
    // allocator would track -- allocas, parameters, phi definitions, wide and
    // floating or aggregate values -- is excluded so it neither consumes an
    // R12-R15 colour nor forces an eligible value to spill. Values used as phi
    // incoming operands are excluded too: the shared liveness model does not
    // follow phi edges, so an allocated value whose only use is on an edge could
    // share its colour with a value live at that edge.
    std::unordered_set<const ir::Value*> phi_incoming;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first != nullptr) {
                    phi_incoming.insert(incoming.first);
                }
            }
        }
    }
    std::unordered_set<const ir::Value*> eligible;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction || !is_allocatable_value(*instruction) ||
                phi_incoming.count(instruction.get()) != 0) {
                continue;
            }
            eligible.insert(instruction.get());
        }
    }
    RegisterAllocation allocation;
    std::string error;
    if (!allocate_registers(function, allowed, allocation, error, &eligible)) {
        return;
    }
    // A wide integer division or remainder is not an IR call, but it lowers to
    // one of the __krc_*di3 helpers. The filter has to treat it as a call or it
    // will keep a value in a register across that call.
    std::unordered_set<const ir::Value*> call_like;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (instruction && is_call_like(*instruction)) {
                call_like.insert(instruction.get());
            }
        }
    }
    keep_local_allocations(function, allocation, call_like, allocated_registers_);
    keep_cross_block_allocations(function, allocation, call_like, allocated_registers_);
    coalesce_call_arguments(function);
    allocate_callee_saved(function);
    allocate_loop_local(function);
    plan_folded_addresses(function);
}

void Kr32Backend::plan_folded_addresses(const ir::Function& function) const {
    folded_accesses_.clear();
    folded_address_instructions_.clear();
    if (!optimizes(level_) || function.blocks.empty()) {
        return;
    }
    struct Site {
        const ir::BasicBlock* block = nullptr;
        std::size_t index = 0;
    };
    std::unordered_map<const ir::Instruction*, Site> site;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (std::size_t index = 0; index < block->instructions.size(); ++index) {
            const auto& instruction = block->instructions[index];
            if (instruction) {
                site.emplace(instruction.get(), Site{block.get(), index});
            }
        }
    }
    std::unordered_map<const ir::Value*, std::size_t> use_count;
    std::unordered_map<const ir::Value*, std::vector<const ir::Instruction*>> users;
    const auto add_use = [&](const ir::Value* value, const ir::Instruction* user) {
        if (value == nullptr) {
            return;
        }
        ++use_count[value];
        users[value].push_back(user);
    };
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            for (const auto* operand : instruction->operands) {
                add_use(operand, instruction.get());
            }
            for (const auto& incoming : instruction->incoming) {
                add_use(incoming.first, instruction.get());
            }
        }
    }
    // A parameter SSA value normally lives at its ABI home, written once by the
    // prologue. A parameter alloca that stores another value can alias that home
    // (`parameter_alloca_aliases`), so only a parameter with no such store is
    // safe to read from its home at a later access rather than where the GEP
    // stood.
    std::unordered_set<const ir::Value*> stable_parameters;
    for (const auto& parameter : function.parameters) {
        if (parameter == nullptr ||
            (function.type != nullptr && function.type->variadic)) {
            continue;
        }
        const std::string home_name = parameter->name + ".addr";
        bool stable = true;
        for (const auto& block : function.blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (instruction == nullptr || instruction->opcode != ir::Opcode::Store ||
                    instruction->operands.size() < 2) {
                    continue;
                }
                const auto* address =
                    dynamic_cast<const ir::Instruction*>(instruction->operands[1]);
                if (address != nullptr && address->opcode == ir::Opcode::Alloca &&
                    address->name == home_name &&
                    instruction->operands[0] != parameter.get()) {
                    stable = false;
                }
            }
        }
        if (stable) {
            stable_parameters.insert(parameter.get());
        }
    }
    const auto is_scalar_load = [](const ir::Instruction& instruction) {
        if (instruction.opcode != ir::Opcode::Load || instruction.operands.empty()) {
            return false;
        }
        return instruction.type && !is_wide(instruction.type) &&
               !ir::is_float(instruction.type) &&
               instruction.type->kind != ir::TypeKind::Struct;
    };
    const auto is_scalar_store = [](const ir::Instruction& instruction) {
        if (instruction.opcode != ir::Opcode::Store || instruction.operands.size() < 2) {
            return false;
        }
        const auto* value = instruction.operands[0];
        return value != nullptr && value->type != nullptr &&
               !is_wide(value->type) && !ir::is_float(value->type) &&
               value->type->kind != ir::TypeKind::Struct;
    };
    const auto instruction_writes_register =
        [&](const ir::Instruction& other, std::uint32_t reg,
            const std::unordered_set<const ir::Instruction*>& skipped) {
            if (skipped.count(&other) != 0 ||
                folded_address_instructions_.count(&other) != 0) {
                return false;
            }
            if (is_call_like(other) && reg >= 12 && reg <= 15) {
                return true;
            }
            const auto allocated = allocated_registers_.find(&other);
            return allocated != allocated_registers_.end() && allocated->second == reg;
        };

    // Phase one: single-use chains of constant GEPs and identity pointer casts.
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            const ir::Instruction& access = *instruction;
            const bool load = is_scalar_load(access);
            const bool store = !load && is_scalar_store(access);
            if (!load && !store) {
                continue;
            }
            const auto access_site = site.find(&access);
            if (access_site == site.end() || access_site->second.block != block.get()) {
                continue;
            }
            const ir::Value* address = load ? access.operands[0] : access.operands[1];
            if (address == nullptr) {
                continue;
            }
            std::vector<const ir::Instruction*> chain;
            const ir::Value* value = address;
            const ir::Instruction* consumer = &access;
            std::int32_t offset = 0;
            while (const auto* candidate = dynamic_cast<const ir::Instruction*>(value)) {
                if (candidate->opcode == ir::Opcode::GetElementPtr) {
                    if (use_count[candidate] != 1 || users[candidate].empty() ||
                        users[candidate].front() != consumer) {
                        break;
                    }
                    std::string offset_error;
                    const auto gep_offset = constant_gep_offset(*candidate, offset_error);
                    if (!gep_offset) {
                        break;
                    }
                    offset = static_cast<std::int32_t>(
                        static_cast<std::uint32_t>(offset) +
                        static_cast<std::uint32_t>(*gep_offset));
                    chain.push_back(candidate);
                    value = candidate->operands[0];
                    consumer = candidate;
                    continue;
                }
                if (candidate->opcode == ir::Opcode::BitCast &&
                    candidate->operands.size() == 1 && candidate->type != nullptr &&
                    candidate->type->kind == ir::TypeKind::Pointer &&
                    candidate->operands[0] != nullptr &&
                    candidate->operands[0]->type != nullptr &&
                    candidate->operands[0]->type->kind == ir::TypeKind::Pointer) {
                    if (use_count[candidate] != 1 || users[candidate].empty() ||
                        users[candidate].front() != consumer) {
                        break;
                    }
                    chain.push_back(candidate);
                    value = candidate->operands[0];
                    consumer = candidate;
                    continue;
                }
                break;
            }
            if (chain.empty()) {
                continue;
            }
            bool same_block = true;
            for (const auto* member : chain) {
                const auto found = site.find(member);
                if (found == site.end() || found->second.block != block.get() ||
                    found->second.index >= access_site->second.index) {
                    same_block = false;
                    break;
                }
            }
            if (!same_block) {
                continue;
            }
            const auto* base_instruction = dynamic_cast<const ir::Instruction*>(value);
            bool base_ok = true;
            std::optional<std::uint32_t> base_register;
            if (base_instruction != nullptr && base_instruction->opcode == ir::Opcode::Alloca) {
                // The address is a constant frame object plus the accumulated
                // displacement; the access can name [R7 + d] directly.
            } else if (base_instruction != nullptr) {
                if (folded_address_instructions_.count(base_instruction) != 0) {
                    base_ok = false;
                } else if (const auto allocated = allocated_registers_.find(base_instruction);
                           allocated != allocated_registers_.end()) {
                    if (!is_address_base_register(allocated->second)) {
                        base_ok = false;
                    } else {
                        base_register = allocated->second;
                    }
                }
                // A non-allocated instruction keeps its own frame slot, whose SSA
                // value is stable after its definition; it can be loaded into a
                // scratch register at the access.
            } else if (value != nullptr && value->kind == ir::ValueKind::Parameter) {
                // The home is written only by the prologue for a parameter with no
                // reassigning alloca store, so reading it at the access names the
                // same pointer the GEP read.
                if (stable_parameters.count(value) == 0) {
                    base_ok = false;
                }
            } else if (value == nullptr ||
                       (value->kind != ir::ValueKind::Global &&
                        value->kind != ir::ValueKind::Function &&
                        value->kind != ir::ValueKind::ConstantInt &&
                        value->kind != ir::ValueKind::ConstantNull &&
                        value->kind != ir::ValueKind::ConstantUndef)) {
                base_ok = false;
            }
            if (!base_ok) {
                continue;
            }
            if (base_register) {
                const auto base_use = site.find(chain.back());
                if (base_use == site.end()) {
                    continue;
                }
                std::unordered_set<const ir::Instruction*> chain_set(chain.begin(),
                                                                     chain.end());
                bool clobbered = false;
                for (std::size_t between = base_use->second.index + 1;
                     between < access_site->second.index; ++between) {
                    const auto& other = block->instructions[between];
                    if (other && instruction_writes_register(*other, *base_register,
                                                             chain_set)) {
                        clobbered = true;
                        break;
                    }
                }
                if (clobbered) {
                    continue;
                }
            }
            for (const auto* member : chain) {
                folded_address_instructions_.insert(member);
            }
            folded_accesses_.emplace(&access, FoldedAccess{value, offset});
        }
    }

    // Phase two: an identity pointer BitCast shared by several folded chains is
    // itself only a copy of its source. When every remaining use is such a folded
    // chain, the source is already a register home or an alloca, and that source
    // survives to every affected access, the copy can go too. This removes the
    // MOV pair a shared `%member.byte = bitcast %node to i8` otherwise leaves.
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& block : function.blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                const auto* bitcast = instruction.get();
                if (bitcast == nullptr || bitcast->opcode != ir::Opcode::BitCast ||
                    bitcast->operands.size() != 1 || bitcast->type == nullptr ||
                    bitcast->type->kind != ir::TypeKind::Pointer ||
                    bitcast->operands[0] == nullptr ||
                    bitcast->operands[0]->type == nullptr ||
                    bitcast->operands[0]->type->kind != ir::TypeKind::Pointer ||
                    folded_address_instructions_.count(bitcast) != 0) {
                    continue;
                }
                const auto bitcast_allocated = allocated_registers_.find(bitcast);
                if (bitcast_allocated != allocated_registers_.end() &&
                    bitcast_allocated->second >= 8 && bitcast_allocated->second <= 10) {
                    // The bitcast carries a callee-saved home; folding it would
                    // leave the prologue save/restore pair with nothing to keep.
                    continue;
                }
                const auto found_users = users.find(bitcast);
                if (found_users == users.end() || found_users->second.empty()) {
                    continue;
                }
                bool all_folded = true;
                for (const auto* user : found_users->second) {
                    if (folded_address_instructions_.count(user) == 0 ||
                        user->operands.empty() || user->operands[0] != bitcast) {
                        all_folded = false;
                        break;
                    }
                }
                if (!all_folded) {
                    continue;
                }
                const auto* source = bitcast->operands[0];
                const auto* source_instruction = dynamic_cast<const ir::Instruction*>(source);
                std::optional<std::uint32_t> source_register;
                if (source_instruction != nullptr &&
                    source_instruction->opcode == ir::Opcode::Alloca) {
                    // A frame object base is directly addressable.
                } else if (source_instruction != nullptr) {
                    if (folded_address_instructions_.count(source_instruction) != 0) {
                        continue;
                    }
                    const auto allocated = allocated_registers_.find(source_instruction);
                    if (allocated == allocated_registers_.end() ||
                        !is_address_base_register(allocated->second)) {
                        continue;
                    }
                    source_register = allocated->second;
                } else {
                    continue;
                }
                const auto bitcast_site = site.find(bitcast);
                if (bitcast_site == site.end()) {
                    continue;
                }
                const auto* bitcast_block = bitcast_site->second.block;
                std::vector<const ir::Instruction*> affected;
                for (const auto& entry : folded_accesses_) {
                    if (entry.second.base == bitcast) {
                        affected.push_back(entry.first);
                    }
                }
                if (affected.empty()) {
                    continue;
                }
                bool usable = true;
                for (const auto* access : affected) {
                    const auto access_site = site.find(access);
                    if (access_site == site.end() ||
                        access_site->second.block != bitcast_block ||
                        access_site->second.index <= bitcast_site->second.index) {
                        usable = false;
                        break;
                    }
                }
                if (!usable) {
                    continue;
                }
                if (source_register) {
                    bool clobbered = false;
                    for (const auto* access : affected) {
                        const auto access_site = site.find(access);
                        for (std::size_t between = bitcast_site->second.index + 1;
                             between < access_site->second.index; ++between) {
                            const auto& other = bitcast_block->instructions[between];
                            if (!other ||
                                folded_address_instructions_.count(other.get()) != 0) {
                                continue;
                            }
                            if (is_call_like(*other) && *source_register >= 12 &&
                                *source_register <= 15) {
                                clobbered = true;
                                break;
                            }
                            const auto allocated = allocated_registers_.find(other.get());
                            if (allocated != allocated_registers_.end() &&
                                allocated->second == *source_register) {
                                clobbered = true;
                                break;
                            }
                        }
                        if (clobbered) {
                            break;
                        }
                    }
                    if (clobbered) {
                        continue;
                    }
                }
                folded_address_instructions_.insert(bitcast);
                for (const auto* access : affected) {
                    folded_accesses_[access].base = source;
                }
                changed = true;
            }
        }
    }
}

void Kr32Backend::allocate_callee_saved(const ir::Function& function) const {
    callee_saved_.clear();
    if (function.blocks.empty() || !function.blocks.front()) {
        return;
    }
    bool has_call = false;
    bool has_exception_edge = false;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            if (is_call_like(*instruction)) {
                has_call = true;
            }
            if (instruction->opcode == ir::Opcode::Invoke ||
                instruction->opcode == ir::Opcode::LandingPad) {
                has_exception_edge = true;
            }
        }
    }
    if (!has_call || has_exception_edge) {
        return;
    }
    std::unordered_map<const ir::Value*, std::size_t> uses;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            for (const auto* operand : instruction->operands) {
                if (operand != nullptr) {
                    ++uses[operand];
                }
            }
        }
    }
    struct Candidate {
        const ir::Instruction* value;
        std::size_t uses;
        std::size_t order;
    };
    std::vector<Candidate> candidates;
    const auto* entry = function.blocks.front().get();
    std::size_t order = 0;
    for (const auto& instruction : entry->instructions) {
        ++order;
        if (!instruction || allocated_registers_.count(instruction.get()) != 0) {
            continue;
        }
        switch (instruction->opcode) {
        case ir::Opcode::Alloca:
        case ir::Opcode::Call:
        case ir::Opcode::Invoke:
        case ir::Opcode::Phi:
            continue;
        default:
            break;
        }
        if (!instruction->type || is_wide(instruction->type) ||
            (instruction->type->kind != ir::TypeKind::Integer &&
             instruction->type->kind != ir::TypeKind::Pointer)) {
            continue;
        }
        const auto use = uses.find(instruction.get());
        if (use == uses.end() || use->second < 2) {
            continue;
        }
        bool crosses_call = false;
        for (const auto& block : function.blocks) {
            if (!block) {
                continue;
            }
            for (std::size_t index = 0; index < block->instructions.size(); ++index) {
                const auto& other = block->instructions[index];
                if (!other) {
                    continue;
                }
                bool mentions = false;
                for (const auto* operand : other->operands) {
                    if (operand == instruction.get()) {
                        mentions = true;
                    }
                }
                if (!mentions) {
                    continue;
                }
                if (block.get() != entry) {
                    crosses_call = true;
                    break;
                }
                // `order` is the definition's one-based position in the entry
                // block. A call between it and this use makes the value
                // callee-saved; a use before any call is a local allocation.
                for (std::size_t between = order; between < index; ++between) {
                    const auto* candidate_call = entry->instructions[between].get();
                    if (candidate_call && is_call_like(*candidate_call)) {
                        crosses_call = true;
                        break;
                    }
                }
                if (crosses_call) {
                    break;
                }
            }
            if (crosses_call) {
                break;
            }
        }
        if (!crosses_call) {
            continue;
        }
        candidates.push_back({instruction.get(), use->second, order});
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate& left, const Candidate& right) {
                         return left.uses > right.uses;
                     });
    for (std::size_t index = 0;
         index < candidates.size() && index < 3; ++index) {
        allocated_registers_[candidates[index].value] =
            static_cast<std::uint32_t>(8 + index);
        callee_saved_.push_back(static_cast<unsigned>(8 + index));
    }
}

void Kr32Backend::allocate_loop_local(const ir::Function& function) const {
    loop_local_.reset();
    if (!optimizes(level_) || callee_saved_.size() >= 3) {
        return;
    }
    const auto successors_of = [](const ir::Instruction& terminator) {
        std::vector<const ir::BasicBlock*> targets;
        targets.reserve(terminator.successors.size() +
                        terminator.switch_cases.size());
        for (const auto* successor : terminator.successors) {
            targets.push_back(successor);
        }
        for (const auto& entry : terminator.switch_cases) {
            if (entry.second != nullptr) {
                targets.push_back(entry.second);
            }
        }
        return targets;
    };
    std::unordered_map<const ir::BasicBlock*, std::size_t> block_order;
    std::unordered_map<const ir::BasicBlock*, std::vector<const ir::BasicBlock*>>
        predecessors;
    for (std::size_t index = 0; index < function.blocks.size(); ++index) {
        if (!function.blocks[index]) {
            continue;
        }
        block_order.emplace(function.blocks[index].get(), index);
        predecessors.emplace(function.blocks[index].get(),
                             std::vector<const ir::BasicBlock*>{});
    }
    for (const auto& block : function.blocks) {
        if (!block || !block->terminator()) {
            continue;
        }
        for (const auto* successor : successors_of(*block->terminator())) {
            const auto found = predecessors.find(successor);
            if (found != predecessors.end()) {
                found->second.push_back(block.get());
            }
        }
    }
    const auto order_of = [&](const ir::BasicBlock* block) {
        const auto found = block_order.find(block);
        return found == block_order.end() ? block_order.size() : found->second;
    };

    // A linear counted loop: a header that tests and leaves, a single-successor
    // chain, and one unconditional branch from the last block back to the header.
    struct LoopShape {
        const ir::BasicBlock* header = nullptr;
        const ir::BasicBlock* exit = nullptr;
        const ir::BasicBlock* preheader = nullptr;
        std::vector<const ir::BasicBlock*> body;
        std::unordered_set<const ir::BasicBlock*> blocks;
    };
    std::vector<LoopShape> loops;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        const auto* terminator = block->terminator();
        if (!terminator || terminator->opcode != ir::Opcode::CondBr ||
            terminator->successors.size() != 2) {
            continue;
        }
        for (int side = 0; side < 2; ++side) {
            const auto* inside = terminator->successors[side];
            const auto* outside = terminator->successors[1 - side];
            if (!inside || !outside || inside == outside) {
                continue;
            }
            std::vector<const ir::BasicBlock*> body;
            std::unordered_set<const ir::BasicBlock*> visited{block.get()};
            const ir::BasicBlock* current = inside;
            bool closed = false;
            while (current != nullptr && visited.insert(current).second) {
                body.push_back(current);
                const auto* step = current->terminator();
                if (!step || step->opcode != ir::Opcode::Br ||
                    step->successors.size() != 1) {
                    break;
                }
                current = step->successors[0];
                if (current == block.get()) {
                    closed = true;
                    break;
                }
            }
            if (!closed || body.empty()) {
                continue;
            }
            // Every body block has exactly the previous block (or the header) as
            // its only predecessor, so the chain is the whole loop and nothing
            // jumps into its middle.
            bool linear = true;
            for (std::size_t index = 0; index < body.size() && linear; ++index) {
                const auto* expected = index == 0 ? block.get() : body[index - 1];
                const auto& sources = predecessors.find(body[index])->second;
                linear = sources.size() == 1 && sources.front() == expected;
            }
            if (!linear) {
                continue;
            }
            const auto& header_sources = predecessors.find(block.get())->second;
            if (header_sources.size() != 2) {
                continue;
            }
            // One predecessor is the latch; the other is the block the seed store
            // lives in.
            const auto* preheader =
                header_sources[0] == body.back()
                    ? header_sources[1]
                    : header_sources[1] == body.back() ? header_sources[0] : nullptr;
            if (preheader == nullptr) {
                continue;
            }
            // The emitted text follows the block order, so the half-open range the
            // P record names only runs forward when the header precedes the exit.
            if (!(order_of(preheader) < order_of(block.get()) &&
                  order_of(block.get()) < order_of(body.front()) &&
                  order_of(body.back()) < order_of(outside))) {
                continue;
            }
            bool ascending = true;
            for (std::size_t index = 1; index < body.size(); ++index) {
                if (order_of(body[index - 1]) >= order_of(body[index])) {
                    ascending = false;
                }
            }
            if (!ascending) {
                continue;
            }
            LoopShape shape;
            shape.header = block.get();
            shape.exit = outside;
            shape.preheader = preheader;
            shape.body = std::move(body);
            shape.blocks.insert(block.get());
            for (const auto* member : shape.body) {
                shape.blocks.insert(member);
            }
            loops.push_back(std::move(shape));
        }
    }
    if (loops.empty()) {
        return;
    }

    // Candidate objects, in block and instruction order so the choice is stable.
    std::vector<const ir::Instruction*> allocas;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction || instruction->opcode != ir::Opcode::Alloca ||
                instruction->is_volatile || !instruction->allocated_type) {
                continue;
            }
            const auto type = instruction->allocated_type;
            if (type->kind != ir::TypeKind::Integer || type->bits != 32 ||
                !is_recorded_variable_name(instruction->name)) {
                continue;
            }
            allocas.push_back(instruction.get());
        }
    }

    for (const auto* alloca : allocas) {
        std::vector<const ir::Instruction*> loads;
        std::vector<const ir::Instruction*> stores;
        bool private_address = true;
        for (const auto& block : function.blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction) {
                    continue;
                }
                bool touches = false;
                for (const auto* operand : instruction->operands) {
                    touches = touches || operand == alloca;
                }
                if (!touches) {
                    continue;
                }
                const bool as_load = instruction->opcode == ir::Opcode::Load &&
                                     !instruction->operands.empty() &&
                                     instruction->operands[0] == alloca;
                const bool as_store = instruction->opcode == ir::Opcode::Store &&
                                      instruction->operands.size() > 1 &&
                                      instruction->operands[1] == alloca;
                if ((!as_load && !as_store) || instruction->is_volatile) {
                    private_address = false;
                    break;
                }
                // Any other operand naming the object means its address is stored
                // or passed on, so a write through that copy could not be ordered.
                for (std::size_t index = 0; index < instruction->operands.size();
                     ++index) {
                    const std::size_t allowed = as_load ? 0 : 1;
                    if (instruction->operands[index] == alloca && index != allowed) {
                        private_address = false;
                    }
                }
                if (!private_address) {
                    break;
                }
                (as_load ? loads : stores).push_back(instruction.get());
            }
            if (!private_address) {
                break;
            }
        }
        if (!private_address || loads.empty() || stores.size() < 2) {
            continue;
        }

        for (const auto& loop : loops) {
            // A call or a helper lowered from one could clobber the register; this
            // producer only claims a loop it can see end to end.
            bool calls_inside = false;
            for (const auto* member : loop.blocks) {
                for (const auto& instruction : member->instructions) {
                    if (!instruction) {
                        continue;
                    }
                    const bool call = instruction->opcode == ir::Opcode::LandingPad ||
                                      is_call_like(*instruction);
                    calls_inside = calls_inside || call;
                }
            }
            if (calls_inside) {
                continue;
            }
            const auto* latch = loop.body.back();
            const ir::Instruction* init_store = nullptr;
            std::size_t init_position = 0;
            const ir::Instruction* latch_store = nullptr;
            bool stores_ok = true;
            for (const auto* store : stores) {
                if (store->parent == loop.preheader) {
                    if (store->operands.empty() ||
                        store->operands[0]->kind != ir::ValueKind::ConstantInt) {
                        stores_ok = false;
                        break;
                    }
                    std::size_t position = 0;
                    for (std::size_t index = 0;
                         index < loop.preheader->instructions.size(); ++index) {
                        if (loop.preheader->instructions[index].get() == store) {
                            position = index;
                        }
                    }
                    if (init_store == nullptr || position > init_position) {
                        init_store = store;
                        init_position = position;
                    }
                    continue;
                }
                if (store->parent == latch && latch_store == nullptr) {
                    latch_store = store;
                    continue;
                }
                stores_ok = false;
                break;
            }
            if (!stores_ok || init_store == nullptr || latch_store == nullptr) {
                continue;
            }
            // The seed is the last instruction before the branch into the loop, so
            // the register is set once and no later instruction of the preheader
            // can overwrite it.
            if (init_position + 2 != loop.preheader->instructions.size()) {
                continue;
            }
            const auto* increment =
                latch_store->operands.empty()
                    ? nullptr
                    : dynamic_cast<const ir::Instruction*>(latch_store->operands[0]);
            if (increment == nullptr || increment->opcode != ir::Opcode::Add ||
                increment->operands.size() != 2 || !increment->type ||
                increment->type->kind != ir::TypeKind::Integer ||
                increment->type->bits != 32) {
                continue;
            }
            const ir::Instruction* carried = nullptr;
            bool has_step = false;
            for (const auto* operand : increment->operands) {
                if (operand == nullptr) {
                    continue;
                }
                if (operand->kind == ir::ValueKind::ConstantInt) {
                    has_step = true;
                    continue;
                }
                const auto* as_instruction = dynamic_cast<const ir::Instruction*>(operand);
                if (as_instruction != nullptr &&
                    as_instruction->opcode == ir::Opcode::Load &&
                    !as_instruction->operands.empty() &&
                    as_instruction->operands[0] == alloca) {
                    carried = as_instruction;
                }
            }
            if (carried == nullptr || !has_step) {
                continue;
            }
            // The new value must not outlive the loop: after the range ends the
            // `P` record no longer covers it, so a use would read the register
            // outside the promise.
            bool uses_inside = true;
            for (const auto& any_block : function.blocks) {
                if (!any_block) {
                    continue;
                }
                for (const auto& instruction : any_block->instructions) {
                    if (!instruction) {
                        continue;
                    }
                    bool uses = false;
                    for (const auto* operand : instruction->operands) {
                        uses = uses || operand == increment;
                    }
                    for (const auto& incoming : instruction->incoming) {
                        uses = uses || incoming.first == increment;
                    }
                    if (uses && loop.blocks.count(any_block.get()) == 0) {
                        uses_inside = false;
                    }
                }
            }
            if (!uses_inside) {
                continue;
            }
            bool loads_inside = true;
            for (const auto* load : loads) {
                if (loop.blocks.count(load->parent) == 0) {
                    loads_inside = false;
                }
            }
            if (!loads_inside) {
                continue;
            }
            // A callee-saved register no other value in this function uses. R11 is
            // the thread pointer and is never a candidate.
            std::unordered_set<std::uint32_t> taken;
            for (const auto& entry : allocated_registers_) {
                taken.insert(entry.second);
            }
            for (const auto entry : callee_saved_) {
                taken.insert(entry);
            }
            std::uint32_t chosen = 0;
            for (const std::uint32_t candidate : {8u, 9u, 10u}) {
                if (taken.count(candidate) == 0) {
                    chosen = candidate;
                    break;
                }
            }
            if (chosen == 0) {
                continue;
            }
            LoopLocal local;
            const auto marker = alloca->name.find(".addr");
            local.name = alloca->name.substr(0, marker);
            local.reg = chosen;
            local.init_store = init_store;
            local.header = loop.header;
            local.exit = loop.exit;
            for (const auto* load : loads) {
                local.loads.insert(load);
            }
            for (const auto* load : loads) {
                allocated_registers_[load] = chosen;
            }
            // The increment itself lives in the register: its single lowering then
            // updates the loop-carried value in place, and the frame home is
            // written from that same register by the store.
            allocated_registers_[increment] = chosen;
            callee_saved_.push_back(static_cast<unsigned>(chosen));
            loop_local_ = std::move(local);
            return;
        }
    }
}

void Kr32Backend::coalesce_call_arguments(const ir::Function& function) const {
    std::unordered_map<const ir::Value*, std::size_t> uses;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            for (const auto* operand : instruction->operands) {
                if (operand != nullptr) {
                    ++uses[operand];
                }
            }
        }
    }
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (std::size_t index = 1; index < block->instructions.size(); ++index) {
            const auto* call = block->instructions[index].get();
            if (!call || (call->opcode != ir::Opcode::Call &&
                          call->opcode != ir::Opcode::Invoke) ||
                call->operands.size() < 2) {
                continue;
            }
            auto callee_type = call->operands[0]->type;
            if (callee_type && callee_type->kind == ir::TypeKind::Pointer) {
                callee_type = callee_type->element;
            }
            if (!callee_type || callee_type->kind != ir::TypeKind::Function ||
                callee_type->variadic || callee_type->unprototyped) {
                continue;
            }
            bool register_class_arguments = true;
            for (std::size_t argument_index = 1;
                 argument_index < call->operands.size(); ++argument_index) {
                const auto* argument_type = call->operands[argument_index]->type;
                if (!argument_type ||
                    (argument_type->kind != ir::TypeKind::Integer &&
                     argument_type->kind != ir::TypeKind::Pointer) ||
                    is_wide(argument_type) ||
                    argument_type->kind == ir::TypeKind::Struct) {
                    register_class_arguments = false;
                }
            }
            if (!register_class_arguments) {
                continue;
            }
            const auto* argument = call->operands[1];
            if (argument == nullptr ||
                argument->kind != ir::ValueKind::Instruction) {
                continue;
            }
            const auto* definition = static_cast<const ir::Instruction*>(argument);
            if (definition->opcode == ir::Opcode::Alloca ||
                definition->opcode == ir::Opcode::Call ||
                definition->opcode == ir::Opcode::Invoke ||
                definition->opcode == ir::Opcode::Load ||
                is_wide(definition->type) || !definition->type ||
                (definition->type->kind != ir::TypeKind::Integer &&
                 definition->type->kind != ir::TypeKind::Pointer)) {
                continue;
            }
            // The first argument is loaded into R0 before every other argument,
            // and those later loads write R1-R4, never R0. Keeping its
            // definition in R0 therefore survives the rest of the argument
            // setup as long as nothing but `.Ldbg` labels separates them.
            if (block->instructions[index - 1].get() != definition) {
                continue;
            }
            if (uses[argument] != 1) {
                continue;
            }
            allocated_registers_[argument] = 0;
        }
    }
}


std::string Kr32Backend::result_register(const ir::Instruction& instruction) const {
    const auto found = allocated_registers_.find(&instruction);
    if (found == allocated_registers_.end()) {
        return "R0";
    }
    return register_name(found->second);
}

machine::Operand Kr32Backend::compare_operand(std::string& out,
                                              const ir::Function& function,
                                              const FrameLayout& layout,
                                              const ir::Value* value,
                                              int fallback) const {
    if (value != nullptr) {
        const auto allocated = allocated_registers_.find(value);
        if (allocated != allocated_registers_.end()) {
            return machine::Operand::physical(allocated->second);
        }
    }
    load_value(out, function, layout, value, register_name(fallback));
    return machine::Operand::physical(fallback);
}

void Kr32Backend::emit_phi_copies(std::string& out, const ir::Function& function,
                                  const FrameLayout& layout, const ir::BasicBlock& block,
                                  const ir::Instruction& terminator) const {
    std::size_t successor_count = 0;
    for (const auto* successor : terminator.successors) {
        if (successor) {
            ++successor_count;
        }
    }
    for (const auto* successor : terminator.successors) {
        if (!successor) {
            continue;
        }
        // A join the boolean-diamond plan removed is not printed, and its phi copies
        // went with it: every edge into it now branches past it.
        if (dropped_blocks_.count(successor) != 0) {
            continue;
        }
        std::size_t predecessor_count = 0;
        for (const auto& candidate : function.blocks) {
            if (!candidate) {
                continue;
            }
            for (const auto& other : candidate->instructions) {
                if (!other) {
                    continue;
                }
                for (const auto* target : other->successors) {
                    if (target == successor) {
                        ++predecessor_count;
                    }
                }
            }
        }
        // The copy belongs to this edge alone. When the source has another
        // successor and the destination another predecessor, this edge is shared
        // and there is nowhere to put the write.
        const bool critical = successor_count > 1 && predecessor_count > 1;
        for (const auto& instruction : successor->instructions) {
            if (!instruction || instruction->opcode != ir::Opcode::Phi) {
                continue;
            }
            for (const auto& incoming : instruction->incoming) {
                if (incoming.second != &block || !incoming.first) {
                    continue;
                }
                if (critical) {
                    fail("KR32: phi on a critical edge; split the edge before emission");
                    continue;
                }
                const auto type = instruction->type;
                if (type && ir::is_float(type)) {
                    // A double is two words; copying it through R0 would move
                    // only the low word and leave the high word stale.
                    load_fp(out, function, layout, incoming.first, "F0");
                    store_fp(out, function, layout, *instruction, "F0");
                } else if (is_wide(type)) {
                    load_wide(out, function, layout, incoming.first);
                    store_wide(out, function, layout, *instruction);
                } else if (type && (type->kind == ir::TypeKind::Struct ||
                                    type->kind == ir::TypeKind::Union ||
                                    type->kind == ir::TypeKind::Array)) {
                    std::string error;
                    const auto size = size_of(type, error);
                    const auto source = value_slot(function, layout, incoming.first, error);
                    const auto destination =
                        value_slot(function, layout, &*instruction, error);
                    if (!error.empty() || !source || !destination) {
                        fail("KR32: phi aggregate copy unavailable" +
                             (error.empty() ? std::string() : ": " + error));
                        continue;
                    }
                    emit_aggregate_copy(
                        out, machine::Operand::frame_offset(*destination),
                        machine::Operand::frame_offset(*source), size);
                } else {
                    load_value(out, function, layout, incoming.first, "R0");
                    store_value(out, function, layout, *instruction, "R0");
                }
            }
        }
    }
}

// The boolean-materialisation diamond the short-circuit lowering produces. The
// comparison's 0/1 result is written to an i1 frame slot and reloaded at a join:
//
//   block A:  %cmp = icmp ...        ; the comparison, read only by the store
//   block A:  store i1 %cmp, %slot
//   block A:  br label %join
//   ...
//   join:     %v = load i1, %slot    ; the reload
//   join:     br i1 %v, %true, %false
//
// or the join's operand is a bool phi whose incoming values are the comparison on
// one edge and a constant on the other. When every edge into the join can be decided
// at its own predecessor — the edge carries a single-use comparison (fused there) or
// a constant — the join needs no value at all: each predecessor branches to `%true`
// or `%false` directly and the join, its reload, the 0/1 moves and the frame store
// disappear. This mirrors the kr216 direct-comparison fusion for the case where the
// comparison's value has to cross a block boundary (the kr32 backend already fuses a
// comparison the branch reads directly).
//
// Everything the plan does not prove is left to the materialised path: a join the
// unwinder can enter, a successor with a phi (its incoming copy would have to move
// to a new edge), an edge whose value is not decided before the branch, and a
// comparison with any other reader.
//
// A chain of short-circuit links is collapsed as one diamond. Each intermediate
// link ends by seeding the next link's slot with the constant the chain takes when
// this link decides, then branching to the next join; dropping that link removes
// the store, so the decision is threaded through the next join using the seeded
// constant, and the next join must be dropped as well. `resolve` walks a thread
// across those constants to the real successor; the whole set is committed only
// when every thread lands on a printed block.
void Kr32Backend::plan_boolean_diamonds(const ir::Function& function) const {
    threaded_branches_.clear();
    redirected_branches_.clear();
    dropped_instructions_.clear();
    dropped_blocks_.clear();

    // Every value's readers, counting a phi's incoming values too: the comparison
    // in the phi shape is read by the phi, which is not in `operands`.
    std::unordered_map<const ir::Value*, std::size_t> readers;
    std::unordered_map<const ir::BasicBlock*, std::vector<const ir::BasicBlock*>> predecessors;
    std::unordered_set<const ir::BasicBlock*> landing_pads;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            for (const auto* operand : instruction->operands) {
                if (operand) {
                    ++readers[operand];
                }
            }
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first) {
                    ++readers[incoming.first];
                }
            }
            for (const auto* successor : instruction->successors) {
                if (successor) {
                    predecessors[successor].push_back(block.get());
                }
            }
            if (instruction->opcode == ir::Opcode::Invoke &&
                instruction->successors.size() >= 2 && instruction->successors[1]) {
                landing_pads.insert(instruction->successors[1]);
            }
        }
    }

    const auto is_i1 = [](ir::TypePtr type) {
        return type && type->kind == ir::TypeKind::Integer && type->bits == 1;
    };
    const auto terminator_of = [](const ir::BasicBlock& block) -> const ir::Instruction* {
        if (block.instructions.empty()) {
            return nullptr;
        }
        const auto* candidate = block.instructions.back().get();
        return candidate && ir::is_terminator(candidate->opcode) ? candidate : nullptr;
    };
    const auto carries_boolean = [&](const ir::Value* value,
                                     const ir::BasicBlock* origin) -> bool {
        if (const auto* constant = dynamic_cast<const ir::ConstantInt*>(value)) {
            return is_i1(constant->type) && (constant->value == 0 || constant->value == 1);
        }
        const auto* compare = dynamic_cast<const ir::Instruction*>(value);
        if (!compare || compare->opcode != ir::Opcode::ICmp || compare->operands.empty() ||
            !is_i1(compare->type) || compare->operands.size() < 2) {
            return false;
        }
        if (is_wide(compare->operands[0]->type)) {
            return false;
        }
        return readers[compare] == 1 && compare->parent == origin;
    };

    // Every block shaped like a boolean join, including the ones this run refuses
    // (the entry, a landing pad, a loop-local header or exit, a malformed chain
    // link). A plan may drop a join only when every predecessor that is itself one
    // of these blocks is dropped too, because a printed predecessor still branches
    // to — or stores for — the block the plan does not print.
    std::unordered_set<const ir::BasicBlock*> join_candidates;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        const auto* block_terminator = terminator_of(*block);
        if (!block_terminator || block_terminator->opcode != ir::Opcode::CondBr ||
            block_terminator->successors.size() != 2 ||
            block_terminator->successors[0] == block_terminator->successors[1] ||
            block_terminator->operands.size() != 1) {
            continue;
        }
        const auto* block_condition =
            dynamic_cast<const ir::Instruction*>(block_terminator->operands[0]);
        if (!block_condition || !is_i1(block_condition->type)) {
            continue;
        }
        const bool phi_condition =
            block_condition->opcode == ir::Opcode::Phi &&
            block_condition->parent == block.get();
        const bool slot_condition = block_condition->opcode == ir::Opcode::Load &&
                                    readers[block_condition] == 1;
        if (phi_condition || slot_condition) {
            join_candidates.insert(block.get());
        }
    }

    // One diamond before it is committed. Plans are collected first and committed
    // after every plan is known, because a plan's true/false arm may itself be
    // another plan's join: a link in an `||`/`&&` chain seeds the next link's slot
    // and branches to it, and collapsing the chain means threading that constant
    // through the next join instead of dropping a plan that refers to it.
    struct EdgeDecision {
        const ir::BasicBlock* predecessor = nullptr;
        const ir::Instruction* value = nullptr;
        bool constant = false;
        std::int64_t constant_value = 0;
    };
    struct Plan {
        const ir::BasicBlock* join = nullptr;
        std::vector<const ir::BasicBlock*> targets;
        std::vector<const ir::Instruction*> dropped;
        std::vector<EdgeDecision> edges;
        // A chain link also allocates the next link's slot and seeds it with the
        // constant the chain takes on this link's success; that successor join is
        // `chain_join` and the seeded constant is `chain_constant_value`.
        const ir::Instruction* chain_slot = nullptr;
        const ir::BasicBlock* chain_join = nullptr;
        std::int64_t chain_constant_value = 0;
    };
    std::vector<Plan> plans;

    for (std::size_t index = 0; index < function.blocks.size(); ++index) {
        const auto& join_holder = function.blocks[index];
        if (!join_holder) {
            continue;
        }
        const auto* join = join_holder.get();
        // The entry block is the prologue's block; a landing pad is entered by the
        // unwinder, not by a branch this plan can rewrite. A loop-local `P` record
        // names its header and exit labels, so neither can stop being printed.
        if (index == 0 || landing_pads.count(join) != 0 ||
            (loop_local_ && (join == loop_local_->header || join == loop_local_->exit))) {
            continue;
        }
        const auto* terminator = terminator_of(*join);
        if (!terminator || terminator->opcode != ir::Opcode::CondBr ||
            terminator->successors.size() != 2 || !terminator->successors[0] ||
            !terminator->successors[1] || terminator->successors[0] == terminator->successors[1] ||
            terminator->operands.size() != 1) {
            continue;
        }
        const auto* condition = dynamic_cast<const ir::Instruction*>(terminator->operands[0]);
        if (!condition || !is_i1(condition->type)) {
            continue;
        }
        const bool from_phi = condition->opcode == ir::Opcode::Phi && condition->parent == join;
        const bool from_slot = condition->opcode == ir::Opcode::Load && readers[condition] == 1;
        if (!from_phi && !from_slot) {
            continue;
        }
        // The join holds only the condition and the branch, plus its phis. A link
        // in a longer `||`/`&&` chain also starts the next link here: it allocates
        // the next slot and seeds it with the constant the chain takes when this
        // link decides. That alloca/store pair is the only extra content the chain
        // collapse accepts, and only when the seeded slot belongs to a join
        // successor the plan can thread through (checked after the slot is known).
        bool shape_ok = true;
        bool has_phi_content = false;
        const ir::Instruction* chain_alloca = nullptr;
        const ir::Instruction* chain_store = nullptr;
        for (const auto& instruction : join->instructions) {
            if (!instruction || instruction.get() == condition ||
                instruction.get() == terminator) {
                continue;
            }
            if (instruction->opcode == ir::Opcode::Phi) {
                has_phi_content = true;
                continue;
            }
            if (instruction->opcode == ir::Opcode::Alloca && chain_alloca == nullptr) {
                chain_alloca = instruction.get();
                continue;
            }
            if (instruction->opcode == ir::Opcode::Store && chain_store == nullptr) {
                chain_store = instruction.get();
                continue;
            }
            shape_ok = false;
            break;
        }
        if (!shape_ok || (chain_alloca == nullptr) != (chain_store == nullptr)) {
            continue;
        }
        if (chain_alloca != nullptr &&
            (has_phi_content || !is_i1(chain_alloca->allocated_type) ||
             chain_store->operands.size() != 2 ||
             chain_store->operands[1] != chain_alloca)) {
            continue;
        }
        const ir::ConstantInt* chain_constant = nullptr;
        if (chain_store != nullptr) {
            chain_constant = dynamic_cast<const ir::ConstantInt*>(chain_store->operands[0]);
            if (chain_constant == nullptr || !is_i1(chain_constant->type) ||
                (chain_constant->value != 0 && chain_constant->value != 1)) {
                continue;
            }
        }
        const auto* true_target = terminator->successors[0];
        const auto* false_target = terminator->successors[1];
        if (true_target == join || false_target == join) {
            continue;
        }
        // A successor that has a phi would need its incoming copy moved onto the new
        // edge this plan creates, which it does not emit.
        const auto has_phi = [](const ir::BasicBlock* block) {
            if (block == nullptr) {
                return true;
            }
            return std::any_of(
                block->instructions.begin(), block->instructions.end(),
                [](const std::unique_ptr<ir::Instruction>& instruction) {
                    return instruction && instruction->opcode == ir::Opcode::Phi;
                });
        };
        if (has_phi(true_target) || has_phi(false_target)) {
            continue;
        }
        const auto predecessor_entry = predecessors.find(join);
        if (predecessor_entry == predecessors.end() || predecessor_entry->second.empty()) {
            continue;
        }
        // Each predecessor must reach the join exactly once.
        std::vector<const ir::BasicBlock*> join_predecessors = predecessor_entry->second;
        std::sort(join_predecessors.begin(), join_predecessors.end());
        if (std::adjacent_find(join_predecessors.begin(), join_predecessors.end()) !=
            join_predecessors.end()) {
            continue;
        }

        Plan plan;
        plan.join = join;
        plan.targets = {true_target, false_target};

        // The value each edge carries: a phi's incoming entry, or the slot store that
        // immediately precedes the edge's terminator.
        std::unordered_map<const ir::BasicBlock*, const ir::Value*> incoming_values;
        std::vector<const ir::Instruction*> slot_stores;
        const ir::Instruction* slot = nullptr;
        if (from_phi) {
            if (readers[condition] != 1 ||
                condition->incoming.size() != join_predecessors.size()) {
                continue;
            }
            for (const auto& incoming : condition->incoming) {
                if (!incoming.first || !incoming.second ||
                    incoming_values.count(incoming.second) != 0) {
                    shape_ok = false;
                    break;
                }
                incoming_values.emplace(incoming.second, incoming.first);
            }
            if (!shape_ok) {
                continue;
            }
        } else {
            slot = dynamic_cast<const ir::Instruction*>(condition->operands[0]);
            if (!slot || slot->opcode != ir::Opcode::Alloca || !is_i1(slot->allocated_type)) {
                continue;
            }
            std::size_t slot_uses = 0;
            for (const auto& block : function.blocks) {
                if (!block) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (!instruction) {
                        continue;
                    }
                    if (instruction->opcode == ir::Opcode::Store &&
                        instruction->operands.size() == 2 && instruction->operands[1] == slot) {
                        slot_stores.push_back(instruction.get());
                        ++slot_uses;
                    } else if (instruction->opcode == ir::Opcode::Load &&
                               instruction->operands.size() == 1 &&
                               instruction->operands[0] == slot) {
                        if (instruction.get() != condition) {
                            shape_ok = false;
                            break;
                        }
                        ++slot_uses;
                    }
                }
                if (!shape_ok) {
                    break;
                }
            }
            if (!shape_ok || slot_uses != readers[slot] ||
                slot_stores.size() != join_predecessors.size()) {
                continue;
            }
            plan.dropped.push_back(slot);
        }

        if (chain_alloca != nullptr) {
            // The extra alloca is the next link's slot: every load of it must be the
            // condition of one of this join's successors, which is then the join the
            // seeded constant is threaded through. A slot with no load at all is a
            // dead store, so dropping the join is still safe (the seed is what the
            // promoted successor's phi receives). A load anywhere else is one the
            // dropped block would have to keep feeding, so the plan is refused.
            const auto* chain_slot = chain_alloca;
            plan.chain_slot = chain_slot;
            plan.chain_constant_value = chain_constant->value;
            bool chain_ok = true;
            for (const auto& block : function.blocks) {
                if (!chain_ok || !block) {
                    break;
                }
                for (const auto& instruction : block->instructions) {
                    if (!instruction || instruction.get() == chain_store) {
                        continue;
                    }
                    bool names_slot = false;
                    for (const auto* operand : instruction->operands) {
                        if (operand == chain_slot) {
                            names_slot = true;
                            break;
                        }
                    }
                    if (!names_slot) {
                        continue;
                    }
                    if (instruction->opcode == ir::Opcode::Store &&
                        instruction->operands.size() == 2 &&
                        instruction->operands[1] == chain_slot) {
                        continue;
                    }
                    if (instruction->opcode == ir::Opcode::Load &&
                        instruction->operands.size() == 1 &&
                        instruction->operands[0] == chain_slot &&
                        (instruction->parent == true_target ||
                         instruction->parent == false_target)) {
                        if (plan.chain_join != nullptr &&
                            plan.chain_join != instruction->parent) {
                            chain_ok = false;
                            break;
                        }
                        plan.chain_join = instruction->parent;
                        continue;
                    }
                    chain_ok = false;
                    break;
                }
            }
            if (!chain_ok ||
                (plan.chain_join != nullptr &&
                 join_candidates.count(plan.chain_join) == 0)) {
                shape_ok = false;
            }
        }

        if (!shape_ok) {
            continue;
        }
        // Decide every edge at its own predecessor and record what it would take
        // for the join to be dropped; the decisions are committed only after the
        // whole chain is known to be collapsible.
        for (const auto* predecessor : join_predecessors) {
            const auto* predecessor_terminator = terminator_of(*predecessor);
            if (!predecessor_terminator) {
                shape_ok = false;
                break;
            }
            const ir::Value* value = nullptr;
            if (from_phi) {
                const auto found = incoming_values.find(predecessor);
                if (found == incoming_values.end()) {
                    shape_ok = false;
                    break;
                }
                value = found->second;
            } else {
                // The store must be the last instruction before the terminator, so
                // the value it writes is the one the edge carries.
                const auto& instructions = predecessor->instructions;
                if (instructions.size() < 2 ||
                    instructions[instructions.size() - 2].get() == nullptr) {
                    shape_ok = false;
                    break;
                }
                const auto* store = instructions[instructions.size() - 2].get();
                if (store->opcode != ir::Opcode::Store || store->operands.size() != 2 ||
                    store->operands[1] != slot) {
                    shape_ok = false;
                    break;
                }
                value = store->operands[0];
                plan.dropped.push_back(store);
            }
            if (!carries_boolean(value, predecessor)) {
                shape_ok = false;
                break;
            }
            EdgeDecision edge;
            edge.predecessor = predecessor;
            if (const auto* constant = dynamic_cast<const ir::ConstantInt*>(value)) {
                edge.constant = true;
                edge.constant_value = constant->value;
                // A predecessor that is itself a join is not printed once dropped,
                // so its edge has to be a constant the thread can carry; a
                // comparison on such an edge has no code left to decide it.
                if (join_candidates.count(predecessor) == 0) {
                    if (predecessor_terminator->opcode == ir::Opcode::Br) {
                        if (predecessor_terminator->successors.size() != 1 ||
                            predecessor_terminator->successors[0] != join) {
                            shape_ok = false;
                            break;
                        }
                    } else if (predecessor_terminator->opcode ==
                               ir::Opcode::CondBr) {
                        int edge_index = -1;
                        for (std::size_t candidate = 0; candidate < 2; ++candidate) {
                            if (predecessor_terminator->successors[candidate] != join) {
                                continue;
                            }
                            if (edge_index >= 0) {
                                edge_index = -2;
                                break;
                            }
                            edge_index = static_cast<int>(candidate);
                        }
                        if (edge_index < 0) {
                            shape_ok = false;
                            break;
                        }
                    } else {
                        shape_ok = false;
                        break;
                    }
                }
                plan.edges.push_back(edge);
                continue;
            }
            // A comparison can only be fused when the predecessor ends in an
            // unconditional branch to the join: a two-way branch's other edge would
            // need a third decision.
            if (predecessor_terminator->opcode != ir::Opcode::Br ||
                predecessor_terminator->successors.size() != 1 ||
                predecessor_terminator->successors[0] != join) {
                shape_ok = false;
                break;
            }
            edge.value = dynamic_cast<const ir::Instruction*>(value);
            if (edge.value == nullptr) {
                shape_ok = false;
                break;
            }
            plan.dropped.push_back(edge.value);
            plan.edges.push_back(edge);
        }
        if (!shape_ok) {
            continue;
        }
        plans.push_back(std::move(plan));
    }

    // A plan commits only when every join it threads through also commits. When a
    // join is dropped, the 0/1 value it would have stored for a join successor no
    // longer executes, so that successor must be dropped too and this plan must
    // hold the constant seed that replaces the store. A predecessor that is a join
    // is not printed once dropped, so its edge has to be a constant as well.
    std::unordered_map<const ir::BasicBlock*, std::size_t> plan_index;
    for (std::size_t index = 0; index < plans.size(); ++index) {
        plan_index.emplace(plans[index].join, index);
    }
    std::unordered_set<const ir::BasicBlock*> dropped;
    for (const auto& plan : plans) {
        dropped.insert(plan.join);
    }
    // The block this join's decision reaches once every dropped join the edge
    // threads through has been resolved, or nothing when the chain cannot be
    // collapsed (a successor join that is not dropped, a cycle, or a seeded value
    // that is not the constant this plan holds).
    std::function<std::optional<const ir::BasicBlock*>(
        const ir::BasicBlock*, bool, std::unordered_set<const ir::BasicBlock*>&)>
        resolve;
    resolve = [&](const ir::BasicBlock* join, bool decision,
                  std::unordered_set<const ir::BasicBlock*>& visiting)
        -> std::optional<const ir::BasicBlock*> {
        const auto found = plan_index.find(join);
        if (found == plan_index.end() || dropped.count(join) == 0) {
            return std::nullopt;
        }
        if (!visiting.insert(join).second) {
            return std::nullopt;
        }
        const auto& plan = plans[found->second];
        const auto* successor = plan.targets[decision ? 0 : 1];
        if (successor == nullptr) {
            return std::nullopt;
        }
        // A successor that is a join candidate must be dropped as well: dropping
        // this join removes the store that would have given it its value, and the
        // only replacement is the constant this join seeds or the constant the
        // successor's phi incoming entry carries for this edge.
        if (join_candidates.count(successor) == 0) {
            return successor;
        }
        if (dropped.count(successor) == 0) {
            return std::nullopt;
        }
        std::optional<bool> received;
        const auto* successor_terminator = terminator_of(*successor);
        const auto* successor_condition =
            successor_terminator != nullptr &&
                    !successor_terminator->operands.empty()
                ? dynamic_cast<const ir::Instruction*>(
                      successor_terminator->operands[0])
                : nullptr;
        if (successor_condition != nullptr &&
            successor_condition->opcode == ir::Opcode::Phi) {
            for (const auto& incoming : successor_condition->incoming) {
                if (incoming.second != join || !incoming.first) {
                    continue;
                }
                if (const auto* constant =
                        dynamic_cast<const ir::ConstantInt*>(incoming.first)) {
                    if (is_i1(constant->type) &&
                        (constant->value == 0 || constant->value == 1)) {
                        received = constant->value != 0;
                    }
                }
                break;
            }
        }
        if (!received.has_value() && plan.chain_slot != nullptr &&
            plan.chain_join == successor) {
            received = plan.chain_constant_value != 0;
        }
        if (!received.has_value()) {
            return std::nullopt;
        }
        return resolve(successor, *received, visiting);
    };
    const auto plan_resolves = [&](const Plan& plan) {
        for (const bool decision : {false, true}) {
            std::unordered_set<const ir::BasicBlock*> visiting;
            if (!resolve(plan.join, decision, visiting)) {
                return false;
            }
        }
        return true;
    };
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& plan : plans) {
            if (dropped.count(plan.join) == 0) {
                continue;
            }
            bool valid = true;
            // A chain link's seeded store is only replaced when the join it seeds
            // is threaded; otherwise the store it drops has no successor.
            if (plan.chain_join != nullptr &&
                dropped.count(plan.chain_join) == 0) {
                valid = false;
            }
            for (const auto& edge : plan.edges) {
                if (!valid) {
                    break;
                }
                if (join_candidates.count(edge.predecessor) == 0) {
                    continue;
                }
                if (dropped.count(edge.predecessor) == 0 || !edge.constant) {
                    valid = false;
                }
            }
            if (valid) {
                valid = plan_resolves(plan);
            }
            if (!valid) {
                dropped.erase(plan.join);
                changed = true;
            }
        }
    }

    // Commit.
    for (const auto& plan : plans) {
        if (dropped.count(plan.join) == 0) {
            continue;
        }
        dropped_blocks_.insert(plan.join);
        for (const auto* instruction : plan.dropped) {
            if (instruction) {
                dropped_instructions_.insert(instruction);
            }
        }
        for (const auto& edge : plan.edges) {
            const auto* predecessor = edge.predecessor;
            // A dropped predecessor is not printed, so its branch has no site to
            // rewrite; the edges that enter it are handled by its own plan.
            if (join_candidates.count(predecessor) != 0) {
                continue;
            }
            const auto* terminator = terminator_of(*predecessor);
            if (terminator == nullptr) {
                continue;
            }
            if (edge.constant) {
                std::unordered_set<const ir::BasicBlock*> visiting;
                const auto target =
                    resolve(plan.join, edge.constant_value != 0, visiting);
                if (!target) {
                    continue;
                }
                if (terminator->opcode == ir::Opcode::Br) {
                    ThreadedBranch threaded;
                    threaded.jump_target = *target;
                    threaded_branches_.emplace(terminator, threaded);
                } else if (terminator->opcode == ir::Opcode::CondBr) {
                    std::size_t edge_index = terminator->successors.size();
                    for (std::size_t candidate = 0;
                         candidate < terminator->successors.size(); ++candidate) {
                        if (terminator->successors[candidate] == plan.join) {
                            edge_index = candidate;
                            break;
                        }
                    }
                    if (edge_index >= terminator->successors.size()) {
                        continue;
                    }
                    RedirectedBranch redirected;
                    (edge_index == 0 ? redirected.true_target
                                     : redirected.false_target) = *target;
                    redirected_branches_.emplace(terminator, redirected);
                }
                continue;
            }
            if (edge.value == nullptr) {
                continue;
            }
            std::unordered_set<const ir::BasicBlock*> visiting_true;
            std::unordered_set<const ir::BasicBlock*> visiting_false;
            const auto true_target = resolve(plan.join, true, visiting_true);
            const auto false_target = resolve(plan.join, false, visiting_false);
            if (!true_target || !false_target) {
                continue;
            }
            ThreadedBranch threaded;
            threaded.compare = edge.value;
            threaded.true_target = *true_target;
            threaded.false_target = *false_target;
            threaded_branches_.emplace(terminator, threaded);
        }
    }
}

std::vector<const ir::BasicBlock*> Kr32Backend::emitted_successors(
    const ir::Instruction& terminator) const {
    std::vector<const ir::BasicBlock*> successors;
    switch (terminator.opcode) {
    case ir::Opcode::Br: {
        const auto threaded = threaded_branches_.find(&terminator);
        if (threaded != threaded_branches_.end()) {
            if (threaded->second.compare != nullptr) {
                if (threaded->second.true_target != nullptr) {
                    successors.push_back(threaded->second.true_target);
                }
                if (threaded->second.false_target != nullptr) {
                    successors.push_back(threaded->second.false_target);
                }
            } else if (threaded->second.jump_target != nullptr) {
                successors.push_back(threaded->second.jump_target);
            }
            return successors;
        }
        if (!terminator.successors.empty() && terminator.successors[0] != nullptr) {
            successors.push_back(terminator.successors[0]);
        }
        return successors;
    }
    case ir::Opcode::CondBr: {
        if (terminator.successors.size() != 2) {
            return successors;
        }
        const ir::BasicBlock* true_target = terminator.successors[0];
        const ir::BasicBlock* false_target = terminator.successors[1];
        if (const auto redirected = redirected_branches_.find(&terminator);
            redirected != redirected_branches_.end()) {
            if (redirected->second.true_target != nullptr) {
                true_target = redirected->second.true_target;
            }
            if (redirected->second.false_target != nullptr) {
                false_target = redirected->second.false_target;
            }
        }
        if (true_target != nullptr) {
            successors.push_back(true_target);
        }
        if (false_target != nullptr && false_target != true_target) {
            successors.push_back(false_target);
        }
        return successors;
    }
    case ir::Opcode::Invoke:
        if (!terminator.successors.empty() && terminator.successors[0] != nullptr) {
            successors.push_back(terminator.successors[0]);
        }
        return successors;
    default:
        return successors;
    }
}

std::uint64_t Kr32Backend::layout_cost(
    const std::vector<const ir::BasicBlock*>& order) const {
    std::uint64_t cost = 0;
    for (std::size_t position = 0; position < order.size(); ++position) {
        const ir::BasicBlock* block = order[position];
        if (block == nullptr || dropped_blocks_.count(block) != 0 ||
            block->instructions.empty()) {
            continue;
        }
        const auto* terminator = block->instructions.back().get();
        if (terminator == nullptr || !ir::is_terminator(terminator->opcode)) {
            continue;
        }
        const ir::BasicBlock* following =
            position + 1 < order.size() ? order[position + 1] : nullptr;
        const auto successors = emitted_successors(*terminator);
        if (terminator->opcode == ir::Opcode::CondBr) {
            if (successors.size() != 2) {
                continue;
            }
            const bool falls_through =
                successors[0] == following || successors[1] == following;
            cost += falls_through ? 1 : 2;
        } else if (terminator->opcode == ir::Opcode::Br ||
                   terminator->opcode == ir::Opcode::Invoke) {
            if (!successors.empty() && successors[0] != following) {
                ++cost;
            }
        }
    }
    return cost;
}

void Kr32Backend::plan_block_layout(const ir::Function& function) const {
    block_layout_.clear();
    std::unordered_set<const ir::BasicBlock*> printed;
    for (const auto& block : function.blocks) {
        if (!block || dropped_blocks_.count(block.get()) != 0) {
            continue;
        }
        printed.insert(block.get());
    }
    if (printed.empty()) {
        return;
    }
    // The IR order: every printed block in function order. It is always valid and
    // is the layout the function keeps when the trace cannot save a branch.
    std::vector<const ir::BasicBlock*> ir_order;
    ir_order.reserve(printed.size());
    for (const auto& block : function.blocks) {
        if (block && printed.count(block.get()) != 0) {
            ir_order.push_back(block.get());
        }
    }
    // A loop-local `P` record is a half-open label range over the header and exit
    // blocks; a trace could put an unrelated block inside that range, where the
    // register the record names is not the variable's home. Those functions keep
    // the IR order, and the branch layout the emitter already applies still uses
    // that order's fall-through.
    if (loop_local_) {
        block_layout_ = std::move(ir_order);
        return;
    }
    std::unordered_map<const ir::BasicBlock*, std::size_t> index;
    for (std::size_t position = 0; position < function.blocks.size(); ++position) {
        if (function.blocks[position]) {
            index.emplace(function.blocks[position].get(), position);
        }
    }
    // The successors each block can reach once the plans are applied, limited to
    // the blocks that are printed.
    std::unordered_map<const ir::BasicBlock*, std::vector<const ir::BasicBlock*>>
        successors;
    for (const auto* block : printed) {
        std::vector<const ir::BasicBlock*> reachable;
        if (!block->instructions.empty()) {
            const auto* terminator = block->instructions.back().get();
            if (terminator != nullptr && ir::is_terminator(terminator->opcode)) {
                for (const auto* successor : emitted_successors(*terminator)) {
                    if (successor != nullptr && printed.count(successor) != 0) {
                        reachable.push_back(successor);
                    }
                }
            }
        }
        successors.emplace(block, std::move(reachable));
    }
    // How long a trace stays single-successor from `start`; a longer trace is the
    // better block to print next, because it is the one that can keep falling
    // through. Ties go to the earlier IR block so the output is deterministic and
    // stays close to the order the front end wrote.
    const auto chain_length = [&](const ir::BasicBlock* start,
                                  const std::unordered_set<const ir::BasicBlock*>& placed) {
        std::size_t length = 0;
        std::unordered_set<const ir::BasicBlock*> seen;
        const ir::BasicBlock* node = start;
        while (node != nullptr && length < 64 && seen.insert(node).second &&
               placed.count(node) == 0) {
            ++length;
            const auto found = successors.find(node);
            if (found == successors.end()) {
                break;
            }
            const ir::BasicBlock* only = nullptr;
            std::size_t unplaced = 0;
            for (const auto* candidate : found->second) {
                if (placed.count(candidate) != 0) {
                    continue;
                }
                only = candidate;
                ++unplaced;
            }
            if (unplaced != 1) {
                break;
            }
            node = only;
        }
        return length;
    };
    std::vector<const ir::BasicBlock*> trace;
    trace.reserve(printed.size());
    std::unordered_set<const ir::BasicBlock*> placed;
    const auto append_trace = [&](const ir::BasicBlock* start) {
        const ir::BasicBlock* node = start;
        while (node != nullptr && printed.count(node) != 0 &&
               placed.count(node) == 0) {
            trace.push_back(node);
            placed.insert(node);
            const auto found = successors.find(node);
            if (found == successors.end()) {
                return;
            }
            std::vector<const ir::BasicBlock*> candidates;
            for (const auto* candidate : found->second) {
                if (placed.count(candidate) == 0) {
                    candidates.push_back(candidate);
                }
            }
            if (candidates.empty()) {
                return;
            }
            if (candidates.size() > 1) {
                std::stable_sort(
                    candidates.begin(), candidates.end(),
                    [&](const ir::BasicBlock* left, const ir::BasicBlock* right) {
                        const auto left_length = chain_length(left, placed);
                        const auto right_length = chain_length(right, placed);
                        if (left_length != right_length) {
                            return left_length > right_length;
                        }
                        return index[left] < index[right];
                    });
            }
            node = candidates.front();
        }
    };
    // The prologue falls into the entry block, so it stays first.
    if (!function.blocks.empty() && function.blocks[0] &&
        printed.count(function.blocks[0].get()) != 0) {
        append_trace(function.blocks[0].get());
    }
    for (const auto* block : ir_order) {
        if (placed.count(block) == 0) {
            append_trace(block);
        }
    }
    // The IR order is the baseline: a trace that saves no branch instruction is
    // discarded, so this pass only changes a function whose text gets smaller.
    if (layout_cost(trace) < layout_cost(ir_order)) {
        block_layout_ = std::move(trace);
    } else {
        block_layout_ = std::move(ir_order);
    }
}

void Kr32Backend::emit_instruction(std::string& out, const ir::Function& function,
                                   const FrameLayout& layout,
                                   const ir::Instruction& instruction,
                                   const ir::BasicBlock* following_block) const {
    // The frame slot a pointer names directly, when the value is an alloca in
    // this function. Used to fold a load or store into an addressing mode.
    const auto frame_object =
        [&](const ir::Value* value) -> std::optional<std::uint32_t> {
        const auto* pointer = dynamic_cast<const ir::Instruction*>(value);
        if (!pointer || pointer->opcode != ir::Opcode::Alloca) {
            return std::nullopt;
        }
        const auto found = layout.alloca_offsets.find(pointer);
        if (found == layout.alloca_offsets.end()) {
            return std::nullopt;
        }
        return found->second;
    };
    const auto binary_instruction = [&](std::string_view mnemonic, bool commutative) {
        if (is_wide(instruction.operands[0]->type)) {
            emit_wide_binary(out, function, layout, instruction);
            return;
        }
        // A literal operand travels in the instruction rather than through a
        // register. Reversing the operands of a commutative op puts the literal
        // in that position; the value the instruction computes is unchanged.
        const auto* right_literal = inline_literal(instruction.operands[1]);
        const auto* left_literal =
            commutative ? inline_literal(instruction.operands[0]) : nullptr;
        const ir::Value* register_operand = right_literal ? instruction.operands[0]
                                            : left_literal ? instruction.operands[1]
                                                           : instruction.operands[0];
        const auto* literal = right_literal ? right_literal : left_literal;
        // Writing the allocated register directly is what saves a move; going
        // through R0 and copying afterwards leaves the count unchanged.
        const auto destination = result_register(instruction);
        load_value(out, function, layout, register_operand, "R0");
        const auto opcode = machine::mnemonic_to_opcode(mnemonic);
        if (literal) {
            if (opcode) {
                emit_binary(out, *opcode, register_from_name(destination),
                            machine::Operand::physical(0),
                            machine::Operand::immediate(literal->value));
            } else {
                out += "        " + std::string(mnemonic) + " " + destination + ", R0, #" +
                        std::to_string(literal->value) + "\n";
            }
        } else {
            load_value(out, function, layout, instruction.operands[1], "R1");
            if (opcode) {
                emit_binary(out, *opcode, register_from_name(destination),
                            machine::Operand::physical(0),
                            machine::Operand::physical(1));
            } else {
                out += "        " + std::string(mnemonic) + " " + destination + ", R0, R1\n";
            }
        }
        store_value(out, function, layout, instruction, destination);
    };
    // Emits the compare for an integer comparison and returns the predicate the
    // branch must test. The inline form may have rewritten the predicate to its
    // equivalent neighbouring one, so both call sites branch on the returned
    // value rather than on the IR's stored predicate.
    const auto emit_integer_compare = [&](const ir::Instruction& compare) {
        const auto left =
            compare_operand(out, function, layout, compare.operands[0], 0);
        if (const auto literal =
                inline_compare(compare.icmp_predicate, compare.operands[1])) {
            emit_compare(out, left, machine::Operand::immediate(literal->literal));
            return literal->predicate;
        }
        const auto right =
            compare_operand(out, function, layout, compare.operands[1], 1);
        emit_compare(out, left, right);
        return compare.icmp_predicate;
    };

    switch (instruction.opcode) {
    case ir::Opcode::FAdd: {
        load_fp(out, function, layout, instruction.operands[0], "F0");
        load_fp(out, function, layout, instruction.operands[1], "F1");
        const auto single = instruction.operands[0]->type->bits == 32;
        emit_binary(out,
                    single ? machine::Opcode::FAddSingle : machine::Opcode::FAddDouble,
                    machine::Operand::float_register(0), machine::Operand::float_register(0),
                    machine::Operand::float_register(1));
        store_fp(out, function, layout, instruction, "F0");
        break;
    }
    case ir::Opcode::FSub: {
        load_fp(out, function, layout, instruction.operands[0], "F0");
        load_fp(out, function, layout, instruction.operands[1], "F1");
        const auto single = instruction.operands[0]->type->bits == 32;
        emit_binary(out,
                    single ? machine::Opcode::FSubSingle : machine::Opcode::FSubDouble,
                    machine::Operand::float_register(0), machine::Operand::float_register(0),
                    machine::Operand::float_register(1));
        store_fp(out, function, layout, instruction, "F0");
        break;
    }
    case ir::Opcode::FMul: {
        load_fp(out, function, layout, instruction.operands[0], "F0");
        load_fp(out, function, layout, instruction.operands[1], "F1");
        const auto single = instruction.operands[0]->type->bits == 32;
        emit_binary(out,
                    single ? machine::Opcode::FMulSingle : machine::Opcode::FMulDouble,
                    machine::Operand::float_register(0), machine::Operand::float_register(0),
                    machine::Operand::float_register(1));
        store_fp(out, function, layout, instruction, "F0");
        break;
    }
    case ir::Opcode::FDiv: {
        load_fp(out, function, layout, instruction.operands[0], "F0");
        load_fp(out, function, layout, instruction.operands[1], "F1");
        const auto single = instruction.operands[0]->type->bits == 32;
        emit_binary(out,
                    single ? machine::Opcode::FDivSingle : machine::Opcode::FDivDouble,
                    machine::Operand::float_register(0), machine::Operand::float_register(0),
                    machine::Operand::float_register(1));
        store_fp(out, function, layout, instruction, "F0");
        break;
    }
    case ir::Opcode::FCmp:
        load_fp(out, function, layout, instruction.operands[0], "F0");
        load_fp(out, function, layout, instruction.operands[1], "F1");
        {
        const auto suffix =
            std::string(instruction.operands[0]->type->bits == 32 ? "S" : "D");
        const auto single = instruction.operands[0]->type->bits == 32;
        const auto compare = [&](machine::Opcode double_form, machine::Opcode single_form,
                                 int left, int right) {
            emit_binary(out, single ? single_form : double_form,
                        machine::Operand::physical(0),
                        machine::Operand::float_register(left),
                        machine::Operand::float_register(right));
        };
        const auto invert = [&]() {
            emit_binary(out, machine::Opcode::Xor, machine::Operand::physical(0),
                        machine::Operand::physical(0), machine::Operand::immediate(1));
        };
        switch (instruction.fcmp_predicate) {
        case ir::FCmpPredicate::Oeq:
            compare(machine::Opcode::FCompareEqual, machine::Opcode::FCompareEqualSingle, 0,
                    1);
            break;
        case ir::FCmpPredicate::One:
            compare(machine::Opcode::FCompareEqual, machine::Opcode::FCompareEqualSingle, 0,
                    1);
            invert();
            break;
        case ir::FCmpPredicate::Olt:
            compare(machine::Opcode::FCompareLess, machine::Opcode::FCompareLessSingle, 0, 1);
            break;
        case ir::FCmpPredicate::Ole:
            compare(machine::Opcode::FCompareLessOrEqual,
                    machine::Opcode::FCompareLessOrEqualSingle, 0, 1);
            break;
        case ir::FCmpPredicate::Ogt:
            compare(machine::Opcode::FCompareLess, machine::Opcode::FCompareLessSingle, 1, 0);
            break;
        case ir::FCmpPredicate::Oge:
            compare(machine::Opcode::FCompareLessOrEqual,
                    machine::Opcode::FCompareLessOrEqualSingle, 1, 0);
            break;
        case ir::FCmpPredicate::Ord:
            compare(machine::Opcode::FCompareEqual, machine::Opcode::FCompareEqualSingle, 0,
                    0);
            break;
        case ir::FCmpPredicate::Uno:
            compare(machine::Opcode::FCompareEqual, machine::Opcode::FCompareEqualSingle, 0,
                    0);
            invert();
            break;
        case ir::FCmpPredicate::False:
            emit_move(out, machine::Operand::physical(0), machine::Operand::immediate(0));
            break;
        case ir::FCmpPredicate::True:
            emit_move(out, machine::Operand::physical(0), machine::Operand::immediate(1));
            break;
        }
        static_cast<void>(suffix);
        }
        store_value(out, function, layout, instruction, "R0");
        break;
    case ir::Opcode::Add:
        binary_instruction("ADD", true);
        break;
    case ir::Opcode::Sub:
        binary_instruction("SUB", false);
        break;
    case ir::Opcode::Mul:
        binary_instruction("MUL", true);
        break;
    case ir::Opcode::SDiv:
        binary_instruction("DIVS", false);
        break;
    case ir::Opcode::UDiv:
        binary_instruction("DIV", false);
        break;
    case ir::Opcode::SRem:
        binary_instruction("MODS", false);
        break;
    case ir::Opcode::URem:
        binary_instruction("MOD", false);
        break;
    case ir::Opcode::And:
        binary_instruction("AND", true);
        break;
    case ir::Opcode::Or:
        binary_instruction("OR", true);
        break;
    case ir::Opcode::Xor:
        binary_instruction("XOR", true);
        break;
    case ir::Opcode::Shl:
        binary_instruction("SHL", false);
        break;
    case ir::Opcode::LShr:
        binary_instruction("SHR", false);
        break;
    case ir::Opcode::AShr:
        binary_instruction("SAR", false);
        break;
    case ir::Opcode::Alloca: {
        const auto object = layout.alloca_offsets.find(&instruction);
        if (object == layout.alloca_offsets.end()) {
            fail("KR32: alloca has no frame layout");
            return;
        }
        {
            machine::Instruction lea;
            lea.opcode = machine::Opcode::Lea;
            lea.operands = {machine::Operand::physical(0),
                            machine::Operand::frame_offset(object->second)};
            emit_machine(out, lea);
        }
        store_value(out, function, layout, instruction, "R0");
        break;
    }
    case ir::Opcode::VaStart: {
        // The caller stores fixed integer words that overflow R0-R3 in its
        // outgoing area at frame_size + 8, and the variadic slots follow the
        // last fixed word. Point va_list at the first variadic slot rather than
        // at the first fixed stack word.
        std::size_t fixed_integer_words = 0;
        for (const auto& parameter : function.parameters) {
            if (!parameter || ir::is_float(parameter->type)) {
                continue;
            }
            if (parameter->type &&
                parameter->type->kind == ir::TypeKind::Struct) {
                std::string size_error;
                const auto size = size_of(parameter->type, size_error);
                if (size_error.empty()) {
                    fixed_integer_words += (size + 3) / 4;
                }
            } else {
                fixed_integer_words += is_wide(parameter->type) ? 2 : 1;
            }
        }
        const std::size_t fixed_stack_words =
            fixed_integer_words > 4 ? fixed_integer_words - 4 : 0;
        emit_lea(out, machine::Operand::physical(0),
                 machine::Operand::frame_offset(layout.frame_size + 8 +
                                                fixed_stack_words * 4));
        store_value(out, function, layout, instruction, "R0");
        break;
    }
    case ir::Opcode::Load: {
        // A pointer that names a frame slot addresses it directly, so the load
        // is an addressing mode rather than a LEA followed by an indirect load.
        const bool scalar_result =
            !is_wide(instruction.type) && !ir::is_float(instruction.type) &&
            !(instruction.type && instruction.type->kind == ir::TypeKind::Struct);
        if (scalar_result) {
            if (const auto plan = folded_accesses_.find(&instruction);
                plan != folded_accesses_.end()) {
                const ir::Value* base = plan->second.base;
                const std::int32_t offset = plan->second.offset;
                const auto* base_instruction =
                    dynamic_cast<const ir::Instruction*>(base);
                const auto address_for = [&](std::string_view reg) {
                    const std::string name(reg);
                    if (offset == 0) {
                        return machine::Operand::bare_address(name);
                    }
                    return machine::Operand::address(name, offset);
                };
                if (base_instruction != nullptr &&
                    base_instruction->opcode == ir::Opcode::Alloca) {
                    const auto object = layout.alloca_offsets.find(base_instruction);
                    if (object == layout.alloca_offsets.end()) {
                        fail("KR32: folded address base has no frame slot");
                        break;
                    }
                    const auto combined = static_cast<std::int32_t>(
                        static_cast<std::uint32_t>(object->second) +
                        static_cast<std::uint32_t>(offset));
                    const auto destination = result_register(instruction);
                    emit_load_opcode(out, load_opcode(instruction.type),
                                     register_from_name(destination),
                                     machine::Operand::frame_offset(combined));
                    store_value(out, function, layout, instruction, destination);
                    break;
                }
                if (base_instruction != nullptr) {
                    const auto allocated = allocated_registers_.find(base_instruction);
                    if (allocated != allocated_registers_.end() &&
                        is_address_base_register(allocated->second)) {
                        const auto destination = result_register(instruction);
                        emit_load_opcode(out, load_opcode(instruction.type),
                                         register_from_name(destination),
                                         address_for(register_name(allocated->second)));
                        store_value(out, function, layout, instruction, destination);
                        break;
                    }
                }
                const auto destination = result_register(instruction);
                const std::string scratch = destination == "R0" ? "R1" : "R0";
                load_value(out, function, layout, base, scratch);
                emit_load_opcode(out, load_opcode(instruction.type),
                                 register_from_name(destination), address_for(scratch));
                store_value(out, function, layout, instruction, destination);
                break;
            }
        }
        if (const auto object = frame_object(instruction.operands[0]);
            object && scalar_result) {
            const auto destination = result_register(instruction);
            emit_load_opcode(out, load_opcode(instruction.type),
                             register_from_name(destination),
                             machine::Operand::frame_offset(*object));
            store_value(out, function, layout, instruction, destination);
            break;
        }
        load_value(out, function, layout, instruction.operands[0], "R0");
        if (is_wide(instruction.type)) {
            out += "        LOAD R1, [R0 + 4]\n";
            out += "        LOAD R0, [R0]\n";
            store_value(out, function, layout, instruction, "R0");
        } else if (ir::is_float(instruction.type)) {
            emit_load_opcode(out,
                             instruction.type->bits == 32 ? "FLOAD.W" : "FLOAD.D",
                             machine::Operand::float_register(0),
                             machine::Operand::bare_address("R0"));
            store_fp(out, function, layout, instruction, "F0");
        } else if (instruction.type &&
                   instruction.type->kind == ir::TypeKind::Struct) {
            std::string size_error;
            const auto size = size_of(instruction.type, size_error);
            const auto slot = layout.slots.find(&instruction);
            if (!size_error.empty() || slot == layout.slots.end()) {
                fail("KR32: aggregate load unavailable");
                break;
            }
            emit_move(out, machine::Operand::physical(1), machine::Operand::physical(0));
            emit_aggregate_copy(
                out, machine::Operand::frame_offset(slot->second),
                machine::Operand::address("R1", 0), size);
        } else {
            // The address is in R0 and the result may go straight to its own
            // register, which is one instruction either way to compute and one
            // fewer to place.
            const auto destination = result_register(instruction);
            emit_load_opcode(out, load_opcode(instruction.type),
                             register_from_name(destination),
                             machine::Operand::bare_address("R0"));
            store_value(out, function, layout, instruction, destination);
        }
        break;
    }
    case ir::Opcode::Store:
        if (const auto plan = folded_accesses_.find(&instruction);
            plan != folded_accesses_.end()) {
            const ir::Value* base = plan->second.base;
            const std::int32_t offset = plan->second.offset;
            const auto* base_instruction =
                dynamic_cast<const ir::Instruction*>(base);
            const auto address_for = [&](std::string_view reg) {
                const std::string name(reg);
                if (offset == 0) {
                    return machine::Operand::bare_address(name);
                }
                return machine::Operand::address(name, offset);
            };
            const auto mnemonic = store_opcode(instruction.operands[0]->type);
            if (base_instruction != nullptr &&
                base_instruction->opcode == ir::Opcode::Alloca) {
                const auto object = layout.alloca_offsets.find(base_instruction);
                if (object == layout.alloca_offsets.end()) {
                    fail("KR32: folded address base has no frame slot");
                    break;
                }
                const auto combined = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(object->second) +
                    static_cast<std::uint32_t>(offset));
                load_value(out, function, layout, instruction.operands[0], "R0");
                emit_store_opcode(out, mnemonic,
                                  machine::Operand::frame_offset(combined),
                                  machine::Operand::physical(0));
                break;
            }
            if (base_instruction != nullptr) {
                const auto allocated = allocated_registers_.find(base_instruction);
                if (allocated != allocated_registers_.end() &&
                    is_address_base_register(allocated->second)) {
                    load_value(out, function, layout, instruction.operands[0], "R0");
                    emit_store_opcode(out, mnemonic,
                                      address_for(register_name(allocated->second)),
                                      machine::Operand::physical(0));
                    break;
                }
            }
            load_value(out, function, layout, instruction.operands[0], "R0");
            load_value(out, function, layout, base, "R1");
            emit_store_opcode(out, mnemonic, address_for("R1"),
                              machine::Operand::physical(0));
            break;
        }
        if (ir::is_float(instruction.operands[0]->type)) {
            load_fp(out, function, layout, instruction.operands[0], "F0");
            load_value(out, function, layout, instruction.operands[1], "R1");
            out += "        " +
                   std::string(instruction.operands[0]->type->bits == 32 ? "FSTORE.W"
                                                                         : "FSTORE.D") +
                   " [R1], F0\n";
        } else if (instruction.operands[0]->type &&
                   instruction.operands[0]->type->kind == ir::TypeKind::Struct) {
            const auto* source = instruction.operands[0];
            const auto slot = layout.slots.find(source);
            std::string size_error;
            const auto size = size_of(source->type, size_error);
            if (!size_error.empty() || slot == layout.slots.end()) {
                fail("KR32: aggregate store unavailable");
                break;
            }
            load_value(out, function, layout, instruction.operands[1], "R1");
            emit_aggregate_copy(
                out, machine::Operand::address("R1", 0),
                machine::Operand::frame_offset(slot->second), size);
        } else if (is_wide(instruction.operands[0]->type)) {
            load_wide(out, function, layout, instruction.operands[0]);
            load_value(out, function, layout, instruction.operands[1], "R2");
            emit_store(out, machine::Operand::bare_address("R2"),
                       machine::Operand::physical(0));
            emit_store(out, machine::Operand::address("R2", 4),
                       machine::Operand::physical(1));
        } else if (const auto object = frame_object(instruction.operands[1]); object) {
            // Storing through a frame slot is an addressing mode too.
            load_value(out, function, layout, instruction.operands[0], "R0");
            emit_store_opcode(out, store_opcode(instruction.operands[0]->type),
                              machine::Operand::frame_offset(*object),
                              machine::Operand::physical(0));
        } else {
            const auto* address =
                dynamic_cast<const ir::Instruction*>(instruction.operands[1]);
            const auto address_register =
                address == nullptr ? std::string("R1") : result_register(*address);
            if (address != nullptr && address_register != "R0") {
                // The address already lives in a register the value load does
                // not touch, so store through it instead of copying to R1.
                load_value(out, function, layout, instruction.operands[0], "R0");
                emit_store_opcode(out, store_opcode(instruction.operands[0]->type),
                                  machine::Operand::bare_address(address_register),
                                  machine::Operand::physical(0));
            } else {
                load_value(out, function, layout, instruction.operands[0], "R0");
                load_value(out, function, layout, instruction.operands[1], "R1");
                emit_store_opcode(out, store_opcode(instruction.operands[0]->type),
                                  machine::Operand::bare_address("R1"),
                                  machine::Operand::physical(0));
            }
        }
        break;
    case ir::Opcode::GetElementPtr: {
        // The address is computed in the register the result belongs in, so an
        // allocated address costs no move at the end of the chain.
        const auto destination = result_register(instruction);
        const ir::Value* base_value = instruction.operands[0];
        while (const auto* cast =
                   dynamic_cast<const ir::Instruction*>(base_value)) {
            if (elided_casts_.count(cast) == 0 || cast->operands.empty()) {
                break;
            }
            base_value = cast->operands[0];
        }
        // When the base is a frame object its address is `[R7 + d]`, so a constant
        // byte offset accumulated before any variable index folds into that
        // displacement: one LEA in place of LEA + ADD. Both instructions compute the
        // address at the target's 32-bit width, and the assembler reaches the same
        // displacement extension word either way, so the folded address is the same
        // address the pair produced.
        std::optional<std::uint32_t> frame_base;
        if (const auto* base =
                dynamic_cast<const ir::Instruction*>(base_value);
            base != nullptr && base->opcode == ir::Opcode::Alloca) {
            const auto found = layout.alloca_offsets.find(base);
            if (found != layout.alloca_offsets.end()) {
                frame_base = found->second;
            }
        }
        ir::TypePtr current = instruction.source_type;
        // A constant index or member offset is a byte displacement the address
        // register can take directly, so the offset accumulates here and leaves
        // as one LEA (frame base) or one ADD. A term that overflows the signed
        // 32-bit displacement range is not folded: it takes the dynamic index
        // path (materialise the constant, then machine MUL/ADD) so the address
        // calculation is the machine's wrapping 32-bit arithmetic instead of a
        // host 64-bit product cast to 32 bits (M-27).
        std::int64_t pending = 0;
        bool base_loaded = false;
        const auto load_base = [&]() {
            if (base_loaded) {
                return;
            }
            if (frame_base) {
                emit_lea(out, register_from_name(destination),
                         machine::Operand::frame_offset(*frame_base));
            } else {
                load_value(out, function, layout, base_value, destination);
            }
            base_loaded = true;
        };
        const auto flush_pending = [&]() {
            if (pending == 0) {
                return;
            }
            if (frame_base && !base_loaded) {
                // The accumulated offset is the base's displacement. Only the low
                // 32 bits reach the instruction, which is why the sum is taken at
                // that width, exactly as the ADD immediate was.
                const auto folded =
                    static_cast<std::int32_t>(static_cast<std::uint32_t>(*frame_base) +
                                              static_cast<std::uint32_t>(pending));
                emit_lea(out, register_from_name(destination),
                         machine::Operand::frame_offset(folded));
                base_loaded = true;
                pending = 0;
                return;
            }
            load_base();
            emit_binary(out, machine::Opcode::Add, register_from_name(destination),
                        register_from_name(destination),
                        machine::Operand::immediate(static_cast<std::int32_t>(
                            static_cast<std::uint32_t>(pending))));
            pending = 0;
        };
        for (std::size_t index = 1; index < instruction.operands.size(); ++index) {
            std::string error;
            std::uint64_t stride = 1;
            if (current && (current->kind == ir::TypeKind::Struct ||
                            current->kind == ir::TypeKind::Union) &&
                index > 1) {
                const auto* constant =
                    dynamic_cast<const ir::ConstantInt*>(instruction.operands[index]);
                if (!constant || constant->value < 0 ||
                    static_cast<std::size_t>(constant->value) >= current->fields.size()) {
                    fail("KR32: invalid aggregate member index");
                    return;
                }
                std::uint64_t offset = 0;
                if (current->kind == ir::TypeKind::Struct) {
                    if (current->has_explicit_layout()) {
                        offset = current->field_offsets[static_cast<std::size_t>(
                            constant->value)];
                    } else {
                        std::uint64_t alignment = 1;
                        for (std::int64_t field = 0; field < constant->value; ++field) {
                            const auto field_alignment = align_of(
                                current->fields[static_cast<std::size_t>(field)]);
                            alignment = std::max(alignment, field_alignment);
                            offset = (offset + field_alignment - 1) / field_alignment *
                                     field_alignment;
                            offset += size_of(
                                current->fields[static_cast<std::size_t>(field)],
                                error);
                        }
                        const auto field_alignment = align_of(
                            current->fields[static_cast<std::size_t>(constant->value)]);
                        offset = (offset + field_alignment - 1) / field_alignment *
                                 field_alignment;
                    }
                }
                if (!error.empty()) {
                    fail("KR32: " + error);
                    return;
                }
                if (offset > static_cast<std::uint64_t>(kGepDisplacementLimit) ||
                    pending > kGepDisplacementLimit - static_cast<std::int64_t>(offset)) {
                    fail("KR32: constant aggregate member offset overflows the 32-bit "
                         "displacement range");
                    return;
                }
                current = current->fields[static_cast<std::size_t>(constant->value)];
                pending += static_cast<std::int64_t>(offset);
                continue;
            }
            if (index == 1) {
                stride = size_of(current, error);
            } else if (current && current->kind == ir::TypeKind::Array) {
                current = current->element;
                stride = size_of(current, error);
            } else if (current && current->kind == ir::TypeKind::Pointer) {
                current = current->element;
                stride = size_of(current, error);
            }
            if (!error.empty()) {
                fail("KR32: " + error);
                return;
            }
            if (const auto* constant =
                    dynamic_cast<const ir::ConstantInt*>(instruction.operands[index])) {
                const auto term = scaled_gep_offset(*constant, stride);
                if (term) {
                    const auto total = pending + static_cast<std::int64_t>(*term);
                    if (total <= kGepDisplacementLimit &&
                        total >= -kGepDisplacementLimit) {
                        pending = total;
                        continue;
                    }
                    // The term is small enough to hold, but adding it to the
                    // accumulated offset is not: fold what we have and start a
                    // fresh displacement. Both additions wrap at 32 bits.
                    flush_pending();
                    pending = static_cast<std::int64_t>(*term);
                    continue;
                }
                // The scaled index overflows/does not fit: emit it as a
                // dynamic index through the machine MUL/ADD path.
            }
            flush_pending();
            load_base();
            load_low_word(out, function, layout, instruction.operands[index], "R1");
            if (stride != 1) {
                emit_binary(out, machine::Opcode::Mul, machine::Operand::physical(1),
                            machine::Operand::physical(1),
                            machine::Operand::immediate(static_cast<std::int64_t>(stride)));
            }
            emit_binary(out, machine::Opcode::Add, register_from_name(destination),
                        register_from_name(destination), machine::Operand::physical(1));
        }
        flush_pending();
        load_base();
        store_value(out, function, layout, instruction, destination);
        break;
    }
    case ir::Opcode::ICmp: {
        if (is_wide(instruction.operands[0]->type)) {
            emit_wide_icmp(out, function, layout, instruction);
            break;
        }
        const auto predicate = emit_integer_compare(instruction);
        const auto serial = compare_label_counter_++;
        const auto done_label = ".L" + function.name + ".icmp." +
                                std::to_string(serial) + ".done";
        // The 0/1 result is this instruction's value, so it still materialises; the
        // predicate's own branch jumps over the 0 and falls into the done label,
        // which is one branch where the two-branch diamond was two.
        if (const auto opcode =
                machine::mnemonic_to_opcode(condition_for(predicate))) {
            emit_move(out, machine::Operand::physical(2),
                      machine::Operand::immediate(1));
            emit_jump(out, *opcode, done_label);
            emit_move(out, machine::Operand::physical(2),
                      machine::Operand::immediate(0));
            out += done_label + ":\n";
        } else {
            emit_move(out, machine::Operand::physical(2),
                      machine::Operand::immediate(0));
            const auto true_label = ".L" + function.name + ".icmp." +
                                    std::to_string(serial) + ".true";
            out += "        " + condition_for(predicate) + " " + true_label +
                   "\n";
            emit_jump(out, machine::Opcode::Jump, done_label);
            out += true_label + ":\n";
            emit_move(out, machine::Operand::physical(2),
                      machine::Operand::immediate(1));
            out += done_label + ":\n";
        }
        store_value(out, function, layout, instruction, "R2");
        break;
    }
    case ir::Opcode::Br: {
        // A branch whose successor was a boolean join the plan removed now carries
        // the comparison itself, or falls through/jumps to the arm the stored
        // constant selected.
        const auto replacement = threaded_branches_.find(&instruction);
        if (replacement == threaded_branches_.end()) {
            emit_jump(out, machine::Opcode::Jump,
                      block_label(function, *instruction.successors.front()));
            break;
        }
        const auto& threaded = replacement->second;
        if (threaded.compare != nullptr) {
            const auto predicate = emit_integer_compare(*threaded.compare);
            emit_conditional_branch(
                out, condition_for(predicate), condition_for(inverted_predicate(predicate)),
                block_label(function, *threaded.true_target),
                block_label(function, *threaded.false_target),
                threaded.true_target == following_block,
                threaded.false_target == following_block);
        } else if (threaded.jump_target != following_block) {
            // A jump into the block printed next is a fall-through; emitting it
            // would only be removed again by the peephole.
            emit_jump(out, machine::Opcode::Jump,
                      block_label(function, *threaded.jump_target));
        }
        break;
    }
    case ir::Opcode::CondBr: {
        // A conditional branch can test the other successor and fall through
        // instead of jumping over it, which removes the unconditional second branch
        // (audit: build/audits/kr32.md §3). `successors[0]` is the true edge and
        // `successors[1]` the false edge (IRBuilder::create_cond_br), so the polarity
        // only selects which edge a single branch names; successor order and the
        // edges themselves do not change. `following_block` comes from
        // `plan_block_layout`, which reorders the printed blocks to make one of the
        // two successors next wherever that saves a branch.
        // A branch whose edge went to a removed boolean join names that join's
        // successor instead, which is the decision the edge now makes.
        const ir::BasicBlock* true_successor = instruction.successors[0];
        const ir::BasicBlock* false_successor = instruction.successors[1];
        if (const auto redirected = redirected_branches_.find(&instruction);
            redirected != redirected_branches_.end()) {
            if (redirected->second.true_target != nullptr) {
                true_successor = redirected->second.true_target;
            }
            if (redirected->second.false_target != nullptr) {
                false_successor = redirected->second.false_target;
            }
        }
        const bool true_falls_through =
            instruction.successors.size() == 2 && true_successor == following_block;
        const bool false_falls_through =
            instruction.successors.size() == 2 && false_successor == following_block;
        if (is_wide(instruction.operands[0]->type)) {
            load_wide(out, function, layout, instruction.operands[0]);
            emit_binary(out, machine::Opcode::Or, machine::Operand::physical(0),
                        machine::Operand::physical(0), machine::Operand::physical(1));
            emit_compare(out, machine::Operand::physical(0), machine::Operand::immediate(0));
            emit_conditional_branch(out, "JNZ", "JZ",
                                    block_label(function, *true_successor),
                                    block_label(function, *false_successor),
                                    true_falls_through, false_falls_through);
            break;
        }
        if (const auto* condition =
                dynamic_cast<const ir::Instruction*>(instruction.operands[0]);
            condition && folded_conditions_.count(condition) != 0) {
            const auto predicate = emit_integer_compare(*condition);
            emit_conditional_branch(out, condition_for(predicate),
                                    condition_for(inverted_predicate(predicate)),
                                    block_label(function, *true_successor),
                                    block_label(function, *false_successor),
                                    true_falls_through, false_falls_through);
            break;
        }
        const auto branch_value =
            compare_operand(out, function, layout, instruction.operands[0], 0);
        emit_compare(out, branch_value, machine::Operand::immediate(0));
        emit_conditional_branch(out, "JNZ", "JZ",
                                block_label(function, *true_successor),
                                block_label(function, *false_successor),
                                true_falls_through, false_falls_through);
        break;
    }
    case ir::Opcode::Ret:
        if (!instruction.operands.empty()) {
            if (ir::is_float(instruction.operands[0]->type)) {
                load_fp(out, function, layout, instruction.operands[0], "F0");
            } else if (instruction.operands[0]->type &&
                       instruction.operands[0]->type->kind ==
                           ir::TypeKind::Struct) {
                const auto* value = instruction.operands[0];
                const auto slot = layout.slots.find(value);
                std::string size_error;
                const auto size = size_of(value->type, size_error);
                if (!size_error.empty() || slot == layout.slots.end()) {
                    fail("KR32: aggregate return unavailable");
                } else if (is_memory_class_return(value->type)) {
                    if (!layout.has_return_pointer) {
                        fail("KR32: memory-class return has no destination pointer");
                    } else {
                        out += "        LOAD R1, [R7 + " +
                               std::to_string(layout.return_pointer) + "]\n";
                        emit_aggregate_copy(
                            out, machine::Operand::address("R1", 0),
                            machine::Operand::frame_offset(slot->second), size);
                    }
                } else {
                    const auto words = (size + 3) / 4;
                    if (words > 2) {
                        fail("KR32: aggregate return unavailable");
                    } else {
                        emit_aggregate_register_load(out, slot->second, 0, size, 2);
                    }
                }
            } else {
                load_value(out, function, layout, instruction.operands[0], "R0");
            }
        }
        emit_jump(out, machine::Opcode::Jump, ".L" + function.name + ".ret");
        break;
    case ir::Opcode::Call:
    case ir::Opcode::Invoke: {
        auto callee_type = instruction.operands[0]->type;
        if (callee_type && callee_type->kind == ir::TypeKind::Pointer) {
            callee_type = callee_type->element;
        }
        if (!callee_type || callee_type->kind != ir::TypeKind::Function) {
            fail("KR32: invalid call target");
            return;
        }
        const auto fixed = callee_type->parameters.size();
        const auto total = instruction.operands.size() - 1;
        std::size_t fixed_integer_arguments = 0;
        for (const auto& parameter : callee_type->parameters) {
            if (!parameter || ir::is_float(parameter)) {
                continue;
            }
            if (parameter->kind == ir::TypeKind::Struct) {
                std::string size_error;
                const auto size = size_of(parameter, size_error);
                if (size_error.empty()) {
                    fixed_integer_arguments += (size + 3) / 4;
                }
            } else {
                fixed_integer_arguments += is_wide(parameter) ? 2 : 1;
            }
        }
        const std::size_t fixed_stack_words =
            fixed_integer_arguments > 4 ? fixed_integer_arguments - 4 : 0;
        for (std::size_t index = fixed; index < total; ++index) {
            const auto* argument = instruction.operands[index + 1];
            const auto offset = static_cast<std::uint32_t>(
                fixed_stack_words * 4 + (index - fixed) * 8);
            if (argument->type && ir::is_float(argument->type)) {
                load_fp(out, function, layout, argument, "F0");
                out += "        FSTORE.D [R7 + " + std::to_string(offset) + "], F0\n";
            } else if (argument->type && is_wide(argument->type)) {
                load_wide(out, function, layout, argument);
                emit_store(out, machine::Operand::frame_offset(offset),
                           machine::Operand::physical(0));
                emit_store(out, machine::Operand::frame_offset(offset + 4),
                           machine::Operand::physical(1));
            } else {
                load_value(out, function, layout, argument, "R0");
                emit_store(out, machine::Operand::frame_offset(offset),
                           machine::Operand::physical(0));
                emit_move(out, machine::Operand::physical(0),
                          machine::Operand::immediate(0));
                emit_store(out, machine::Operand::frame_offset(offset + 4),
                           machine::Operand::physical(0));
            }
        }
        std::size_t integer_index = 0;
        std::size_t fp_index = 0;
        for (std::size_t index = 0; index < fixed; ++index) {
            const auto* argument = instruction.operands[index + 1];
            if (argument->type && ir::is_float(argument->type)) {
                load_fp(out, function, layout, argument,
                        "F" + std::to_string(fp_index++));
            }
        }
        for (std::size_t index = 0; index < fixed; ++index) {
            const auto* argument = instruction.operands[index + 1];
            if (argument->type && ir::is_float(argument->type)) {
                continue;
            }
            if (argument->type &&
                argument->type->kind == ir::TypeKind::Struct) {
                const auto slot = layout.slots.find(argument);
                std::string size_error;
                const auto size = size_of(argument->type, size_error);
                const auto words = (size + 3) / 4;
                const std::string callee_name =
                    instruction.operands[0] &&
                            instruction.operands[0]->kind == ir::ValueKind::Function
                        ? instruction.operands[0]->name
                        : std::string("<indirect>");
                if (!size_error.empty() || slot == layout.slots.end()) {
                    fail("KR32: aggregate argument " + std::to_string(index + 1) +
                         " of the call to '" + callee_name +
                         "' has no frame slot" +
                         (size_error.empty() ? std::string() : ": " + size_error));
                    return;
                }
                if (integer_index + words > 4) {
                    // Same ADR 0014 limitation on the caller side: refuse rather
                    // than passing a partially loaded aggregate.
                    fail("KR32: aggregate argument " + std::to_string(index + 1) +
                         " of the call to '" + callee_name + "' needs " +
                         std::to_string(words) +
                         " integer argument word(s) but only " +
                         std::to_string(4 - integer_index) +
                         " remain; straddling register-class aggregates are "
                         "unsupported (ADR 0014)");
                    return;
                }
                emit_aggregate_register_load(out, slot->second, integer_index, size,
                                             4);
                integer_index += words;
            } else if (argument->type && is_wide(argument->type)) {
                // Each word of a 64-bit argument consumes one argument word.
                // The pair is moved a word at a time so that the argument
                // registers already holding earlier arguments survive.
                const auto slot = layout.slots.find(argument);
                const bool constant_argument = argument->kind == ir::ValueKind::ConstantInt;
                const auto constant = constant_argument
                                          ? static_cast<std::uint64_t>(
                                                static_cast<const ir::ConstantInt*>(argument)->value)
                                          : 0;
                for (std::uint64_t word = 0; word < 2; ++word) {
                    const auto position = integer_index + word;
                    const auto half = static_cast<std::int32_t>(
                        word == 0 ? (constant & 0xFFFFFFFFu) : (constant >> 32));
                    if (position < 4) {
                        const auto target = register_name(position);
                        if (constant_argument) {
                            out += "        MOV " + target + ", #" + std::to_string(half) + "\n";
                        } else if (slot != layout.slots.end()) {
                            out += "        LOAD " + target + ", [R7 + " +
                                   std::to_string(slot->second + word * 4) + "]\n";
                        } else {
                            fail("KR32: 64-bit argument has no frame slot");
                        }
                    } else {
                        if (constant_argument) {
                            out += "        MOV R4, #" + std::to_string(half) + "\n";
                        } else if (slot != layout.slots.end()) {
                            out += "        LOAD R4, [R7 + " +
                                   std::to_string(slot->second + word * 4) + "]\n";
                        } else {
                            fail("KR32: 64-bit argument has no frame slot");
                        }
                        out += "        STORE [R7 + " +
                               std::to_string((position - 4) * 4) + "], R4\n";
                    }
                }
                integer_index += 2;
            } else {
                if (integer_index < 4) {
                    load_value(out, function, layout, argument,
                               register_name(integer_index++));
                } else {
                    load_value(out, function, layout, argument, "R4");
                    out += "        STORE [R7 + " +
                           std::to_string((integer_index - 4) * 4) + "], R4\n";
                    integer_index++;
                }
            }
        }
        bool memory_return = false;
        std::uint32_t return_destination = 0;
        if (instruction.type && instruction.type->kind == ir::TypeKind::Struct &&
            is_memory_class_return(instruction.type)) {
            const auto slot = layout.slots.find(&instruction);
            if (slot != layout.slots.end()) {
                memory_return = true;
                return_destination = slot->second;
            }
        }
        // An invoke records the call's address and the return address it
        // pushes, so the unwinder can find the pad for a return address.
        std::string region_start;
        if (instruction.opcode == ir::Opcode::Invoke) {
            region_start = ".Linvoke." + function.name + "." +
                           std::to_string(eh_regions_.size());
            out += "        " + region_start + ":\n";
        }
        if (instruction.operands[0]->kind == ir::ValueKind::Function) {
            if (memory_return) {
                out += "        LEA R4, [R7 + " + std::to_string(return_destination) +
                       "]\n";
            }
            emit_call(out, instruction.operands[0]->name);
        } else {
            load_value(out, function, layout, instruction.operands[0], "R5");
            if (memory_return) {
                out += "        LEA R4, [R7 + " + std::to_string(return_destination) +
                       "]\n";
            }
            out += "        CALL R5\n";
        }
        if (instruction.opcode == ir::Opcode::Invoke) {
            const auto region_end = region_start + ".end";
            out += "        " + region_end + ":\n";
            if (instruction.successors.size() >= 2 && instruction.successors[1]) {
                eh_regions_.push_back(
                    {region_start, region_end,
                     block_label(function, *instruction.successors[1])});
            }
        }
        if (!memory_return && instruction.type && !ir::is_void(instruction.type)) {
            if (ir::is_float(instruction.type)) {
                store_fp(out, function, layout, instruction, "F0");
            } else if (instruction.type->kind == ir::TypeKind::Struct) {
                const auto slot = layout.slots.find(&instruction);
                std::string size_error;
                const auto size = size_of(instruction.type, size_error);
                const auto words = (size + 3) / 4;
                if (!size_error.empty() || slot == layout.slots.end() ||
                    words > 2) {
                    fail("KR32: aggregate call result unavailable");
                } else {
                    emit_aggregate_register_store(out, slot->second, 0, size, 2);
                }
            } else {
                store_value(out, function, layout, instruction, "R0");
            }
        }
        if (instruction.opcode == ir::Opcode::Invoke &&
            !instruction.successors.empty() && instruction.successors[0]) {
            emit_jump(out, machine::Opcode::Jump,
                      block_label(function, *instruction.successors[0]));
        }
        break;
    }
    case ir::Opcode::LandingPad:
        if (!layout.has_eh_scratch) {
            fail("KR32: landing pad has no frame scratch");
            break;
        }
        // The unwinder enters here with the exception object pointer in R0 and
        // its typeinfo in R1 (ADR 0026).
        emit_store(out, machine::Operand::frame_offset(layout.eh_scratch),
                   machine::Operand::physical(0));
        emit_store(out, machine::Operand::frame_offset(layout.eh_scratch + 4),
                   machine::Operand::physical(1));
        emit_lea(out, machine::Operand::physical(0),
                 machine::Operand::frame_offset(layout.eh_scratch));
        store_value(out, function, layout, instruction, "R0");
        break;
    case ir::Opcode::Resume:
        load_value(out, function, layout, instruction.operands[0], "R0");
        emit_call(out, "_Unwind_Resume");
        out += "        HALT ; _Unwind_Resume returned\n";
        break;
    case ir::Opcode::Intrinsic:
        emit_intrinsic(out, function, layout, instruction);
        break;
    case ir::Opcode::FPTrunc:
        load_fp(out, function, layout, instruction.operands[0], "F0");
        emit_convert(out, machine::Opcode::ConvertDoubleToSingle,
                     machine::Operand::float_register(0),
                     machine::Operand::float_register(0));
        store_fp(out, function, layout, instruction, "F0");
        break;
    case ir::Opcode::FPExt:
        load_fp(out, function, layout, instruction.operands[0], "F0");
        emit_convert(out, machine::Opcode::ConvertSingleToDouble,
                     machine::Operand::float_register(0),
                     machine::Operand::float_register(0));
        store_fp(out, function, layout, instruction, "F0");
        break;
    case ir::Opcode::FPToSI:
    case ir::Opcode::FPToUI: {
        load_fp(out, function, layout, instruction.operands[0], "F0");
        const auto single_source = instruction.operands[0]->type->bits == 32;
        emit_convert(out,
                     single_source ? machine::Opcode::ConvertFloatToWordSingle
                                   : machine::Opcode::ConvertDoubleToWord,
                     machine::Operand::physical(0),
                     machine::Operand::float_register(0));
        if (is_wide(instruction.type)) {
            // The ISA converts to a 32-bit word. A wider destination extends
            // that word, so values outside the 32-bit range still convert
            // wrongly, but the high word is defined rather than stale.
            if (instruction.opcode == ir::Opcode::FPToSI) {
                emit_move(out, machine::Operand::physical(1),
                          machine::Operand::physical(0));
                emit_binary(out, machine::Opcode::Sar, machine::Operand::physical(1),
                            machine::Operand::physical(1),
                            machine::Operand::immediate(31));
            } else {
                emit_move(out, machine::Operand::physical(1),
                          machine::Operand::immediate(0));
            }
        }
        store_value(out, function, layout, instruction, "R0");
        break;
    }
    case ir::Opcode::SIToFP:
    case ir::Opcode::UIToFP:
        load_value(out, function, layout, instruction.operands[0], "R0");
        emit_convert(out,
                     instruction.type->bits == 32
                         ? machine::Opcode::ConvertWordToFloatSingle
                         : machine::Opcode::ConvertWordToDouble,
                     machine::Operand::float_register(0),
                     machine::Operand::physical(0));
        store_fp(out, function, layout, instruction, "F0");
        break;
    case ir::Opcode::Trunc:
    case ir::Opcode::ZExt:
    case ir::Opcode::SExt: {
        const auto source_type = instruction.operands[0]->type;
        const auto source_bits =
            source_type && source_type->bits != 0 ? source_type->bits : 32;
        const auto dest_bits =
            instruction.type && instruction.type->bits != 0 ? instruction.type->bits : 32;
        const bool sign_extend = instruction.opcode == ir::Opcode::SExt;
        const auto shift = [&](machine::Opcode opcode, unsigned amount) {
            emit_binary(out, opcode, machine::Operand::physical(0),
                        machine::Operand::physical(0),
                        machine::Operand::immediate(static_cast<std::int64_t>(amount)));
        };
        const auto extend_from = [&](unsigned from_bits) {
            if (sign_extend && from_bits < 32) {
                shift(machine::Opcode::Shl, 32 - from_bits);
                shift(machine::Opcode::Sar, 32 - from_bits);
            } else if (!sign_extend && instruction.opcode == ir::Opcode::ZExt &&
                       from_bits < 32) {
                emit_binary(out, machine::Opcode::And, machine::Operand::physical(0),
                            machine::Operand::physical(0),
                            machine::Operand::immediate(
                                static_cast<std::int64_t>((1ull << from_bits) - 1)));
            }
        };
        if (is_wide(instruction.type)) {
            if (is_wide(source_type)) {
                load_wide(out, function, layout, instruction.operands[0]);
            } else {
                load_value(out, function, layout, instruction.operands[0], "R0");
                extend_from(source_bits);
                // The high word is all sign bits or zero, so the 32-bit width
                // is the word width either way.
                if (sign_extend) {
                    emit_move(out, machine::Operand::physical(1),
                              machine::Operand::physical(0));
                    emit_binary(out, machine::Opcode::Sar, machine::Operand::physical(1),
                                machine::Operand::physical(1),
                                machine::Operand::immediate(31));
                } else {
                    emit_move(out, machine::Operand::physical(1),
                              machine::Operand::immediate(0));
                }
            }
            store_value(out, function, layout, instruction, "R0");
            break;
        }
        if (is_wide(source_type)) {
            // The low word of a 64-bit value is its truncation.
            load_wide(out, function, layout, instruction.operands[0]);
        } else {
            load_value(out, function, layout, instruction.operands[0], "R0");
            extend_from(source_bits);
        }
        if (dest_bits < 32) {
            emit_binary(out, machine::Opcode::And, machine::Operand::physical(0),
                        machine::Operand::physical(0),
                        machine::Operand::immediate(
                            static_cast<std::int64_t>((1ull << dest_bits) - 1)));
        }
        store_value(out, function, layout, instruction, "R0");
        break;
    }
    case ir::Opcode::BitCast:
    case ir::Opcode::PtrToInt:
    case ir::Opcode::IntToPtr:
        if (instruction.opcode == ir::Opcode::BitCast &&
            elided_casts_.count(&instruction) != 0) {
            break;
        }
        if (is_wide(instruction.operands[0]->type)) {
            // A cast between equal-width values is a bit copy, so both words
            // travel; a narrower destination stores only the low one. Loading
            // the low word alone here truncated an `i64` to its low half.
            load_wide(out, function, layout, instruction.operands[0]);
        } else {
            load_low_word(out, function, layout, instruction.operands[0], "R0");
            if (is_wide(instruction.type)) {
                // A 32-bit source zero-extends into the pair; a pointer fits
                // the KR32 address space, so its high word is zero.
                out += "        MOV R1, #0\n";
            }
        }
        store_value(out, function, layout, instruction, "R0");
        break;
    case ir::Opcode::Unreachable:
        out += "        HALT\n";
        break;
    default:
        fail("KR32: unsupported IR opcode '" +
             std::string(ir::opcode_name(instruction.opcode)) + "'");
        break;
    }
}

}  // namespace krc::backend
