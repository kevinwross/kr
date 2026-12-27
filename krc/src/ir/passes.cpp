#include "ir/passes.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace krc::ir {

namespace {

// The signed value of a constant operand, following a fold already recorded for
// it so a chain of folds resolves in one pass.
std::optional<std::int64_t> constant_operand(
    const Value* value, const std::map<const Value*, ConstantInt*>& folded) {
    if (!value) {
        return std::nullopt;
    }
    if (value->kind == ValueKind::ConstantInt) {
        return static_cast<const ConstantInt*>(value)->value;
    }
    const auto found = folded.find(value);
    if (found != folded.end()) {
        return found->second->value;
    }
    return std::nullopt;
}

// Sign-extends the low `bits` of `value`, which is the bit pattern a word-width
// operation leaves in a register.
std::int64_t sign_extend(std::uint64_t value, unsigned bits) {
    if (bits >= 64) {
        return static_cast<std::int64_t>(value);
    }
    const std::uint64_t sign_bit = std::uint64_t{1} << (bits - 1);
    const std::uint64_t mask = (std::uint64_t{1} << bits) - 1;
    const auto narrowed = value & mask;
    return (narrowed & sign_bit) != 0
               ? static_cast<std::int64_t>(narrowed | ~mask)
               : static_cast<std::int64_t>(narrowed);
}

// The constant an instruction folds to, or null when it must stay.
ConstantInt* fold_instruction(Module& module, const Instruction& instruction,
                              const std::map<const Value*, ConstantInt*>& folded) {
    if (!instruction.type || instruction.type->kind != TypeKind::Integer) {
        return nullptr;
    }
    // A boolean argument arrives as `trunc i32 <literal> to i1`. Folding that
    // truncation lets the call pass the constant directly instead of masking a
    // materialized 0/1 in the backend.
    if (instruction.opcode == Opcode::Trunc && instruction.type->bits == 1 &&
        instruction.operands.size() == 1 && instruction.operands[0] &&
        instruction.operands[0]->type &&
        instruction.operands[0]->type->kind == TypeKind::Integer) {
        const auto value = constant_operand(instruction.operands[0], folded);
        if (!value) {
            return nullptr;
        }
        return module.constant_int(instruction.type,
                                   static_cast<std::int64_t>(
                                       static_cast<std::uint64_t>(*value) & 1u));
    }
    const unsigned bits = static_cast<unsigned>(instruction.type->bits);
    // Only word-width integer arithmetic is folded here. Narrow i8/i16 values
    // stay in IR for the backend; their signed/unsigned shift boundaries are
    // covered by the Sema and runtime fixtures.
    if (bits != 32 && bits != 64) {
        return nullptr;
    }
    // A bitcast between same-width integer types reinterprets one word as the
    // other type, and for an integer constant the word is the value: the result
    // is the same constant in the result type. IRGen emits these for the
    // conversions C's usual arithmetic conversions make to a literal operand
    // (`bitcast i32 1024 to i32` is 1024 as an unsigned operand), and while the
    // cast is an instruction the backend cannot see the literal it carries and
    // materialises it in a register instead.
    if (instruction.opcode == Opcode::BitCast) {
        if (instruction.operands.size() != 1 || !instruction.operands[0] ||
            !instruction.operands[0]->type ||
            instruction.operands[0]->type->kind != TypeKind::Integer ||
            instruction.operands[0]->type->bits != bits) {
            return nullptr;
        }
        const auto value = constant_operand(instruction.operands[0], folded);
        if (!value) {
            return nullptr;
        }
        return module.constant_int(instruction.type, *value);
    }
    if (instruction.operands.size() != 2) {
        return nullptr;
    }
    const auto left = constant_operand(instruction.operands[0], folded);
    const auto right = constant_operand(instruction.operands[1], folded);
    if (!left || !right) {
        return nullptr;
    }

    const auto unsigned_left = static_cast<std::uint64_t>(*left);
    const auto unsigned_right = static_cast<std::uint64_t>(*right);
    std::uint64_t result = 0;
    switch (instruction.opcode) {
    case Opcode::Add:
        result = unsigned_left + unsigned_right;
        break;
    case Opcode::Sub:
        result = unsigned_left - unsigned_right;
        break;
    case Opcode::Mul:
        result = unsigned_left * unsigned_right;
        break;
    case Opcode::And:
        result = unsigned_left & unsigned_right;
        break;
    case Opcode::Or:
        result = unsigned_left | unsigned_right;
        break;
    case Opcode::Xor:
        result = unsigned_left ^ unsigned_right;
        break;
    case Opcode::Shl:
    case Opcode::LShr:
    case Opcode::AShr: {
        // The backend takes the count modulo the word size, so a count at or
        // beyond the width is not the same operation and is left alone.
        if (*right < 0 || static_cast<std::uint64_t>(*right) >= bits) {
            return nullptr;
        }
        const auto count = static_cast<unsigned>(*right);
        switch (instruction.opcode) {
        case Opcode::Shl:
            result = unsigned_left << count;
            break;
        case Opcode::LShr: {
            // A logical right shift zero-extends the left operand's width; the
            // constant's 64-bit representation may carry sign bits above `bits`.
            const auto zero_extended =
                bits >= 64 ? unsigned_left
                           : (unsigned_left & ((std::uint64_t{1} << bits) - 1));
            result = zero_extended >> count;
            break;
        }
        default:
            result = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(
                    bits >= 64 ? static_cast<std::int64_t>(unsigned_left)
                               : sign_extend(unsigned_left, bits)) >>
                count);
            break;
        }
        break;
    }
    default:
        return nullptr;
    }
    return module.constant_int(instruction.type,
                               sign_extend(result, static_cast<unsigned>(bits)));
}

}  // namespace

PassChange constant_folding(Module& module) {
    PassChange change;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
            continue;
        }
        std::map<const Value*, ConstantInt*> folded;
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction) {
                    continue;
                }
                if (auto* constant = fold_instruction(module, *instruction, folded)) {
                    folded[instruction.get()] = constant;
                }
            }
        }
        if (folded.empty()) {
            continue;
        }
        change.instructions_folded += folded.size();
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            auto& instructions = block->instructions;
            for (const auto& instruction : instructions) {
                if (!instruction) {
                    continue;
                }
                for (auto*& operand : instruction->operands) {
                    const auto found = folded.find(operand);
                    if (found != folded.end()) {
                        operand = found->second;
                    }
                }
                for (auto& incoming : instruction->incoming) {
                    const auto found = folded.find(incoming.first);
                    if (found != folded.end()) {
                        incoming.first = found->second;
                    }
                }
            }
            const auto dead = std::remove_if(
                instructions.begin(), instructions.end(),
                [&](const std::unique_ptr<Instruction>& instruction) {
                    return instruction && folded.count(instruction.get()) != 0;
                });
            change.instructions_removed +=
                static_cast<std::size_t>(std::distance(dead, instructions.end()));
            instructions.erase(dead, instructions.end());
        }
    }
    return change;
}

namespace {

// A pure expression two instructions can share. The type, both predicates, the
// source type of a `getelementptr` and the operand sequence all take part: two
// GEPs over the same operands but different source types are different values,
// and a signed and an unsigned comparison of the same pair are different
// results.
struct ExpressionKey {
    Opcode opcode = Opcode::Unreachable;
    TypePtr type;
    TypePtr source_type;
    ICmpPredicate icmp_predicate = ICmpPredicate::Eq;
    FCmpPredicate fcmp_predicate = FCmpPredicate::False;
    std::vector<const Value*> operands;

    [[nodiscard]] bool operator<(const ExpressionKey& other) const {
        if (opcode != other.opcode) {
            return opcode < other.opcode;
        }
        if (type != other.type) {
            return type < other.type;
        }
        if (source_type != other.source_type) {
            return source_type < other.source_type;
        }
        if (icmp_predicate != other.icmp_predicate) {
            return icmp_predicate < other.icmp_predicate;
        }
        if (fcmp_predicate != other.fcmp_predicate) {
            return fcmp_predicate < other.fcmp_predicate;
        }
        return std::lexicographical_compare(
            operands.begin(), operands.end(), other.operands.begin(),
            other.operands.end());
    }
};

// The pure, non-trapping operations this pass will share. Everything with a
// memory effect, a trap, or an ordering is absent by construction, so the
// whitelist is the safety argument rather than a guard after the fact.
bool is_shareable(const Instruction& instruction) {
    if (instruction.is_volatile) {
        return false;
    }
    switch (instruction.opcode) {
    case Opcode::Add:
    case Opcode::Sub:
    case Opcode::Mul:
    case Opcode::And:
    case Opcode::Or:
    case Opcode::Xor:
    case Opcode::Shl:
    case Opcode::LShr:
    case Opcode::AShr:
    case Opcode::ICmp:
    case Opcode::FCmp:
    case Opcode::GetElementPtr:
    case Opcode::BitCast:
    case Opcode::PtrToInt:
    case Opcode::IntToPtr:
    case Opcode::ZExt:
    case Opcode::SExt:
    case Opcode::Trunc:
        return true;
    default:
        return false;
    }
}

}  // namespace

PassChange copy_propagation(Module& module) {
    PassChange change;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
            continue;
        }
        // Replacements are collected across the whole function. CSE itself is
        // still local to a block, but a duplicate may be used by another block
        // (after a load was forwarded to it), so every use must be rewritten
        // before the duplicate is erased; removing it with only the defining
        // block's operands updated left a dangling operand elsewhere.
        std::map<const Value*, const Value*> replaced;
        const auto resolve = [&replaced](const Value* value) {
            for (std::size_t guard = 0;
                 value != nullptr && guard <= replaced.size(); ++guard) {
                const auto found = replaced.find(value);
                if (found == replaced.end()) {
                    break;
                }
                value = found->second;
            }
            return value;
        };
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            // One table per block: a value is available only below its
            // definition in the same block, so no dominance reasoning across
            // edges is needed for the choice of duplicate.
            std::map<ExpressionKey, const Value*> available;
            for (const auto& instruction : block->instructions) {
                if (!instruction) {
                    continue;
                }
                for (auto*& operand : instruction->operands) {
                    if (operand != nullptr) {
                        operand = const_cast<Value*>(resolve(operand));
                    }
                }
                if (!is_shareable(*instruction)) {
                    continue;
                }
                ExpressionKey key;
                key.opcode = instruction->opcode;
                key.type = instruction->type;
                key.source_type = instruction->source_type;
                key.icmp_predicate = instruction->icmp_predicate;
                key.fcmp_predicate = instruction->fcmp_predicate;
                key.operands.assign(instruction->operands.begin(),
                                    instruction->operands.end());
                const auto existing = available.find(key);
                if (existing == available.end()) {
                    available.emplace(std::move(key), instruction.get());
                    continue;
                }
                replaced[instruction.get()] = existing->second;
            }
        }
        if (replaced.empty()) {
            continue;
        }
        change.instructions_removed += replaced.size();
        // Rewrite every use in the function before anything is erased. This is
        // a second pass because blocks need not be visited in dominance order,
        // and it covers phi incoming values as well as ordinary operands.
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction) {
                    continue;
                }
                for (auto*& operand : instruction->operands) {
                    if (operand != nullptr) {
                        operand = const_cast<Value*>(resolve(operand));
                    }
                }
                for (auto& incoming : instruction->incoming) {
                    if (incoming.first != nullptr) {
                        incoming.first = const_cast<Value*>(resolve(incoming.first));
                    }
                }
            }
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            const auto dead = std::remove_if(
                block->instructions.begin(), block->instructions.end(),
                [&](const std::unique_ptr<Instruction>& instruction) {
                    return instruction && replaced.count(instruction.get()) != 0;
                });
            block->instructions.erase(dead, block->instructions.end());
        }
    }
    return change;
}

namespace {

// A source variable is the alloca IRGen named `<variable>.addr`; the backend
// writes a `V` record for it (docs/symbols.md), so the address must survive. A
// shadowed declaration gets a unique numeric suffix after the marker
// (`x.addr.4`) and is just as recorded: promoting it would drop the record's slot.
bool is_recorded_variable(const Instruction& alloca) {
    const auto& name = alloca.name;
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

// True when every use of `alloca` is a load or a store in `block`, and none of
// them is volatile: the address neither escapes nor is observed anywhere else.
bool is_promotable(const Instruction& alloca, const BasicBlock& block,
                   const Function& function, bool promote_recorded) {
    if (alloca.opcode != Opcode::Alloca || alloca.is_volatile ||
        !alloca.allocated_type ||
        (!promote_recorded && is_recorded_variable(alloca))) {
        return false;
    }
    for (const auto& candidate_block : function.blocks) {
        if (!candidate_block) {
            continue;
        }
        for (const auto& instruction : candidate_block->instructions) {
            if (!instruction) {
                continue;
            }
            bool uses_address = false;
            for (const auto* operand : instruction->operands) {
                if (operand != &alloca) {
                    continue;
                }
                uses_address = true;
                const bool is_load = instruction->opcode == Opcode::Load &&
                                     instruction->operands[0] == &alloca;
                const bool is_store = instruction->opcode == Opcode::Store &&
                                      instruction->operands[1] == &alloca;
                if ((!is_load && !is_store) || candidate_block.get() != &block ||
                    instruction->is_volatile) {
                    return false;
                }
            }
            // A phi incoming value is a use of the address too: the object can
            // leave the block as a phi operand without appearing in `operands`.
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first == &alloca) {
                    return false;
                }
            }
            static_cast<void>(uses_address);
        }
    }
    return true;
}

}  // namespace

namespace {

// Every block a terminator can transfer control to. A `switch` carries its
// default beside its case targets; `successors` normally repeats the default,
// but a CFG walk must not miss it if a producer left the vector empty, and it
// must include every case target, which are not in `successors` at all.
std::vector<BasicBlock*> branch_targets(const Instruction& terminator) {
    std::vector<BasicBlock*> targets;
    const auto add = [&targets](BasicBlock* target) {
        if (target != nullptr &&
            std::find(targets.begin(), targets.end(), target) == targets.end()) {
            targets.push_back(target);
        }
    };
    for (auto* successor : terminator.successors) {
        add(successor);
    }
    if (terminator.opcode == Opcode::Switch) {
        add(terminator.default_successor);
        for (const auto& entry : terminator.switch_cases) {
            add(entry.second);
        }
    }
    return targets;
}

// The blocks reachable from entry, in the order a depth-first walk of the
// successors finds them. The dataflow reaches a fixed point from any order; this
// one is deterministic and visits a predecessor first where the CFG allows it, so
// the number of rounds is a property of the function.
std::vector<BasicBlock*> reachable_blocks(Function& function) {
    std::vector<BasicBlock*> order;
    if (function.blocks.empty() || !function.blocks.front()) {
        return order;
    }
    std::unordered_set<BasicBlock*> seen;
    std::vector<BasicBlock*> stack{function.blocks.front().get()};
    while (!stack.empty()) {
        auto* block = stack.back();
        stack.pop_back();
        if (block == nullptr || !seen.insert(block).second) {
            continue;
        }
        order.push_back(block);
        if (block->instructions.empty()) {
            continue;
        }
        const auto& terminator = block->instructions.back();
        if (!terminator) {
            continue;
        }
        for (auto* successor : branch_targets(*terminator)) {
            if (successor != nullptr) {
                stack.push_back(successor);
            }
        }
    }
    return order;
}

// The local slots a load can be eliminated from, mapped to whether the slot
// holds a scalar (integer, float or pointer). The address must not escape:
// every operand use is the pointer of a load or a store through the alloca
// itself, so this function sees every write the slot receives and no call can
// reach it. Forwarding is done for scalar slots only, the shape the pass has
// always handled; a wider value is left alone, but its dead loads are not. A
// volatile access disqualifies the whole slot, because §8.4 keeps volatile
// accesses in order and count.
std::unordered_map<const Value*, bool> non_escaping_slots(
    const Function& function) {
    std::unordered_map<const Value*, bool> slots;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction || instruction->opcode != Opcode::Alloca ||
                instruction->is_volatile || !instruction->allocated_type) {
                continue;
            }
            const auto kind = instruction->allocated_type->kind;
            slots[instruction.get()] = kind == TypeKind::Integer ||
                                       kind == TypeKind::Float ||
                                       kind == TypeKind::Pointer;
        }
    }
    std::unordered_set<const Value*> escaped;
    std::unordered_set<const Value*> volatile_named;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            for (const auto* operand : instruction->operands) {
                if (operand == nullptr || slots.count(operand) == 0) {
                    continue;
                }
                const bool load = instruction->opcode == Opcode::Load &&
                                  instruction->operands[0] == operand;
                const bool store = instruction->opcode == Opcode::Store &&
                                   instruction->operands[1] == operand;
                if (!load && !store) {
                    escaped.insert(operand);
                } else if (instruction->is_volatile) {
                    volatile_named.insert(operand);
                }
            }
            // A phi incoming value is a use of the slot's address that is not
            // in `operands`; it makes the address escape just the same.
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first != nullptr &&
                    slots.count(incoming.first) != 0) {
                    escaped.insert(incoming.first);
                }
            }
        }
    }
    for (const auto* slot : escaped) {
        slots.erase(slot);
    }
    for (const auto* slot : volatile_named) {
        slots.erase(slot);
    }
    return slots;
}

// The stores that may reach one slot at a program point. The dataflow is a
// may analysis whose state is the set of last stores on each path, so it must
// remember whether the set has one member or more; only a single reaching store
// can be forwarded. A value of `many` means "two or more", which is all the
// rewrite needs to know, and normalising it keeps the state comparable.
struct ReachingStores {
    const Instruction* single = nullptr;
    bool many = false;

    void add(const Instruction* store) {
        if (many) {
            return;
        }
        if (single == nullptr) {
            single = store;
            return;
        }
        if (single != store) {
            many = true;
            single = nullptr;
        }
    }

    void merge(const ReachingStores& other) {
        if (other.many) {
            many = true;
            single = nullptr;
        } else if (other.single != nullptr) {
            add(other.single);
        }
    }

    [[nodiscard]] bool operator==(const ReachingStores& other) const {
        return single == other.single && many == other.many;
    }
};

// One round of alloca load elimination for one function, returning how many
// instructions it removed.
//
// The forwarding half is a reaching-store analysis over the CFG: a load may be
// replaced only when exactly one store can reach it and the must-initialized
// analysis proves a store executes on every path into the load, which together
// mean every path into the load ends at that store. That store's value dominates
// the store by SSA rules, so the replacement dominates the load it replaces, a
// loop's back edge included -- a loop that stores a different value on its back
// edge leaves two reaching stores and nothing is forwarded. A load whose slot
// was already read
// earlier in the same block and not stored since is replaced by that earlier
// load: it is the same value, and the earlier load dominates it. The dead half
// removes a load from a local slot whose result no instruction uses -- terminator
// operands and phi incoming values count -- which is legal because the slot is a
// frame object the program cannot address, so the read neither faults nor is
// observable.
std::size_t eliminate_redundant_loads_once(Function& function,
                                          LoadForwardingPolicy policy) {
    const auto slots = non_escaping_slots(function);
    if (slots.empty()) {
        return 0;
    }
    const auto order = reachable_blocks(function);
    if (order.empty()) {
        return 0;
    }
    std::unordered_set<const BasicBlock*> reachable(order.begin(), order.end());
    std::unordered_map<const BasicBlock*, std::vector<const BasicBlock*>> predecessors;
    for (const auto* block : reachable) {
        predecessors[block] = {};
    }
    for (const auto* block : reachable) {
        if (!block || block->instructions.empty()) {
            continue;
        }
        const auto& terminator = block->instructions.back();
        if (!terminator) {
            continue;
        }
        for (auto* successor : branch_targets(*terminator)) {
            const auto found = predecessors.find(successor);
            if (found != predecessors.end()) {
                found->second.push_back(block);
            }
        }
    }
    using SlotFacts = std::map<const Value*, ReachingStores>;
    std::unordered_map<const BasicBlock*, SlotFacts> in;
    std::unordered_map<const BasicBlock*, SlotFacts> out;
    for (const auto& block : function.blocks) {
        if (block) {
            in[block.get()] = {};
            out[block.get()] = {};
        }
    }
    // A may analysis: a store is a fact that reaches, the meet is union, and the
    // set only grows, so the iteration terminates on a finite set of stores. An
    // unreachable block is never visited and keeps the empty set, which makes its
    // loads unforwarded.
    bool changed = true;
    while (changed) {
        changed = false;
        for (auto* block : order) {
            SlotFacts entry;
            const auto& preds = predecessors[block];
            for (const auto* predecessor : preds) {
                for (const auto& fact : out[predecessor]) {
                    entry[fact.first].merge(fact.second);
                }
            }
            if (entry != in[block]) {
                in[block] = entry;
                changed = true;
            }
            SlotFacts current = entry;
            for (const auto& instruction : block->instructions) {
                if (!instruction || instruction->opcode != Opcode::Store ||
                    instruction->operands.size() < 2) {
                    continue;
                }
                const auto* slot = instruction->operands[1];
                if (slot != nullptr && slots.count(slot) != 0) {
                    ReachingStores definition;
                    definition.add(instruction.get());
                    current[slot] = definition;
                }
            }
            if (current != out[block]) {
                out[block] = current;
                changed = true;
            }
        }
    }
    // Whether each slot is definitely initialized at a point, meaning a store
    // executes on every path before it. A unique reaching store only says "one
    // store may reach"; without this second fact a path that never stored would
    // be invisible to the may analysis, and forwarding a load on that path would
    // name a value from a different path. This is a must analysis: the meet is
    // AND, it is started optimistically (every block's exit initialized) and
    // iterated down, which is what lets a loop header keep an initialization that
    // precedes the loop.
    std::unordered_map<const BasicBlock*, std::map<const Value*, bool>> initialized_in;
    std::unordered_map<const BasicBlock*, std::map<const Value*, bool>> initialized_out;
    for (auto* block : order) {
        auto& exit = initialized_out[block];
        for (const auto& slot : slots) {
            exit[slot.first] = true;
        }
    }
    bool initialized_changed = true;
    while (initialized_changed) {
        initialized_changed = false;
        for (auto* block : order) {
            std::map<const Value*, bool> entry;
            const bool is_entry = block == function.blocks.front().get();
            for (const auto& slot : slots) {
                bool every_path = !is_entry && !predecessors[block].empty();
                if (every_path) {
                    for (const auto* predecessor : predecessors[block]) {
                        const auto& predecessor_out = initialized_out[predecessor];
                        const auto found = predecessor_out.find(slot.first);
                        if (found == predecessor_out.end() || !found->second) {
                            every_path = false;
                            break;
                        }
                    }
                }
                entry[slot.first] = every_path;
            }
            std::map<const Value*, bool> exit = entry;
            for (const auto& instruction : block->instructions) {
                if (!instruction || instruction->opcode != Opcode::Store ||
                    instruction->operands.size() < 2) {
                    continue;
                }
                const auto* slot = instruction->operands[1];
                if (slot != nullptr && slots.count(slot) != 0) {
                    exit[slot] = true;
                }
            }
            if (entry != initialized_in[block] || exit != initialized_out[block]) {
                initialized_in[block] = entry;
                initialized_out[block] = exit;
                initialized_changed = true;
            }
        }
    }
    // Where each instruction sits in its block, for the register-resident check.
    std::unordered_map<const Instruction*, std::size_t> position_in_block;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (std::size_t index = 0; index < block->instructions.size(); ++index) {
            if (const auto& instruction = block->instructions[index]) {
                position_in_block[instruction.get()] = index;
            }
        }
    }
    const auto is_call = [](const Instruction& instruction) {
        return instruction.opcode == Opcode::Call ||
               instruction.opcode == Opcode::Invoke;
    };
    // Whether reading `value` where the load stands costs no more than the load
    // it replaces, for a target that keeps a value in a register only inside one
    // block: a constant, parameter or global is always free, an instruction must
    // be a register the allocator already keeps across the gap -- same block, no
    // call between, and not a call's own result (whose value the calling
    // convention has already stored).
    const auto register_readable = [&](const Value* value, const BasicBlock* block,
                                       std::size_t load_position) {
        if (value == nullptr || value->kind != ValueKind::Instruction) {
            return true;
        }
        const auto* defining = static_cast<const Instruction*>(value);
        if (defining->parent != block || is_call(*defining)) {
            return false;
        }
        const auto position = position_in_block.find(defining);
        if (position == position_in_block.end() ||
            position->second >= load_position) {
            return false;
        }
        for (std::size_t between = position->second + 1; between < load_position;
             ++between) {
            const auto& step = block->instructions[between];
            if (step && is_call(*step)) {
                return false;
            }
        }
        return true;
    };
    // Collect the loads one reaching store covers. An unreachable block has no
    // entry facts, so nothing in one is forwarded.
    std::unordered_map<const Instruction*, const Value*> replacements;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        SlotFacts current = in[block.get()];
        // The must-initialized state alongside the reaching stores: a store
        // that only reaches from one arm of a branch says nothing about the
        // path that never stored, so forwarding to its value is gated on the
        // slot being definitely initialized at the load. `initialized_in` is
        // empty for an unreachable block, which keeps its loads unforwarded.
        std::map<const Value*, bool> initialized = initialized_in[block.get()];
        // The last surviving load of each slot in this block. Two loads of one
        // slot with no store between them read the same value, so the later load
        // is the earlier load's result. Only the earlier load stays, so a
        // recorded `<variable>.addr` keeps its stores and its debug home.
        std::map<const Value*, const Instruction*> last_load;
        for (std::size_t index = 0; index < block->instructions.size(); ++index) {
            const auto& instruction = block->instructions[index];
            if (!instruction) {
                continue;
            }
            if (instruction->opcode == Opcode::Store &&
                instruction->operands.size() >= 2) {
                const auto* slot = instruction->operands[1];
                if (slot != nullptr && slots.count(slot) != 0) {
                    ReachingStores definition;
                    definition.add(instruction.get());
                    current[slot] = definition;
                    initialized[slot] = true;
                    last_load.erase(slot);
                }
                continue;
            }
            if (instruction->opcode != Opcode::Load ||
                instruction->operands.empty()) {
                continue;
            }
            const auto* slot = instruction->operands[0];
            if (slot == nullptr || slots.count(slot) == 0 || !slots.at(slot)) {
                continue;
            }
            if (instruction->type == nullptr) {
                continue;
            }
            const Value* replacement = nullptr;
            const auto fact = current.find(slot);
            const auto definite = initialized.find(slot);
            if (fact != current.end() && !fact->second.many &&
                fact->second.single != nullptr &&
                definite != initialized.end() && definite->second) {
                const auto* stored = fact->second.single->operands.empty()
                                         ? nullptr
                                         : fact->second.single->operands[0];
                if (stored != nullptr && stored->type == instruction->type &&
                    (policy != LoadForwardingPolicy::RegisterLocalValues ||
                     register_readable(stored, block.get(), index))) {
                    replacement = stored;
                }
            }
            if (replacement == nullptr) {
                const auto previous = last_load.find(slot);
                if (previous != last_load.end() &&
                    previous->second->type == instruction->type &&
                    (policy != LoadForwardingPolicy::RegisterLocalValues ||
                     register_readable(previous->second, block.get(), index))) {
                    replacement = previous->second;
                }
            }
            if (replacement != nullptr) {
                replacements[instruction.get()] = replacement;
                continue;
            }
            last_load[slot] = instruction.get();
        }
    }

    // A forwarded load can itself be the value a later store wrote, so follow the
    // chain to a value that stays. The memo keeps the closure linear in the
    // replacements and the visited list is a guard: SSA cannot form a cycle, and
    // a malformed module is the verifier's problem, not this pass's.
    std::unordered_map<const Instruction*, const Value*> resolved;
    const auto resolve = [&](const Value* value) -> const Value* {
        std::vector<const Instruction*> path;
        while (value != nullptr && value->kind == ValueKind::Instruction) {
            const auto* instruction = static_cast<const Instruction*>(value);
            const auto memo = resolved.find(instruction);
            if (memo != resolved.end()) {
                value = memo->second;
                break;
            }
            const auto found = replacements.find(instruction);
            if (found == replacements.end()) {
                break;
            }
            if (std::find(path.begin(), path.end(), instruction) != path.end()) {
                break;
            }
            path.push_back(instruction);
            value = found->second;
        }
        for (const auto* step : path) {
            resolved[step] = value;
        }
        return value;
    };
    // Every use is replaced, in every block, before anything is removed; an
    // unreachable block's operands must not be left pointing at a removed load.
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction) {
                continue;
            }
            for (auto*& operand : instruction->operands) {
                if (operand != nullptr) {
                    operand = const_cast<Value*>(resolve(operand));
                }
            }
            for (auto& incoming : instruction->incoming) {
                if (incoming.first != nullptr) {
                    incoming.first = const_cast<Value*>(resolve(incoming.first));
                }
            }
        }
    }
    // Use counts after the rewrite: replacing a forwarded load can leave a load
    // whose only readers were themselves forwarded with no uses.
    std::unordered_map<const Value*, std::size_t> uses;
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
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first != nullptr) {
                    ++uses[incoming.first];
                }
            }
        }
    }
    std::size_t removed = 0;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        auto& instructions = block->instructions;
        const auto dead = std::remove_if(
            instructions.begin(), instructions.end(),
            [&](const std::unique_ptr<Instruction>& instruction) {
                if (!instruction || instruction->opcode != Opcode::Load) {
                    return false;
                }
                if (replacements.count(instruction.get()) != 0) {
                    return true;
                }

                if (instruction->operands.empty()) {
                    return false;
                }
                const auto* slot = instruction->operands[0];
                if (slot == nullptr || slots.count(slot) == 0) {
                    return false;
                }
                const auto found = uses.find(instruction.get());
                return found == uses.end() || found->second == 0;
            });
        removed += static_cast<std::size_t>(
            std::distance(dead, instructions.end()));
        instructions.erase(dead, instructions.end());
    }
    return removed;
}

}  // namespace

PassChange eliminate_redundant_loads(Module& module,
                                    LoadForwardingPolicy policy) {
    PassChange change;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
            continue;
        }
        // Repeat until a round removes nothing: forwarding a stored value can
        // expose a load whose value is now the forwarded value, and removing a
        // load can leave a load with no uses. Each round removes at least one
        // instruction or stops, so the loop is monotone; the cap is a guard for
        // a pathological function, not a convergence limit on the corpus.
        for (int round = 0; round < 8; ++round) {
            const auto removed =
                eliminate_redundant_loads_once(*function, policy);
            change.instructions_removed += removed;
            if (removed == 0) {
                break;
            }
        }
    }
    return change;
}

PassChange eliminate_dead_alloca_stores(Module& module) {
    PassChange change;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
            continue;
        }
        std::vector<Instruction*> dead_stores;
        std::vector<Instruction*> dead_allocas;
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& alloca : block->instructions) {
                if (!alloca || alloca->opcode != Opcode::Alloca ||
                    alloca->is_volatile) {
                    continue;
                }
                // A recorded source variable keeps its store even when nothing in
                // the program reloads it: the debug record makes the slot
                // observable (including a shadowed declaration's `x.addr.4`).
                if (is_recorded_variable(*alloca)) {
                    continue;
                }
                bool escaped = false;
                bool has_load = false;
                std::vector<Instruction*> stores;
                for (const auto& other_block : function->blocks) {
                    if (!other_block) {
                        continue;
                    }
                    for (const auto& instruction : other_block->instructions) {
                        if (!instruction) {
                            continue;
                        }
                        for (const auto* operand : instruction->operands) {
                            if (operand != alloca.get()) {
                                continue;
                            }
                            const bool load = instruction->opcode == Opcode::Load &&
                                              instruction->operands[0] == alloca.get();
                            const bool store = instruction->opcode == Opcode::Store &&
                                               instruction->operands[1] == alloca.get();
                            if (load && !instruction->is_volatile) {
                                has_load = true;
                            } else if (store && !instruction->is_volatile) {
                                stores.push_back(instruction.get());
                            } else {
                                escaped = true;
                            }
                        }
                        for (const auto& incoming : instruction->incoming) {
                            if (incoming.first == alloca.get()) {
                                escaped = true;
                            }
                        }
                    }
                }
                if (escaped || has_load) {
                    continue;
                }
                dead_stores.insert(dead_stores.end(), stores.begin(), stores.end());
                dead_allocas.push_back(alloca.get());
            }
        }
        for (const auto* dead : dead_stores) {
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                const auto removed = std::remove_if(
                    block->instructions.begin(), block->instructions.end(),
                    [&](const std::unique_ptr<Instruction>& instruction) {
                        return instruction.get() == dead;
                    });
                change.instructions_removed += static_cast<std::size_t>(
                    std::distance(removed, block->instructions.end()));
                block->instructions.erase(removed, block->instructions.end());
            }
        }
        for (const auto* dead : dead_allocas) {
            bool used = false;
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (!instruction) {
                        continue;
                    }
                    for (const auto* operand : instruction->operands) {
                        if (operand == dead) {
                            used = true;
                        }
                    }
                    for (const auto& incoming : instruction->incoming) {
                        if (incoming.first == dead) {
                            used = true;
                        }
                    }
                }
            }
            if (used) {
                continue;
            }
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                const auto removed = std::remove_if(
                    block->instructions.begin(), block->instructions.end(),
                    [&](const std::unique_ptr<Instruction>& instruction) {
                        return instruction.get() == dead;
                    });
                change.instructions_removed += static_cast<std::size_t>(
                    std::distance(removed, block->instructions.end()));
                block->instructions.erase(removed, block->instructions.end());
            }
        }
    }
    return change;
}

PassChange alloca_promotion(Module& module, bool promote_recorded) {
    PassChange change;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
            continue;
        }
        // One candidate at a time: promoting changes the instruction list, and a
        // restart is simpler to reason about than an iterator that survives
        // erasure. A function has few unrecorded allocas, so the cost is trivial.
        bool promoted_any = true;
        while (promoted_any) {
            promoted_any = false;
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                const Instruction* target = nullptr;
                for (const auto& instruction : block->instructions) {
                    if (instruction &&
                        is_promotable(*instruction, *block, *function,
                                      promote_recorded)) {
                        target = instruction.get();
                        break;
                    }
                }
                if (!target) {
                    continue;
                }
                // Walk the block in order, resolving every load to the value last
                // stored. A load before any store means the memory holds nothing
                // this pass can name, so the candidate is left alone.
                std::map<const Value*, const Value*> loaded;
                std::vector<const Instruction*> dead;
                const Value* current = nullptr;
                bool usable = true;
                for (const auto& instruction : block->instructions) {
                    if (!instruction) {
                        continue;
                    }
                    if (instruction->opcode == Opcode::Load &&
                        instruction->operands[0] == target) {
                        if (!current) {
                            usable = false;
                            break;
                        }
                        loaded[instruction.get()] = current;
                        dead.push_back(instruction.get());
                        continue;
                    }
                    if (instruction->opcode == Opcode::Store &&
                        instruction->operands[1] == target) {
                        const Value* stored = instruction->operands[0];
                        const auto found = loaded.find(stored);
                        if (found != loaded.end()) {
                            stored = found->second;
                        }
                        current = stored;
                        dead.push_back(instruction.get());
                    }
                }
                if (!usable || dead.empty()) {
                    continue;
                }
                // Rewrite the loads' uses across the whole function, because a
                // value loaded here may flow into another block.
                for (const auto& any_block : function->blocks) {
                    if (!any_block) {
                        continue;
                    }
                    for (const auto& instruction : any_block->instructions) {
                        if (!instruction) {
                            continue;
                        }
                        for (auto*& operand : instruction->operands) {
                            const auto found = loaded.find(operand);
                            if (found != loaded.end()) {
                                operand = const_cast<Value*>(found->second);
                            }
                        }
                        for (auto& incoming : instruction->incoming) {
                            const auto found = loaded.find(incoming.first);
                            if (found != loaded.end()) {
                                incoming.first =
                                    const_cast<Value*>(found->second);
                            }
                        }
                    }
                }
                dead.push_back(target);
                const auto dead_count = dead.size();
                for (const auto& any_block : function->blocks) {
                    if (!any_block) {
                        continue;
                    }
                    const auto removed = std::remove_if(
                        any_block->instructions.begin(), any_block->instructions.end(),
                        [&](const std::unique_ptr<Instruction>& instruction) {
                            return instruction &&
                                   std::find(dead.begin(), dead.end(), instruction.get()) !=
                                       dead.end();
                        });
                    any_block->instructions.erase(removed, any_block->instructions.end());
                }
                change.instructions_removed += dead_count;
                promoted_any = true;
                break;
            }
        }
    }
    return change;
}

PassChange empty_block_elimination(Module& module) {
    PassChange change;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration || function->blocks.empty()) {
            continue;
        }
        // A chain of empty blocks may collapse to one destination, so the sweep
        // repeats until a pass finds nothing.
        bool removed_any = true;
        while (removed_any) {
            removed_any = false;
            for (std::size_t index = 1; index < function->blocks.size(); ++index) {
                const auto& candidate = function->blocks[index];
                if (!candidate || candidate->instructions.size() != 1) {
                    continue;
                }
                const auto* branch = candidate->instructions.front().get();
                if (!branch || branch->opcode != Opcode::Br ||
                    branch->successors.size() != 1 || !branch->successors.front() ||
                    branch->successors.front() == candidate.get()) {
                    continue;
                }
                auto* destination = branch->successors.front();
                // A phi that names this block as its predecessor is a value tied
                // to the edge; leave the edge alone.
                bool named_by_phi = false;
                for (const auto& block : function->blocks) {
                    if (!block) {
                        continue;
                    }
                    for (const auto& instruction : block->instructions) {
                        if (!instruction || instruction->opcode != Opcode::Phi) {
                            continue;
                        }
                        for (const auto& incoming : instruction->incoming) {
                            if (incoming.second == candidate.get()) {
                                named_by_phi = true;
                            }
                        }
                    }
                }
                if (named_by_phi) {
                    continue;
                }
                // An `invoke` successor is the normal or the unwind path; moving
                // either would relocate an exception edge.
                bool invoked = false;
                for (const auto& block : function->blocks) {
                    if (!block) {
                        continue;
                    }
                    for (const auto& instruction : block->instructions) {
                        if (!instruction || instruction->opcode != Opcode::Invoke) {
                            continue;
                        }
                        for (auto* target : instruction->successors) {
                            if (target == candidate.get()) {
                                invoked = true;
                            }
                        }
                    }
                }
                if (invoked) {
                    continue;
                }
                for (const auto& block : function->blocks) {
                    if (!block) {
                        continue;
                    }
                    for (const auto& instruction : block->instructions) {
                        if (!instruction) {
                            continue;
                        }
                        for (auto*& target : instruction->successors) {
                            if (target == candidate.get()) {
                                target = destination;
                            }
                        }
                        if (instruction->opcode == Opcode::Switch) {
                            if (instruction->default_successor ==
                                candidate.get()) {
                                instruction->default_successor = destination;
                            }
                            for (auto& entry : instruction->switch_cases) {
                                if (entry.second == candidate.get()) {
                                    entry.second = destination;
                                }
                            }
                        }
                    }
                }
                function->blocks.erase(function->blocks.begin() +
                                       static_cast<std::ptrdiff_t>(index));
                ++change.instructions_removed;
                removed_any = true;
                break;
            }
        }
    }
    return change;
}

namespace {

// A pure value computation: no memory effect, no trap, no ordering.
bool is_pure_value(const Instruction& instruction) {
    if (instruction.is_volatile) {
        return false;
    }
    switch (instruction.opcode) {
    case Opcode::Add:
    case Opcode::Sub:
    case Opcode::Mul:
    case Opcode::And:
    case Opcode::Or:
    case Opcode::Xor:
    case Opcode::Shl:
    case Opcode::LShr:
    case Opcode::AShr:
    case Opcode::ICmp:
    case Opcode::FCmp:
    case Opcode::GetElementPtr:
    case Opcode::BitCast:
    case Opcode::PtrToInt:
    case Opcode::IntToPtr:
    case Opcode::ZExt:
    case Opcode::SExt:
    case Opcode::Trunc:
        return true;
    default:
        return false;
    }
}

}  // namespace

PassChange dead_code_elimination(Module& module) {
    PassChange change;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
            continue;
        }
        // Use counts include phi incoming values, which are operands of a kind.
        std::unordered_map<const Value*, std::size_t> uses;
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (!instruction) {
                    continue;
                }
                for (const auto* operand : instruction->operands) {
                    if (operand) {
                        ++uses[operand];
                    }
                }
                for (const auto& incoming : instruction->incoming) {
                    if (incoming.first) {
                        ++uses[incoming.first];
                    }
                }
            }
        }
        // Removing one instruction can orphan the ones that fed it, so the sweep
        // repeats until it finds nothing.
        bool removed_any = true;
        while (removed_any) {
            removed_any = false;
            for (const auto& block : function->blocks) {
                if (!block) {
                    continue;
                }
                const auto dead = std::find_if(
                    block->instructions.begin(), block->instructions.end(),
                    [&](const std::unique_ptr<Instruction>& instruction) {
                        if (!instruction || !is_pure_value(*instruction)) {
                            return false;
                        }
                        const auto found = uses.find(instruction.get());
                        return found == uses.end() || found->second == 0;
                    });
                if (dead == block->instructions.end()) {
                    continue;
                }
                for (const auto* operand : (*dead)->operands) {
                    if (!operand) {
                        continue;
                    }
                    const auto found = uses.find(operand);
                    if (found != uses.end() && found->second > 0) {
                        --found->second;
                    }
                }
                block->instructions.erase(dead);
                ++change.instructions_removed;
                removed_any = true;
                break;
            }
        }
    }
    return change;
}

PassChange fold_identity_casts(Module& module) {
    PassChange change;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
            continue;
        }
        // Types are canonicalised (ADR 0050), so an identity cast is one whose
        // operand's type *is* the result type — a pointer comparison, not a
        // structural walk. Collect the whole function first: a chain can cross
        // blocks, and a phi at the head of a block names its tail, so rewriting
        // one level or one block at a time leaves the phi pointing at a cast
        // that is then erased.
        std::unordered_map<const Instruction*, const Value*> identity;
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (instruction && instruction->opcode == Opcode::BitCast &&
                    instruction->operands.size() == 1 && instruction->operands[0] &&
                    instruction->operands[0]->type == instruction->type) {
                    identity[instruction.get()] = instruction->operands[0];
                }
            }
        }
        if (identity.empty()) {
            continue;
        }
        // Follow a chain of identity casts to the value that stays. The visited
        // list is a guard: a well-formed module cannot form a cycle, and a
        // malformed one is the verifier's problem rather than this pass's.
        const auto resolve = [&identity](const Value* value) {
            std::vector<const Instruction*> path;
            while (value != nullptr && value->kind == ValueKind::Instruction) {
                const auto* instruction = static_cast<const Instruction*>(value);
                const auto found = identity.find(instruction);
                if (found == identity.end()) {
                    break;
                }
                if (std::find(path.begin(), path.end(), instruction) != path.end()) {
                    break;
                }
                path.push_back(instruction);
                value = found->second;
            }
            return value;
        };
        // Every use is replaced before anything is removed, so no operand or phi
        // incoming value is ever left pointing at a dead instruction.
        for (const auto& any_block : function->blocks) {
            if (!any_block) {
                continue;
            }
            for (const auto& instruction : any_block->instructions) {
                if (!instruction) {
                    continue;
                }
                for (auto*& operand : instruction->operands) {
                    if (operand != nullptr) {
                        operand = const_cast<Value*>(resolve(operand));
                    }
                }
                for (auto& incoming : instruction->incoming) {
                    if (incoming.first != nullptr) {
                        incoming.first =
                            const_cast<Value*>(resolve(incoming.first));
                    }
                }
            }
        }
        change.instructions_removed += identity.size();
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            const auto removed = std::remove_if(
                block->instructions.begin(), block->instructions.end(),
                [&](const std::unique_ptr<Instruction>& instruction) {
                    return instruction && identity.count(instruction.get()) != 0;
                });
            block->instructions.erase(removed, block->instructions.end());
        }
    }
    return change;
}

}  // namespace krc::ir
