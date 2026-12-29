#include "backend/kr216_backend.h"

#include "debug/debug_record_text.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace krc::backend {

namespace {

constexpr std::uint32_t kSlotSize = 2;

std::string label_for(const ir::BasicBlock& block) {
    return ".L" + block.parent->name + "." + block.name;
}

// A scalar's alignment is its width, capped at the strictest alignment the
// machine gives a field, which is what Sema's `align_of` reports as
// `min(size_of, 8)` and IRGen's `ir_align_of` as the width in bytes. A wider
// integer must not be rounded down to the two-byte word: `long` is 32 bits here,
// so `struct { char c; long l; }` has `l` at 4 and the record is eight bytes, and
// the front end's `sizeof`/`offsetof` and the back end's field offset have to
// name the same bytes.
std::uint32_t type_alignment(const ir::TypePtr& type) {
    if (!type) return 1;
    switch (type->kind) {
    case ir::TypeKind::Integer:
        return std::min<std::uint32_t>(
            std::max<std::uint32_t>(1, type->bits / 8), 8);
    case ir::TypeKind::Float:
        return type->bits <= 32 ? 4 : 8;
    case ir::TypeKind::Pointer:
        return 2;
    case ir::TypeKind::Array:
        return type_alignment(type->element);
    case ir::TypeKind::Struct:
    case ir::TypeKind::Union: {
        if (type->kind == ir::TypeKind::Struct &&
            type->has_explicit_layout() && type->explicit_alignment != 0) {
            return type->explicit_alignment;
        }
        std::uint32_t alignment = 1;
        for (const auto& field : type->fields) {
            alignment = std::max(alignment, type_alignment(field));
        }
        return alignment;
    }
    default:
        return 2;
    }
}

std::uint32_t round_up(std::uint32_t value, std::uint32_t alignment) {
    return alignment == 0 ? value : (value + alignment - 1) / alignment * alignment;
}

std::uint32_t type_size(const ir::TypePtr& type) {
    if (!type) return 0;
    switch (type->kind) {
    case ir::TypeKind::Void:
        return 0;
    case ir::TypeKind::Integer:
        return static_cast<std::uint32_t>(std::max<std::uint64_t>(1, type->bits / 8));
    case ir::TypeKind::Float:
        return static_cast<std::uint32_t>(std::max<std::uint64_t>(4, type->bits / 8));
    case ir::TypeKind::Pointer:
        return 2;
    case ir::TypeKind::Array:
        return type_size(type->element) * static_cast<std::uint32_t>(type->count);
    case ir::TypeKind::Struct: {
        if (type->has_explicit_layout()) {
            return type->explicit_size;
        }
        std::uint32_t size = 0;
        std::uint32_t alignment = 1;
        for (const auto& field : type->fields) {
            const auto field_alignment = type_alignment(field);
            alignment = std::max(alignment, field_alignment);
            size = round_up(size, field_alignment);
            size += type_size(field);
        }
        return round_up(size, alignment);
    }
    case ir::TypeKind::Union: {
        std::uint32_t size = 0;
        for (const auto& field : type->fields) {
            size = std::max(size, type_size(field));
        }
        return size;
    }
    default:
        return 2;
    }
}

bool is_aggregate(const ir::TypePtr& type) {
    return type && (type->kind == ir::TypeKind::Struct ||
                    type->kind == ir::TypeKind::Union);
}

// A record whose Sema layout needed explicit offsets (G-244 legacy bit-field
// shapes), or an array/record containing one. Only these get byte-exact odd
// copy tails; every other record keeps the historical word-granular loops.
bool has_explicit_record_layout(const ir::TypePtr& type) {
    if (!type) return false;
    if (type->has_explicit_layout()) return true;
    if (type->kind == ir::TypeKind::Array) {
        return has_explicit_record_layout(type->element);
    }
    if (type->kind == ir::TypeKind::Struct ||
        type->kind == ir::TypeKind::Union) {
        for (const auto& field : type->fields) {
            if (has_explicit_record_layout(field)) return true;
        }
    }
    return false;
}

bool is_wide(const ir::TypePtr& type) {
    return type && type->kind == ir::TypeKind::Integer && type->bits > 16;
}

std::uint32_t word_count(const ir::TypePtr& type) {
    if (is_aggregate(type)) return 1;  // a hidden pointer
    return (type_size(type) + 1) / 2;
}

std::string debug_type_name(const ir::TypePtr& type) {
    auto name = ir::type_to_string(type);
    name.erase(std::remove(name.begin(), name.end(), '%'), name.end());
    std::replace(name.begin(), name.end(), ' ', '_');
    return name;
}

bool returns_aggregate(const ir::Function& function) {
    return function.type && !function.type->variadic &&
           is_aggregate(function.type->return_type);
}

// The byte offset of a record's field. Each field starts at the next multiple of
// its own alignment, the rule `type_size` lays the record out with; summing the
// preceding fields' sizes alone puts a field that follows a narrower one at the
// wrong byte on a padded layout.
std::uint32_t field_offset(const ir::TypePtr& record, std::size_t index) {
    if (record->has_explicit_layout() &&
        index < record->field_offsets.size()) {
        return record->field_offsets[index];
    }
    std::uint32_t offset = 0;
    for (std::size_t field = 0; field < index; ++field) {
        offset = round_up(offset, type_alignment(record->fields[field]));
        offset += type_size(record->fields[field]);
    }
    return round_up(offset, type_alignment(record->fields[index]));
}

struct ArgClass {
    const ir::Value* value = nullptr;
    std::uint32_t words = 1;
    std::uint32_t first_register = 0;
    std::uint32_t first_stack_word = 0;
    std::uint32_t fp_register = 0;
    bool on_stack = false;
    bool aggregate = false;
    bool floating = false;
};

std::vector<ArgClass> classify_arguments(const std::vector<const ir::Value*>& values,
                                         bool variadic) {
    std::vector<ArgClass> result;
    result.reserve(values.size());
    std::uint32_t registers = 0;
    std::uint32_t stack_words = 0;
    std::uint32_t fp_registers = 0;
    bool spilled = variadic;
    for (const auto* value : values) {
        ArgClass argument;
        argument.value = value;
        argument.aggregate = value && is_aggregate(value->type);
        argument.words = value ? word_count(value->type) : 1;
        if (value && ir::is_float(value->type)) {
            if (!spilled && fp_registers < 2) {
                argument.floating = true;
                argument.fp_register = fp_registers++;
                result.push_back(argument);
                continue;
            }
            argument.floating = true;
            argument.on_stack = true;
            argument.words = 4;
            argument.first_stack_word = stack_words;
            stack_words += 4;
            result.push_back(argument);
            continue;
        }
        if (!spilled && registers + argument.words <= 4) {
            argument.first_register = registers;
            registers += argument.words;
        } else {
            spilled = true;
            argument.on_stack = true;
            argument.first_stack_word = stack_words;
            stack_words += argument.words;
        }
        result.push_back(argument);
    }
    return result;
}

struct ByteSlotPlan {
    std::unordered_map<const ir::Instruction*, std::uint32_t> slots;
    // The interval that last owned each colour, so a detector can tell a value
    // whose home no later interval can reuse from one whose home they can. The
    // answer depends on the colour index and the interval order, never on the
    // base the plan was computed with.
    std::unordered_map<std::uint32_t, const ir::Instruction*> last_owner;
    std::uint32_t next_offset = 0;
};

// A memory access whose address is a constant-offset GEP with one use is emitted
// as a memory operand off the GEP's base, and the GEP itself is never materialized.
// The base's value therefore has to stay live until the access. Both loads and
// stores fold; a loaded value's type has to fit the word loads this backend emits.
struct FoldedGeps {
    // GEP instruction -> (fully resolved base value, constant byte offset).
    std::unordered_map<const ir::Instruction*,
                       std::pair<const ir::Value*, std::int64_t>>
        locations;
    // Pointer-to-pointer bitcasts that existed only as the base of a folded
    // GEP. The GEP names their operand directly, so the cast needs no frame
    // value and emits no code.
    std::unordered_set<const ir::Instruction*> elided_casts;
};

FoldedGeps collect_folded_geps(const ir::Function& function, bool fold_casts) {
    std::unordered_map<const ir::Value*, std::size_t> address_uses;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            for (const auto* operand : instruction->operands) {
                if (operand) {
                    ++address_uses[operand];
                }
            }
        }
    }
    std::unordered_map<const ir::Instruction*, const ir::Instruction*> previous;
    for (const auto& block : function.blocks) {
        const ir::Instruction* prior = nullptr;
        for (const auto& instruction : block->instructions) {
            if (prior != nullptr) {
                previous.emplace(instruction.get(), prior);
            }
            prior = instruction.get();
        }
        prior = nullptr;
    }
    FoldedGeps folded;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            // The GEP is the address operand of a store or a scalar load. A
            // load's type must be one the word-load path emits; stores keep the
            // narrower stored-value restriction they always had.
            const ir::Instruction* gep = nullptr;
            bool load_user = false;
            if (instruction->opcode == ir::Opcode::Store &&
                instruction->operands.size() > 1) {
                const auto* type = instruction->operands[0] != nullptr
                                       ? instruction->operands[0]->type
                                       : nullptr;
                if (!type || ir::is_float(type) || is_aggregate(type) ||
                    type_size(type) > 4) {
                    continue;
                }
                gep = dynamic_cast<const ir::Instruction*>(
                    instruction->operands[1]);
            } else if (instruction->opcode == ir::Opcode::Load &&
                       !instruction->operands.empty()) {
                const auto* type = instruction->type;
                if (!type || ir::is_float(type) || is_aggregate(type) ||
                    type_size(type) > 4 || type_size(type) == 0) {
                    continue;
                }
                load_user = true;
                gep = dynamic_cast<const ir::Instruction*>(
                    instruction->operands[0]);
            } else {
                continue;
            }
            if (!gep || gep->opcode != ir::Opcode::GetElementPtr ||
                gep->operands.size() != 2 || !gep->source_type ||
                address_uses[gep] != 1) {
                continue;
            }
            const auto* index =
                dynamic_cast<const ir::ConstantInt*>(gep->operands[1]);
            if (!index || type_size(gep->source_type) != 1) {
                continue;
            }
            const auto offset = static_cast<std::int64_t>(index->value);
            if (offset < -32768 || offset > 32767) {
                continue;
            }
            if (load_user) {
                // The assembler's bracketed displacement spelling for LD/LDB
                // is `[Rb+d8]` (non-negative); every word the load touches has
                // to stay in that range, so a negative offset keeps the GEP.
                const auto width = static_cast<std::int64_t>(
                    type_size(instruction->type));
                if (offset < 0 || offset + width - 1 > 127) {
                    continue;
                }
            }
            const ir::Value* base = gep->operands[0];
            const ir::Instruction* expected_next = gep;
            while (fold_casts) {
                const auto* cast =
                    dynamic_cast<const ir::Instruction*>(base);
                if (cast == nullptr ||
                    previous[expected_next] != cast ||
                    cast->opcode != ir::Opcode::BitCast ||
                    cast->operands.size() != 1 || address_uses[cast] != 1 ||
                    cast->operands[0] == nullptr ||
                    cast->operands[0]->type == nullptr || cast->type == nullptr ||
                    cast->operands[0]->type->kind != ir::TypeKind::Pointer ||
                    cast->type->kind != ir::TypeKind::Pointer ||
                    type_size(cast->operands[0]->type) != type_size(cast->type)) {
                    break;
                }
                folded.elided_casts.insert(cast);
                expected_next = cast;
                base = cast->operands[0];
            }
            folded.locations.emplace(gep, std::make_pair(base, offset));
        }
    }
    return folded;
}

// Identity-valued instructions the emitter resolves to another value instead of
// giving them a frame home: an integer bitcast whose source and result have the
// same width (the same machine word under another signedness), a pointer-to-
// pointer bitcast (both pointers are one kr216 word), and a getelementptr whose
// constant indices are all zero (the address of the base object). Storage and
// arithmetic are word-based, comparisons name their predicate, extensions name
// their opcode and memory accesses name their pointer, so the type change the
// cast records reaches no instruction. This is a lowering decision, not an IR
// rewrite: the verifier still requires the instruction for its type rules.
//
// `constants` holds the value of an identity cast of a literal or null, so a
// consumer can name a constant register or immediate without a load.
struct FoldedRenames {
    std::unordered_map<const ir::Instruction*, const ir::Value*> renames;
    std::unordered_map<const ir::Instruction*, std::int64_t> constants;
};

FoldedRenames collect_folded_renames(const ir::Function& function) {
    FoldedRenames folded;
    for (const auto& block : function.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (!instruction || instruction->operands.empty()) {
                continue;
            }
            if (instruction->opcode == ir::Opcode::BitCast) {
                if (instruction->operands.size() != 1 ||
                    instruction->operands[0] == nullptr ||
                    instruction->type == nullptr ||
                    instruction->operands[0]->type == nullptr) {
                    continue;
                }
                const ir::Value* operand = instruction->operands[0];
                const bool integer_same_width =
                    ir::is_integer(instruction->type) &&
                    ir::is_integer(operand->type) &&
                    instruction->type->bits == operand->type->bits &&
                    instruction->type->bits > 0 &&
                    instruction->type->bits <= 64;
                const bool pointer_same_size =
                    instruction->type->kind == ir::TypeKind::Pointer &&
                    operand->type->kind == ir::TypeKind::Pointer &&
                    type_size(instruction->type) == type_size(operand->type);
                if (!integer_same_width && !pointer_same_size) {
                    continue;
                }
                if (operand->kind == ir::ValueKind::ConstantInt) {
                    folded.constants.emplace(
                        instruction.get(),
                        static_cast<const ir::ConstantInt*>(operand)->value);
                    continue;
                }
                if (operand->kind == ir::ValueKind::ConstantNull ||
                    operand->kind == ir::ValueKind::ConstantUndef) {
                    folded.constants.emplace(instruction.get(), 0);
                    continue;
                }
                if (operand->kind == ir::ValueKind::Instruction ||
                    operand->kind == ir::ValueKind::Parameter ||
                    operand->kind == ir::ValueKind::Global ||
                    operand->kind == ir::ValueKind::Function) {
                    folded.renames.emplace(instruction.get(), operand);
                }
                continue;
            }
            if (instruction->opcode == ir::Opcode::GetElementPtr) {
                if (instruction->operands.size() < 2 ||
                    instruction->operands[0] == nullptr ||
                    instruction->operands[0]->type == nullptr ||
                    instruction->type == nullptr ||
                    instruction->type->kind != ir::TypeKind::Pointer ||
                    instruction->operands[0]->type->kind != ir::TypeKind::Pointer) {
                    continue;
                }
                // A GEP whose indices all select the base object is the base
                // address under (possibly) another pointer type. A nonzero
                // index, or one the front end did not fold to a constant,
                // leaves the GEP a real address calculation.
                bool zero_offset = true;
                for (std::size_t index = 1;
                     index < instruction->operands.size(); ++index) {
                    const auto* constant = dynamic_cast<const ir::ConstantInt*>(
                        instruction->operands[index]);
                    if (constant == nullptr || constant->value != 0) {
                        zero_offset = false;
                        break;
                    }
                }
                if (zero_offset) {
                    folded.renames.emplace(instruction.get(),
                                           instruction->operands[0]);
                }
            }
        }
    }
    // A chain of renames is still one rename, or one constant when it ends at a
    // literal. Resolve chains here so every read has one step to follow.
    for (int pass = 0; pass < 64; ++pass) {
        bool changed = false;
        for (auto entry = folded.renames.begin();
             entry != folded.renames.end();) {
            const ir::Value* operand = entry->second;
            if (operand != nullptr &&
                operand->kind == ir::ValueKind::Instruction) {
                const auto constant = folded.constants.find(
                    static_cast<const ir::Instruction*>(operand));
                if (constant != folded.constants.end()) {
                    folded.constants.emplace(entry->first, constant->second);
                    entry = folded.renames.erase(entry);
                    changed = true;
                    continue;
                }
            }
            ++entry;
        }
        if (!changed) {
            break;
        }
    }
    return folded;
}

ByteSlotPlan plan_two_byte_value_slots(
    const ir::Function& function, std::uint32_t base, const FoldedGeps& folded,
    const FoldedRenames& folded_renames) {
    std::unordered_map<const ir::Value*, std::size_t> first;
    std::unordered_map<const ir::Value*, std::size_t> last;
    // A read that names an elided rename reads its operand where the consumer
    // stands, not where the elided instruction stands. Liveness follows the
    // resolved value, or the operand's colour could be reused before the real
    // read and the consumer would read a later value from the same slot.
    const auto live_value = [&](const ir::Value* value) -> const ir::Value* {
        std::size_t guard = 0;
        while (value != nullptr && value->kind == ir::ValueKind::Instruction &&
               guard++ < 64) {
            const auto* instruction = static_cast<const ir::Instruction*>(value);
            const auto rename = folded_renames.renames.find(instruction);
            if (rename == folded_renames.renames.end()) {
                break;
            }
            value = rename->second;
        }
        return value;
    };
    const auto record_use = [&](const ir::Value* value, std::size_t at) {
        const auto* live = live_value(value);
        if (live == nullptr) {
            return;
        }
        const auto inserted = first.emplace(live, at);
        if (inserted.second) {
            last[live] = at;
        } else {
            last[live] = std::max(last[live], at);
        }
    };
    std::size_t position = 0;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (folded.elided_casts.count(instruction.get()) == 0 &&
                folded.locations.count(instruction.get()) == 0 &&
                folded_renames.renames.count(instruction.get()) == 0 &&
                folded_renames.constants.count(instruction.get()) == 0 &&
                instruction->opcode != ir::Opcode::Alloca &&
                instruction->type && !ir::is_void(instruction->type)) {
                first[instruction.get()] = position;
                last[instruction.get()] = position;
            }
            for (const auto* operand : instruction->operands) {
                record_use(operand, position);
                // A folded address reads its base value, not the GEP's home, so
                // the base is live at the access even though no operand names it.
                if (operand != nullptr &&
                    operand->kind == ir::ValueKind::Instruction) {
                    const auto* address =
                        static_cast<const ir::Instruction*>(operand);
                    const auto located = folded.locations.find(address);
                    if (located != folded.locations.end()) {
                        record_use(located->second.first, position);
                    }
                }
            }
            for (const auto& incoming : instruction->incoming) {
                record_use(incoming.first, position);
            }
            ++position;
        }
    }

    struct Interval {
        const ir::Instruction* instruction;
        std::size_t block;
        std::size_t first;
        std::size_t last;
    };
    std::vector<Interval> intervals;
    for (std::size_t block_index = 0; block_index < function.blocks.size();
         ++block_index) {
        for (const auto& instruction : function.blocks[block_index]->instructions) {
            if (folded.elided_casts.count(instruction.get()) != 0 ||
                folded.locations.count(instruction.get()) != 0 ||
                folded_renames.renames.count(instruction.get()) != 0 ||
                folded_renames.constants.count(instruction.get()) != 0 ||
                instruction->opcode == ir::Opcode::Alloca ||
                !instruction->type || ir::is_void(instruction->type) ||
                type_size(instruction->type) != kSlotSize) {
                continue;
            }
            intervals.push_back(
                Interval{instruction.get(), block_index, first[instruction.get()],
                         last[instruction.get()]});
        }
    }
    std::stable_sort(intervals.begin(), intervals.end(),
                     [](const Interval& left, const Interval& right) {
                         return left.first < right.first;
                     });

    ByteSlotPlan plan;
    plan.next_offset = base;
    std::vector<std::size_t> expiry;
    std::vector<std::size_t> slot_block;
    for (const auto& interval : intervals) {
        std::uint32_t assigned = plan.next_offset;
        for (std::size_t slot = 0; slot < expiry.size(); ++slot) {
            if (slot_block[slot] == interval.block &&
                expiry[slot] < interval.first) {
                assigned = base + static_cast<std::uint32_t>(slot * kSlotSize);
                expiry[slot] = interval.last;
                break;
            }
        }
        if (assigned == plan.next_offset) {
            expiry.push_back(interval.last);
            slot_block.push_back(interval.block);
            plan.next_offset =
                base + static_cast<std::uint32_t>(expiry.size() * kSlotSize);
        }
        plan.slots[interval.instruction] = assigned;
        plan.last_owner[assigned] = interval.instruction;
    }
    return plan;
}

// A parameter that CIRGen lowers to a store-only alloca can use its ABI
// parameter home instead of a second frame word. The predicate is the narrow
// one the kr232 backend uses: the function is non-variadic with at most four
// parameters, every parameter is one kr216 word and not floating point, the
// alloca is in the entry block, and its one non-debug use is a store of exactly
// the matching parameter, in the entry block. A load, GEP, bitcast, call
// argument, PHI edge, second store or any other operand shape leaves it alone.
// A missed optimization is preferable to a wrong frame offset.
struct ParameterAllocaAlias {
    const ir::Value* source = nullptr;
    const ir::Instruction* store = nullptr;
};

using ParameterAllocaAliases =
    std::unordered_map<const ir::Instruction*, ParameterAllocaAlias>;

bool is_one_word_parameter(const ir::TypePtr& type) {
    // Floats travel in F0/F1 and a by-value record travels as a hidden
    // pointer; neither is a plain two-byte integer or pointer home.
    return type && !ir::is_float(type) && !is_aggregate(type) &&
           type_size(type) == kSlotSize;
}

ParameterAllocaAliases parameter_alloca_aliases(const ir::Function& function) {
    ParameterAllocaAliases aliases;
    if (function.parameters.empty() || function.blocks.empty() ||
        returns_aggregate(function) ||
        (function.type != nullptr && function.type->variadic) ||
        function.parameters.size() > 4) {
        return aliases;
    }
    std::unordered_set<const ir::Value*> parameters;
    for (const auto& parameter : function.parameters) {
        if (parameter == nullptr || !is_one_word_parameter(parameter->type)) {
            return aliases;
        }
        parameters.insert(parameter.get());
    }
    const ir::BasicBlock* entry = function.blocks.front().get();
    // Every operand and every incoming edge counts as a use, so an operand
    // shape the detector does not understand refuses the candidate instead of
    // escaping the scan.
    std::unordered_map<const ir::Instruction*, std::size_t> use_count;
    std::unordered_map<const ir::Instruction*, const ir::Instruction*> store;
    std::unordered_map<const ir::Instruction*, const ir::BasicBlock*> store_block;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr) {
                continue;
            }
            for (std::size_t index = 0; index < instruction->operands.size();
                 ++index) {
                const auto* operand = instruction->operands[index];
                if (operand == nullptr ||
                    operand->kind != ir::ValueKind::Instruction) {
                    continue;
                }
                const auto* alloca = dynamic_cast<const ir::Instruction*>(operand);
                if (alloca == nullptr || alloca->opcode != ir::Opcode::Alloca) {
                    continue;
                }
                ++use_count[alloca];
                if (instruction->opcode == ir::Opcode::Store && index == 1) {
                    store.emplace(alloca, instruction.get());
                    store_block.emplace(alloca, block.get());
                }
            }
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first != nullptr &&
                    incoming.first->kind == ir::ValueKind::Instruction) {
                    const auto* alloca =
                        dynamic_cast<const ir::Instruction*>(incoming.first);
                    if (alloca != nullptr &&
                        alloca->opcode == ir::Opcode::Alloca) {
                        ++use_count[alloca];
                    }
                }
            }
        }
    }
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr ||
                instruction->opcode != ir::Opcode::Alloca ||
                block.get() != entry || instruction->allocated_type == nullptr ||
                !is_one_word_parameter(instruction->allocated_type)) {
                continue;
            }
            if (use_count[instruction.get()] != 1) {
                continue;
            }
            const auto store_it = store.find(instruction.get());
            if (store_it == store.end() || store_it->second == nullptr ||
                store_it->second->operands.size() < 2) {
                continue;
            }
            if (store_block[instruction.get()] != entry) {
                continue;
            }
            const ir::Value* source = store_it->second->operands[0];
            if (source == nullptr || parameters.count(source) == 0) {
                continue;
            }
            // The alloca must be the one CIRGen created for that parameter
            // (`<name>.addr`). That refuses a store of one parameter into
            // another variable's alloca, and it refuses the by-value record
            // parameter's `<name>.indirect` hidden-pointer spill, which is not
            // the parameter itself.
            if (instruction->name != source->name + ".addr") {
                continue;
            }
            aliases.emplace(instruction.get(),
                            ParameterAllocaAlias{source, store_it->second});
        }
    }
    return aliases;
}

// The debug name of a recorded source-variable alloca: the name with the `.addr`
// marker removed (`x.addr` -> `x`), and nothing when the debug record would not
// accept the name. A shadowed declaration's `<variable>.addr.<n>` keeps its
// distinguishing numeric suffix. The detector and the `.debug_var` emitter share
// this, so an alloca is coalesced only when it owns a record whose offset moves
// with it.
std::optional<std::string> recorded_variable_name(const std::string& alloca_name) {
    const std::string marker = ".addr";
    const auto at = alloca_name.find(marker);
    if (at == std::string::npos || at == 0) {
        return std::nullopt;
    }
    const std::string tail = alloca_name.substr(at + marker.size());
    if (!tail.empty()) {
        const bool trailing_suffix =
            tail.front() == '.' && tail.size() > 1 &&
            std::all_of(tail.begin() + 1, tail.end(), [](char character) {
                return std::isdigit(static_cast<unsigned char>(character)) != 0;
            });
        if (!trailing_suffix) {
            return std::nullopt;
        }
    }
    std::string variable = alloca_name;
    variable.erase(at, marker.size());
    return variable;
}

// A candidate's allocated type: exactly one kr216 word, an integer (not
// floating point) or a pointer. Records, arrays and wider integers reserve more
// than the value's colour slot and are outside this phase.
bool is_one_word_value(const ir::TypePtr& type) {
    return type != nullptr && type->kind != ir::TypeKind::Float &&
           type->kind != ir::TypeKind::Array && !is_aggregate(type) &&
           type_size(type) == kSlotSize;
}

// True for the opcodes whose emitter case materialises its result into the
// value's frame home. A value from any other case leaves its home unwritten, so a
// coalesced debug record would name a slot the function never writes: `Phi` is
// not lowered on kr216, `Alloca` is an address the emitter never stores, and the
// control-flow opcodes write no result. A comparison that a conditional branch
// fuses and a GEP that a store folds are not emitted either, but neither can be a
// store's value here: both require their single use to be the consumer, and the
// store is a second use.
bool stores_result_in_home(ir::Opcode opcode) {
    switch (opcode) {
        case ir::Opcode::VaStart:
        case ir::Opcode::Load:
        case ir::Opcode::Add:
        case ir::Opcode::Sub:
        case ir::Opcode::Mul:
        case ir::Opcode::And:
        case ir::Opcode::Or:
        case ir::Opcode::Xor:
        case ir::Opcode::Shl:
        case ir::Opcode::LShr:
        case ir::Opcode::AShr:
        case ir::Opcode::UDiv:
        case ir::Opcode::SDiv:
        case ir::Opcode::URem:
        case ir::Opcode::SRem:
        case ir::Opcode::FCmp:
        case ir::Opcode::ICmp:
        case ir::Opcode::FPToSI:
        case ir::Opcode::FPToUI:
        case ir::Opcode::BitCast:
        case ir::Opcode::PtrToInt:
        case ir::Opcode::IntToPtr:
        case ir::Opcode::ZExt:
        case ir::Opcode::SExt:
        case ir::Opcode::Trunc:
        case ir::Opcode::GetElementPtr:
        case ir::Opcode::Call:
        case ir::Opcode::Invoke:
        case ir::Opcode::LandingPad:
            return true;
        default:
            return false;
    }
}

// A source variable whose recorded `<variable>.addr` alloca has exactly one use,
// a store, can use the home of the SSA instruction defined immediately before
// that store instead of a frame word of its own. The alloca's word and the copy
// store then disappear and the variable's debug record names the slot the value
// already writes.
//
// The safety condition is free-pinning: the value must be the last owner of its
// colour in `plan_two_byte_value_slots`. The plan reuses a colour only inside the
// block that first took it and only when the current owner's expiry is before the
// next interval's start, so a last owner's home is final for the rest of the
// function and every later read of the value reads the value. A candidate that is
// not the last owner is refused, never pinned.
//
// This is the single detector both layout paths use: `layout_function` skips the
// words it returns, and the emitter skips their copy stores. Every clause is
// conservative; a missed optimisation is preferable to a wrong debug offset.
struct SsaAllocaAlias {
    const ir::Instruction* source = nullptr;
    const ir::Instruction* store = nullptr;
};

using SsaAllocaAliases =
    std::unordered_map<const ir::Instruction*, SsaAllocaAlias>;

SsaAllocaAliases ssa_alloca_aliases(const ir::Function& function) {
    SsaAllocaAliases aliases;
    if (function.blocks.empty()) {
        return aliases;
    }
    // A variadic frame passes every argument on the stack and an EH frame
    // reserves an unwind scratch; this backend's one-word plan does not model
    // either reliably, so those functions are refused whole.
    if (function.type != nullptr && function.type->variadic) {
        return aliases;
    }
    bool eh_function = false;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            eh_function = eh_function ||
                          instruction->opcode == ir::Opcode::LandingPad ||
                          instruction->opcode == ir::Opcode::Invoke;
        }
    }
    if (eh_function) {
        return aliases;
    }
    const auto parameter_aliases = parameter_alloca_aliases(function);
    std::unordered_set<std::string> parameter_names;
    for (const auto& parameter : function.parameters) {
        if (parameter != nullptr) {
            parameter_names.insert(parameter->name);
        }
    }
    const auto folded_geps = collect_folded_geps(function, false);
    const auto folded_renames = collect_folded_renames(function);
    // The last owner of each colour, from a plan run at any base: the reuse
    // decision compares colour indices, so the answer is base-independent.
    const auto plan =
        plan_two_byte_value_slots(function, 0, folded_geps, folded_renames);

    std::unordered_map<const ir::Instruction*, std::size_t> position;
    std::size_t next_position = 0;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            position.emplace(instruction.get(), next_position++);
        }
    }

    std::unordered_map<const ir::Instruction*, std::size_t> use_count;
    std::unordered_map<const ir::Instruction*, const ir::Instruction*> store;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr) {
                continue;
            }
            for (std::size_t index = 0; index < instruction->operands.size();
                 ++index) {
                const auto* operand = instruction->operands[index];
                if (operand == nullptr ||
                    operand->kind != ir::ValueKind::Instruction) {
                    continue;
                }
                const auto* alloca = dynamic_cast<const ir::Instruction*>(operand);
                if (alloca == nullptr || alloca->opcode != ir::Opcode::Alloca) {
                    continue;
                }
                ++use_count[alloca];
                if (instruction->opcode == ir::Opcode::Store && index == 1) {
                    store.emplace(alloca, instruction.get());
                }
            }
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first != nullptr &&
                    incoming.first->kind == ir::ValueKind::Instruction) {
                    const auto* alloca =
                        dynamic_cast<const ir::Instruction*>(incoming.first);
                    if (alloca != nullptr &&
                        alloca->opcode == ir::Opcode::Alloca) {
                        ++use_count[alloca];
                    }
                }
            }
        }
    }

    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode != ir::Opcode::Alloca ||
                !instruction->allocated_type) {
                continue;
            }
            const auto recorded = recorded_variable_name(instruction->name);
            if (!recorded) {
                continue;
            }
            if (parameter_aliases.count(instruction.get()) != 0 ||
                parameter_names.count(*recorded) != 0) {
                continue;
            }
            // Clause: exactly one non-debug use, and it is a non-volatile store
            // whose address operand is this alloca.
            if (use_count[instruction.get()] != 1) {
                continue;
            }
            const auto store_it = store.find(instruction.get());
            if (store_it == store.end()) {
                continue;
            }
            const ir::Instruction* store_instruction = store_it->second;
            if (store_instruction == nullptr ||
                store_instruction->operands.size() != 2 ||
                store_instruction->is_volatile) {
                continue;
            }
            // Clause: the stored value is an SSA instruction defined immediately
            // before the store in the same block. An identity value there (an
            // integer or pointer bitcast, or a zero-offset GEP) is a rename: the
            // variable takes the frame home of the instruction it resolves to.
            // The *rename* must be adjacent to the store, as before; the resolved
            // source may be defined earlier because the plan's liveness follows
            // the store's read through the rename.
            const ir::Value* stored = store_instruction->operands[0];
            if (stored == nullptr ||
                stored->kind != ir::ValueKind::Instruction) {
                continue;
            }
            const auto* stored_instruction =
                static_cast<const ir::Instruction*>(stored);
            if (stored_instruction->parent != store_instruction->parent) {
                continue;
            }
            const auto definition = position.find(stored_instruction);
            const auto use = position.find(store_instruction);
            if (definition == position.end() || use == position.end() ||
                definition->second + 1 != use->second) {
                continue;
            }
            // Resolve identity renames to the instruction that owns the home. A
            // chain ending at a literal owns no frame word and is refused.
            const ir::Value* resolved = stored_instruction;
            for (std::size_t guard = 0; guard < 64; ++guard) {
                if (resolved == nullptr ||
                    resolved->kind != ir::ValueKind::Instruction) {
                    break;
                }
                const auto* resolved_instruction =
                    static_cast<const ir::Instruction*>(resolved);
                if (folded_renames.constants.count(resolved_instruction) != 0) {
                    resolved = nullptr;
                    break;
                }
                const auto rename =
                    folded_renames.renames.find(resolved_instruction);
                if (rename == folded_renames.renames.end()) {
                    break;
                }
                resolved = rename->second;
            }
            if (resolved == nullptr ||
                resolved->kind != ir::ValueKind::Instruction) {
                continue;
            }
            const auto* source = static_cast<const ir::Instruction*>(resolved);
            if (source->parent != store_instruction->parent ||
                !stores_result_in_home(source->opcode) ||
                folded_renames.renames.count(source) != 0 ||
                folded_renames.constants.count(source) != 0 ||
                folded_geps.locations.count(source) != 0) {
                continue;
            }
            // Clause: one kr216 word, not floating point, a record, an array or a
            // wider integer. A same-size rename (a pointer cast to another
            // pointer type) has the same word representation; a value stored
            // without a rename still has to carry the exact allocated type.
            if (!is_one_word_value(instruction->allocated_type) ||
                source->type == nullptr ||
                !is_one_word_value(source->type) ||
                type_size(source->type) !=
                    type_size(instruction->allocated_type)) {
                continue;
            }
            if (source == stored_instruction &&
                !ir::same_type(source->type, instruction->allocated_type)) {
                continue;
            }
            // Clause: free-pinning. The value must be the last owner of its
            // colour, or a later interval would write the variable's home.
            const auto slot = plan.slots.find(source);
            if (slot == plan.slots.end()) {
                continue;
            }
            const auto owner = plan.last_owner.find(slot->second);
            if (owner == plan.last_owner.end() || owner->second != source) {
                continue;
            }
            aliases.emplace(instruction.get(),
                            SsaAllocaAlias{source, store_instruction});
        }
    }
    return aliases;
}

}  // namespace

bool kr216_gep_address(const ir::Instruction& instruction,
                       Kr216GepAddress& address, std::string& error) {
    address = Kr216GepAddress{};
    ir::TypePtr current = instruction.source_type;
    for (std::size_t index = 1; index < instruction.operands.size(); ++index) {
        const auto* constant =
            dynamic_cast<const ir::ConstantInt*>(instruction.operands[index]);
        if (!constant) {
            std::uint32_t stride = 0;
            if (index == 1) {
                // A pointer's own element: `gep T, base, i` advances by
                // `sizeof(T)` per step.
                stride = type_size(current);
            } else if (current && current->kind == ir::TypeKind::Array) {
                // `gep [N x T], base, 0, i` selects array element `i`; stride by
                // the element, not by the whole array.
                stride = type_size(current->element);
                current = current->element;
            } else {
                error = "kr216 dynamic GEP index does not select an array element";
                return false;
            }
            if (!address.dynamic) {
                address.dynamic = true;
                address.element_size = stride;
                address.dynamic_operand = index;
            }
            address.dynamic_indices.push_back({stride, index});
            continue;
        }
        const auto element = constant->value;
        if (index == 1) {
            address.offset += static_cast<std::uint32_t>(
                element * static_cast<std::int64_t>(type_size(current)));
            continue;
        }
        if (current && current->kind == ir::TypeKind::Array) {
            address.offset += static_cast<std::uint32_t>(
                element * static_cast<std::int64_t>(type_size(current->element)));
            current = current->element;
            continue;
        }
        if (current && current->kind == ir::TypeKind::Struct) {
            if (element < 0 || static_cast<std::size_t>(element) >= current->fields.size()) {
                error = "kr216 GEP struct index is out of range";
                return false;
            }
            address.offset += field_offset(current, static_cast<std::size_t>(element));
            current = current->fields[static_cast<std::size_t>(element)];
            continue;
        }
        error = "kr216 GEP index does not select an aggregate element";
        return false;
    }
    return true;
}

bool kr216_gep_offset(const ir::Instruction& instruction, std::uint32_t& offset,
                      std::string& error) {
    Kr216GepAddress address;
    if (!kr216_gep_address(instruction, address, error)) {
        return false;
    }
    if (address.dynamic) {
        error = "kr216 dynamic GEP indices are not implemented";
        return false;
    }
    offset = address.offset;
    return true;
}

Kr216Backend::Kr216Backend(const ir::Module& module, const target::TargetProfile& profile,
                           OptimizationLevel level, std::string source_name)
    : module_(module),
      profile_(profile),
      level_(level),
      source_name_(std::move(source_name)) {}

std::string Kr216Backend::make_debug_label_prefix() const {
    // The linker resolves every bridge label through one name-keyed map where the
    // first definition wins (linker.cpp attach_kdbg), so a label that can appear
    // in more than one object must be unique per object. The prefix is an FNV-1a
    // hash of this translation unit's identity: its recorded source name and the
    // names and linkages of every function and global it lowers. Two units that
    // both define an internal `helper` or `counter` therefore get different
    // labels, and their records resolve to their own addresses. Compiled text is
    // deterministic, so this is too.
    //
    // A translation unit compiled twice from identical text gets the same prefix:
    // nothing in the object can tell those two apart, and linking the same input
    // twice is already an error for its external symbols.
    std::uint32_t hash = 2166136261u;
    const auto mix = [&hash](std::string_view text) {
        for (const char character : text) {
            hash ^= static_cast<std::uint8_t>(character);
            hash *= 16777619u;
        }
        hash ^= 0xFFu;
        hash *= 16777619u;
    };
    mix(source_name_);
    for (const auto& function : module_.functions()) {
        if (!function) continue;
        mix(function->name);
        mix(function->linkage == ir::Linkage::Internal ? "i" : "e");
        if (function->definition.valid()) mix(function->definition.file);
    }
    for (const auto& global : module_.globals()) {
        if (!global) continue;
        mix(global->name);
        mix(global->internal ? "i" : "e");
    }
    static constexpr char kHex[] = "0123456789abcdef";
    std::string prefix(8, '0');
    for (std::size_t index = prefix.size(); index > 0; --index) {
        prefix[index - 1] = kHex[hash & 0xFu];
        hash >>= 4;
    }
    return prefix;
}

Kr216Backend::FrameLayout Kr216Backend::layout_function(const ir::Function& function,
                                                        std::string& error) const {
    FrameLayout layout;
    std::uint32_t offset = 0;
    if (returns_aggregate(function)) {
        offset = round_up(offset, 2);
        layout.return_pointer = offset;
        layout.has_return_pointer = true;
        offset += kSlotSize;
    }
    const bool has_landing_pad = std::any_of(
        function.blocks.begin(), function.blocks.end(),
        [](const std::unique_ptr<ir::BasicBlock>& block) {
            return std::any_of(
                block->instructions.begin(), block->instructions.end(),
                [](const std::unique_ptr<ir::Instruction>& instruction) {
                    return instruction->opcode == ir::Opcode::LandingPad;
                });
        });
    if (has_landing_pad) {
        offset = round_up(offset, 2);
        layout.eh_scratch = offset;
        layout.has_eh_scratch = true;
        offset += 8;
    }
    for (const auto& parameter : function.parameters) {
        offset = round_up(offset, 2);
        layout.slots[parameter.get()] = offset;
        offset += std::max<std::uint32_t>(kSlotSize, type_size(parameter->type));
    }
    const auto folded_geps = collect_folded_geps(function, optimizes(level_));
    const auto folded_renames = collect_folded_renames(function);
    const auto plan =
        plan_two_byte_value_slots(function, offset, folded_geps, folded_renames);
    for (const auto& [instruction, slot] : plan.slots) {
        layout.slots[instruction] = slot;
    }
    offset = plan.next_offset;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode == ir::Opcode::Alloca ||
                folded_geps.locations.count(instruction.get()) != 0 ||
                folded_renames.renames.count(instruction.get()) != 0 ||
                folded_renames.constants.count(instruction.get()) != 0 ||
                !instruction->type || ir::is_void(instruction->type) ||
                type_size(instruction->type) == kSlotSize) {
                continue;
            }
            offset = round_up(offset, 2);
            layout.slots[instruction.get()] = offset;
            offset += std::max<std::uint32_t>(kSlotSize,
                                              type_size(instruction->type));
        }
    }
    // Alloca storage is last: arrays and records are colder than parameters
    // and SSA values, so keeping the scalar slots low avoids the R7 address
    // sequence for every scalar access.
    //
    // A coalesced alloca owns no storage of its own. A parameter alloca aliases
    // the parameter's ABI home, which the prologue already wrote; a store-only
    // SSA alloca aliases the frame slot of the value its single store
    // initialises. Both `slots` and `allocas` name that home so layout, frame
    // size, emission and the debug records all read one map, and every later
    // alloca shifts down by the word the alias frees. `frame_bytes()` is this
    // same function, so ENTER and the body cannot disagree.
    const auto parameter_aliases = parameter_alloca_aliases(function);
    const auto ssa_aliases = ssa_alloca_aliases(function);
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode != ir::Opcode::Alloca) {
                continue;
            }
            const auto parameter_alias = parameter_aliases.find(instruction.get());
            if (parameter_alias != parameter_aliases.end()) {
                const auto home = layout.slots.find(parameter_alias->second.source);
                if (home == layout.slots.end()) {
                    error = "kr216 parameter alloca has no ABI parameter home";
                    return layout;
                }
                layout.allocas[instruction.get()] = home->second;
                layout.slots[instruction.get()] = home->second;
                if (parameter_alias->second.store != nullptr) {
                    layout.coalesced_stores.insert(parameter_alias->second.store);
                }
                continue;
            }
            const auto ssa_alias = ssa_aliases.find(instruction.get());
            if (ssa_alias != ssa_aliases.end()) {
                const auto home = layout.slots.find(ssa_alias->second.source);
                if (home != layout.slots.end()) {
                    layout.allocas[instruction.get()] = home->second;
                    layout.slots[instruction.get()] = home->second;
                    if (ssa_alias->second.store != nullptr) {
                        layout.coalesced_stores.insert(ssa_alias->second.store);
                    }
                    continue;
                }
                // A candidate whose value the layout cannot name keeps its own
                // word rather than advertising a home the emitter would not
                // write; refusing the alias is safer than failing the module, and
                // `frame_bytes()` runs this same path so ENTER still agrees.
            }
            const auto size = std::max<std::uint32_t>(
                kSlotSize, type_size(instruction->allocated_type));
            offset = round_up(offset, 2);
            layout.allocas[instruction.get()] = offset;
            layout.slots[instruction.get()] = offset;
            offset += size;
        }
    }
    layout.frame_size = round_up(offset, 2);
    if (layout.frame_size > 0xFFFE) {
        error = "kr216 frame exceeds the ENTER range";
    }
    return layout;
}

std::uint32_t Kr216Backend::frame_bytes(const ir::Function& function) const {
    std::string error;
    return layout_function(function, error).frame_size;
}

std::uint32_t Kr216Backend::inline_slot_bytes(
    const ir::Instruction& instruction) const {
    // A cloned value takes one two-byte slot of the caller's frame. A wider value
    // or an alloca takes its rounded size, and at most one slot of alignment slack
    // separates it from the next one; both are charged so the estimate stays an
    // upper bound on what the layout can add.
    std::uint32_t size = 0;
    if (instruction.opcode == ir::Opcode::Alloca) {
        size = type_size(instruction.allocated_type);
    } else if (instruction.type && !ir::is_void(instruction.type)) {
        size = type_size(instruction.type);
    }
    if (size <= kSlotSize) {
        return kSlotSize;
    }
    return round_up(size, kSlotSize) + kSlotSize;
}

void Kr216Backend::add_debug_type(ir::TypePtr type) const {
    if (!type || ir::is_void(type)) return;
    const auto name = debug_type_name(type);
    if (!debug_types_.insert(name).second) return;
    const auto size = type_size(type);
    debug_info_ += "T " + name + " " + std::to_string(size) + std::string(1, '\0');
    if (type->kind == ir::TypeKind::Struct) {
        debug_info_ += "C " + name + " " + std::to_string(size) + " -" +
                       std::string(1, '\0');
        std::uint32_t offset = 0;
        for (std::size_t index = 0; index < type->fields.size(); ++index) {
            const auto& field = type->fields[index];
            const auto field_size = type_size(field);
            std::uint32_t member_offset = offset;
            if (type->has_explicit_layout()) {
                member_offset = index < type->field_offsets.size()
                                    ? type->field_offsets[index]
                                    : offset;
            } else {
                offset = round_up(offset, type_alignment(field));
                member_offset = offset;
            }
            const auto field_name = index < type->field_names.size()
                                        ? type->field_names[index]
                                        : std::to_string(index);
            debug_info_ += "M " + name + " " + field_name + " " +
                           std::to_string(member_offset) + " " +
                           debug_type_name(field) + " " +
                           std::to_string(field_size) + std::string(1, '\0');
            add_debug_type(field);
            if (!type->has_explicit_layout()) {
                offset += field_size;
            }
        }
    } else if (type->kind == ir::TypeKind::Array) {
        add_debug_type(type->element);
        debug_info_ += "A " + name + " " + debug_type_name(type->element) + " " +
                       std::to_string(type->count) + std::string(1, '\0');
    } else if (type->kind == ir::TypeKind::Pointer) {
        add_debug_type(type->element);
        debug_info_ += "R " + name + " " + debug_type_name(type->element) +
                       std::string(1, '\0');
    }
}

void Kr216Backend::add_debug_line(const std::string& label,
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

void Kr216Backend::emit_function(std::string& out, const ir::Function& function,
                                 const FrameLayout& layout,
                                 std::size_t debug_function_index,
                                 std::string& error) const {
    eh_regions_.clear();
    // Every label the bridge resolves is per object: the linker's name-keyed map
    // keeps the first definition, so a bare `.Lhelper.ret` from a second unit
    // would resolve to the first unit's body. The `.Ldbg.` spelling is kept
    // because the text passes skip line labels by that prefix.
    const std::string debug_function_id =
        debug_label_prefix_ + ".fn" + std::to_string(debug_function_index);
    const std::string begin_label = ".L" + debug_function_id + ".begin";
    const std::string ret_label = ".L" + debug_function_id + ".ret";
    // The variable identity must be unique for the whole image: the linker
    // filters V/W/I records by it and the debugger joins variables to functions
    // by it. An external symbol is unique across a link, so an external function
    // resolves by its symbol (the ADR 0030 rule: display names are for display,
    // anything that resolves uses the symbol). Internal and weak definitions can
    // repeat in another object -- a static helper or an inline clone -- so they
    // use this object's per-function id instead. The F record keeps the display
    // name for the UI either way.
    const bool per_object_identity = function.linkage != ir::Linkage::External;
    const std::string debug_identity =
        per_object_identity ? debug_function_id : function.name;
    const auto slot = [&](const ir::Value* value) -> std::uint32_t {
        const auto found = layout.slots.find(value);
        if (found == layout.slots.end()) {
            error = "kr216 value '" + value->name + "' kind " +
                    std::to_string(static_cast<int>(value->kind)) + " bits " +
                    std::to_string(value->type ? value->type->bits : 0) + " in " +
                    function.name + " has no frame slot";
            return 0;
        }
        return found->second;
    };
    const auto add_immediate = [&](std::string_view reg, std::int32_t value) {
        if (value == 0) return;
        if (value >= -128 && value <= 127) {
            out += "    ADD " + std::string(reg) + ", #" + std::to_string(value) + "\n";
        } else {
            const std::string scratch = reg == "R7" ? "R6" : "R7";
            out += "    LD " + scratch + ", #" +
                   std::to_string(static_cast<std::uint16_t>(value)) + "\n";
            out += "    ADD " + std::string(reg) + ", " + scratch + "\n";
        }
    };
    // A value is loaded low word first. `adjust` compensates for bytes pushed
    // below SP after the frame was laid out.
    const auto frame_store = [&](std::uint32_t offset, std::string_view reg) {
        if (offset <= 127) {
            out += "    ST [SP+" + std::to_string(offset) + "], " + std::string(reg) +
                   "\n";
        } else {
            // Use R7 as the address scratch so a parameter in R2-R5 is not
            // clobbered before the prologue stores it. Storing R7 itself uses
            // R6, which is free once the aggregate destination has been saved.
            const std::string scratch = reg == "R7" ? "R6" : "R7";
            out += "    LD " + scratch + ", #" + std::to_string(offset) + "\n";
            out += "    ADD " + scratch + ", SP\n";
            out += "    ST [" + scratch + "], " + std::string(reg) + "\n";
        }
    };
    // Byte-granular frame store for an odd explicit-layout record's tail.
    const auto frame_store_byte = [&](std::uint32_t offset, std::string_view reg) {
        if (offset <= 127) {
            out += "    STB [SP+" + std::to_string(offset) + "], " +
                   std::string(reg) + "\n";
        } else {
            const std::string scratch = reg == "R7" ? "R6" : "R7";
            out += "    LD " + scratch + ", #" + std::to_string(offset) + "\n";
            out += "    ADD " + scratch + ", SP\n";
            out += "    STB [" + scratch + "], " + std::string(reg) + "\n";
        }
    };
    // Frame loads allow a far slot: the address is built in the destination
    // register itself, so neither an argument register nor the return
    // destination in R7 is clobbered by an address scratch (DGX Low: big-frame
    // direct [SP+N] emissions used to reach the assembler out of range).
    const auto frame_load = [&](std::uint32_t offset, std::string_view reg) {
        if (offset <= 127) {
            out += "    LD " + std::string(reg) + ", [SP+" +
                   std::to_string(offset) + "]\n";
        } else {
            out += "    LD " + std::string(reg) + ", #" + std::to_string(offset) +
                   "\n";
            out += "    ADD " + std::string(reg) + ", SP\n";
            out += "    LD " + std::string(reg) + ", [" + std::string(reg) + "]\n";
        }
    };
    const auto frame_load_byte = [&](std::uint32_t offset, std::string_view reg) {
        if (offset <= 127) {
            out += "    LDBU " + std::string(reg) + ", [SP+" +
                   std::to_string(offset) + "]\n";
        } else {
            out += "    LD " + std::string(reg) + ", #" + std::to_string(offset) +
                   "\n";
            out += "    ADD " + std::string(reg) + ", SP\n";
            out += "    LDBU " + std::string(reg) + ", [" + std::string(reg) +
                   "]\n";
        }
    };
    // FP-relative incoming stack arguments have the same far-offset guard: a
    // large fixed argument list can put argument 5 past the 7-bit displacement.
    const auto load_from_fp = [&](std::uint32_t offset, std::string_view reg) {
        if (offset <= 127) {
            out += "    LD " + std::string(reg) + ", [FP+" +
                   std::to_string(offset) + "]\n";
        } else {
            out += "    LD " + std::string(reg) + ", #" + std::to_string(offset) +
                   "\n";
            out += "    ADD " + std::string(reg) + ", FP\n";
            out += "    LD " + std::string(reg) + ", [" + std::string(reg) + "]\n";
        }
    };
    const auto load_address = [&](const ir::Value* value, std::string_view reg,
                                  std::uint32_t adjust = 0) {
        const auto offset = slot(value) + adjust;
        out += "    MOV " + std::string(reg) + ", SP\n";
        if (offset <= 127) {
            add_immediate(reg, static_cast<std::int32_t>(offset));
        } else {
            const std::string scratch = reg == "R7" ? "R6" : "R7";
            out += "    LD " + scratch + ", #" + std::to_string(offset) + "\n";
            out += "    ADD " + std::string(reg) + ", " + scratch + "\n";
        }
    };
    const auto load_fp = [&](const ir::Value* value, std::string_view reg,
                             std::uint32_t width) {
        if (value && value->kind == ir::ValueKind::ConstantFloat) {
            const auto* floating = static_cast<const ir::ConstantFloat*>(value);
            std::uint64_t bits = 0;
            if (width == 4) {
                const float narrowed = static_cast<float>(floating->value);
                std::memcpy(&bits, &narrowed, sizeof(narrowed));
            } else {
                std::memcpy(&bits, &floating->value, sizeof(floating->value));
            }
            for (std::uint32_t offset = width; offset > 0; offset -= 2) {
                out += "    LD R2, #" +
                       std::to_string(static_cast<std::uint16_t>(
                           (bits >> ((offset - 2) * 8)) & 0xFFFF)) +
                       "\n";
                out += "    PUSH R2\n";
            }
            out += "    MOV R2, SP\n";
            out += width == 8 ? "    FLD " + std::string(reg) + ", [R2]\n"
                              : "    FLDS " + std::string(reg) + ", [R2]\n";
            out += "    ADD SP, #" + std::to_string(width) + "\n";
            return;
        }
        load_address(value, "R2");
        out += width == 8 ? "    FLD " + std::string(reg) + ", [R2]\n"
                          : "    FLDS " + std::string(reg) + ", [R2]\n";
    };
    const auto folded_casts = collect_folded_renames(function);
    // The value a read names after following the integer bitcasts the emitter
    // treats as renames. A read of a cast is a read of its operand.
    const auto resolve_elided = [&](const ir::Value* value) -> const ir::Value* {
        std::size_t guard = 0;
        while (value != nullptr &&
               value->kind == ir::ValueKind::Instruction && guard++ < 64) {
            const auto rename = folded_casts.renames.find(
                static_cast<const ir::Instruction*>(value));
            if (rename == folded_casts.renames.end()) {
                break;
            }
            value = rename->second;
        }
        return value;
    };
    // The 16-bit word of a value that is constant without an instruction: a
    // literal, null/undef, or an integer bitcast of one. A caller that can name
    // R0/R1 for a zero/one word avoids materialising it into a scratch register
    // first.
    const auto constant_word = [&](const ir::Value* value, std::uint32_t word,
                                   std::uint16_t& bits) -> bool {
        if (value == nullptr) {
            return false;
        }
        std::uint64_t constant_bits = 0;
        bool constant = false;
        if (value->kind == ir::ValueKind::ConstantInt) {
            constant_bits = static_cast<std::uint64_t>(
                static_cast<const ir::ConstantInt*>(value)->value);
            constant = true;
        } else if (value->kind == ir::ValueKind::ConstantNull ||
                   value->kind == ir::ValueKind::ConstantUndef) {
            constant_bits = 0;
            constant = true;
        } else if (value->kind == ir::ValueKind::Instruction) {
            const auto found = folded_casts.constants.find(
                static_cast<const ir::Instruction*>(value));
            if (found != folded_casts.constants.end()) {
                constant_bits = static_cast<std::uint64_t>(found->second);
                constant = true;
            }
        }
        if (!constant) {
            return false;
        }
        bits = static_cast<std::uint16_t>((constant_bits >> (word * 16)) & 0xFFFF);
        return true;
    };
    // The whole 64-bit constant a value names, for a wide store that needs every
    // word, through the same constant-cast resolution as `constant_word`.
    const auto constant_value = [&](const ir::Value* value,
                                    std::uint64_t& bits) -> bool {
        if (value == nullptr) {
            return false;
        }
        if (value->kind == ir::ValueKind::ConstantInt) {
            bits = static_cast<std::uint64_t>(
                static_cast<const ir::ConstantInt*>(value)->value);
            return true;
        }
        if (value->kind == ir::ValueKind::ConstantNull ||
            value->kind == ir::ValueKind::ConstantUndef) {
            bits = 0;
            return true;
        }
        if (value->kind == ir::ValueKind::Instruction) {
            const auto found = folded_casts.constants.find(
                static_cast<const ir::Instruction*>(value));
            if (found != folded_casts.constants.end()) {
                bits = static_cast<std::uint64_t>(found->second);
                return true;
            }
        }
        return false;
    };
    // The architectural constant register that already reads as `bits`, or null
    // when the word needs a register load. R0 reads as 0 and R1 as 1, so naming
    // either as an ALU source or a store value removes the MOV that would
    // otherwise materialise it (docs/abi-kr216.md, `vm/kr216/kr216-isa.md`).
    const auto constant_register = [](std::uint16_t bits) -> const char* {
        if (bits == 0) return "R0";
        if (bits == 1) return "R1";
        return nullptr;
    };
    // True while the emitted sequence must keep the flags left by a wide add/sub
    // word: the next word's ADDC/SUBB or borrow branch reads C, so an address
    // setup in between must not write it. Outside such a chain the MOV/LD/ADD
    // form is preferred because `reuse_frame_addresses` recognises and shares it
    // across consecutive far accesses; LEA is reserved for the flag-live case.
    bool preserve_flags = false;
    const auto load_word_at = [&](const ir::Value* value, std::string_view reg,
                                  std::uint32_t word_index, std::uint32_t adjust = 0) {
        if (!value) {
            out += "    LD " + std::string(reg) + ", #0\n";
            return;
        }
        std::uint16_t constant_bits = 0;
        if (constant_word(value, word_index, constant_bits)) {
            out += "    LD " + std::string(reg) + ", #" +
                   std::to_string(constant_bits) + "\n";
            return;
        }
        value = resolve_elided(value);
        if (value->kind == ir::ValueKind::ConstantInt) {
            const auto constant = static_cast<const ir::ConstantInt*>(value)->value;
            const auto word = static_cast<std::uint16_t>(
                (static_cast<std::uint64_t>(constant) >> (word_index * 16)) & 0xFFFF);
            out += "    LD " + std::string(reg) + ", #" + std::to_string(word) + "\n";
            return;
        }
        if (value->kind == ir::ValueKind::ConstantNull ||
            value->kind == ir::ValueKind::ConstantUndef) {
            out += "    LD " + std::string(reg) + ", #0\n";
            return;
        }
        if (value->kind == ir::ValueKind::Global ||
            value->kind == ir::ValueKind::Function) {
            out += "    LD " + std::string(reg) + ", #" + value->name + "\n";
            return;
        }
        if (value->kind == ir::ValueKind::Instruction) {
            const auto* instruction = static_cast<const ir::Instruction*>(value);
            if (instruction->opcode == ir::Opcode::Alloca) {
                const auto offset = slot(value);
                out += "    MOV " + std::string(reg) + ", SP\n";
                if (offset + adjust <= 127) {
                    add_immediate(reg, static_cast<std::int32_t>(offset + adjust));
                } else {
                    const std::string scratch = reg == "R7" ? "R6" : "R7";
                    out += "    LD " + scratch + ", #" +
                           std::to_string(static_cast<std::uint16_t>(offset + adjust)) + "\n";
                    out += "    ADD " + std::string(reg) + ", " + scratch + "\n";
                }
                return;
            }
        }
        const auto offset = slot(value) + word_index * 2 + adjust;
        if (offset <= 127) {
            out += "    LD " + std::string(reg) + ", [SP+" + std::to_string(offset) +
                   "]\n";
        } else if (preserve_flags) {
            // LEA leaves the flags alone, so a far-word load between the low
            // word of a wide add/sub and the carry it hands to the next word
            // does not erase that carry.
            const std::string scratch = reg == "R7" ? "R6" : "R7";
            out += "    LEA " + scratch + ", [SP+" + std::to_string(offset) + "]\n";
            out += "    LD " + std::string(reg) + ", [" + scratch + "]\n";
        } else {
            // The MOV/LD/ADD spelling is the one reuse_frame_addresses shares
            // across a run of far loads.
            const std::string scratch = reg == "R7" ? "R6" : "R7";
            out += "    MOV " + scratch + ", SP\n";
            add_immediate(scratch, static_cast<std::int32_t>(offset));
            out += "    LD " + std::string(reg) + ", [" + scratch + "]\n";
        }
    };
    const auto load_word = [&](const ir::Value* value, std::string_view reg,
                               bool high = false, std::uint32_t adjust = 0) {
        load_word_at(value, reg, high ? 1u : 0u, adjust);
    };
    // The second operand of an ALU operation: R0/R1 when the word is a constant
    // 0/1, otherwise the word loaded into R3.
    const auto alu_second_operand = [&](const ir::Value* value,
                                        std::uint32_t word = 0) -> std::string {
        std::uint16_t bits = 0;
        if (constant_word(value, word, bits)) {
            if (const char* reg = constant_register(bits); reg != nullptr) {
                return reg;
            }
        }
        load_word_at(value, "R3", word);
        return "R3";
    };
    // A compare names its second operand directly when the encoding has a cheap
    // form for it. R0 reads as 0 and R1 as 1 (docs/abi-kr216.md,
    // `vm/kr216/kr216-isa.md`), so `CMP Rd, R0` is the compact two-byte form and
    // needs no copy first. Any other constant whose 16-bit word fits the signed
    // 8-bit inline field encodes as `CMP Rd, #s8` (three bytes) instead of a
    // scratch load followed by a register compare (five bytes, two instructions);
    // sign-extending the imm8 reproduces the word's bits, so the flags are the
    // same as the register form. `word` selects the 16-bit word of a wide
    // constant; a word with no inline form is loaded into R3, the register the
    // compare sites already used.
    const auto compare_second_operand = [&](const ir::Value* value,
                                            std::uint32_t word = 0) -> std::string {
        std::uint16_t bits = 0;
        if (constant_word(value, word, bits)) {
            if (bits == 0) return "R0";
            if (bits == 1) return "R1";
            const auto signed_word = static_cast<std::int16_t>(bits);
            if (signed_word >= -128 && signed_word <= 127) {
                return "#" + std::to_string(signed_word);
            }
        }
        load_word_at(value, "R3", word);
        return "R3";
    };
    // R0 reads as the architectural zero, so a boolean test against zero names it
    // instead of encoding a `#0` immediate: `CMP Rd, R0` is the two-byte compact
    // form where the immediate takes three bytes for the same flags
    // (docs/abi-kr216.md, `vm/kr216/kr216-isa.md`). Every zero test uses it.
    const auto compare_zero = [&](std::string_view reg) {
        out += "    CMP " + std::string(reg) + ", R0\n";
    };
    const auto store_word_at = [&](const ir::Instruction& instruction, std::string_view reg,
                                   std::uint32_t word_index,
                                   std::uint32_t adjust = 0) {
        const auto offset = slot(&instruction) + word_index * 2 + adjust;
        if (offset <= 127) {
            out += "    ST [SP+" + std::to_string(offset) + "], " + std::string(reg) +
                   "\n";
        } else if (preserve_flags) {
            // LEA leaves the flags alone: a wide subtraction stores its low
            // word before the borrow branch that reads the SUB carry.
            const std::string scratch = reg == "R7" ? "R6" : "R7";
            out += "    LEA " + scratch + ", [SP+" + std::to_string(offset) + "]\n";
            out += "    ST [" + scratch + "], " + std::string(reg) + "\n";
        } else if (reg == "R6" || reg == "R7") {
            // A far store of R7 (the high word of a 32-bit multiply) or of R6
            // needs an address scratch that is not the value register.
            const std::string scratch = reg == "R7" ? "R6" : "R7";
            out += "    LEA " + scratch + ", [SP+" + std::to_string(offset) + "]\n";
            out += "    ST [" + scratch + "], " + std::string(reg) + "\n";
        } else {
            // The MOV/LD/ADD spelling is the one reuse_frame_addresses shares
            // across a run of far stores; R6 holds the displacement here and the
            // value is R2-R5, so neither is overwritten.
            out += "    MOV R7, SP\n";
            add_immediate("R7", static_cast<std::int32_t>(offset));
            out += "    ST [R7], " + std::string(reg) + "\n";
        }
    };
    const auto store_word = [&](const ir::Instruction& instruction, std::string_view reg,
                                bool high = false, std::uint32_t adjust = 0) {
        store_word_at(instruction, reg, high ? 1u : 0u, adjust);
    };
    // Store a known constant word into an instruction's frame home, naming R0 or
    // R1 for 0/1 so the value never sits in a scratch register on the way in.
    const auto store_constant_word_at = [&](const ir::Instruction& instruction,
                                            std::uint16_t bits,
                                            std::uint32_t word,
                                            std::uint32_t adjust = 0) {
        if (const char* reg = constant_register(bits); reg != nullptr) {
            store_word_at(instruction, reg, word, adjust);
            return;
        }
        out += "    LD R2, #" + std::to_string(bits) + "\n";
        store_word_at(instruction, "R2", word, adjust);
    };
    const auto copy_from_pointer = [&](std::string_view pointer, std::uint32_t destination,
                                       std::uint32_t size, bool byte_exact) {
        // R0 and R1 are the architectural constants, not scratch registers; using
        // them here discarded every copied word.
        if (!byte_exact) {
            for (std::uint32_t offset = 0; offset < size; offset += kSlotSize) {
                out += "    LD R6, [" + std::string(pointer) + "+" + std::to_string(offset) + "]\n";
                frame_store(destination + offset, "R6");
            }
            return;
        }
        for (std::uint32_t offset = 0; offset + kSlotSize <= size;
             offset += kSlotSize) {
            out += "    LD R6, [" + std::string(pointer) + "+" +
                   std::to_string(offset) + "]\n";
            frame_store(destination + offset, "R6");
        }
        if ((size % kSlotSize) != 0) {
            const auto tail = size - 1;
            out += "    LDBU R6, [" + std::string(pointer) + "+" +
                   std::to_string(tail) + "]\n";
            frame_store_byte(destination + tail, "R6");
        }
    };

    if (function.linkage == ir::Linkage::External ||
        function.linkage == ir::Linkage::Weak) {
        out += ".global " + function.name + "\n";
    }
    out += function.name + ":\n";
    // The entry label precedes the prologue so a breakpoint on the definition's
    // line stops before the frame is created (ADR 0061). `.L<symbol>.begin` is
    // the readable spelling the other backends use and shares this address; the
    // bridge resolves the per-object label below instead so two units that define
    // the same internal name keep separate records.
    out += ".L" + function.name + ".begin:\n";
    out += begin_label + ":\n";
    if (function.definition.valid()) {
        add_debug_line(begin_label, function.definition);
    }
    out += "    ENTER #" + std::to_string(layout.frame_size) + ", #0\n";
    if (layout.has_return_pointer) {
        frame_store(layout.return_pointer, "R6");
    }

    std::vector<const ir::Value*> parameter_values;
    parameter_values.reserve(function.parameters.size());
    for (const auto& parameter : function.parameters) parameter_values.push_back(parameter.get());
    const bool variadic = function.type && function.type->variadic;
    const auto parameters = classify_arguments(parameter_values, variadic);
    for (const auto& argument : parameters) {
        const auto destination = slot(argument.value);
        if (argument.floating) {
            const auto width = type_size(argument.value->type);
            if (argument.on_stack) {
                const auto base = 4u + 2u * argument.first_stack_word;
                out += "    MOV R7, FP\n";
                add_immediate("R7", static_cast<std::int32_t>(base));
                out += width == 8 ? "    FLD F2, [R7]\n" : "    FLDS F2, [R7]\n";
                out += "    MOV R7, SP\n";
                add_immediate("R7", static_cast<std::int32_t>(destination));
                out += width == 8 ? "    FST F2, [R7]\n" : "    FSTS F2, [R7]\n";
                continue;
            }
            out += "    MOV R7, SP\n";
            add_immediate("R7", static_cast<std::int32_t>(destination));
            out += width == 8
                       ? "    FST F" + std::to_string(argument.fp_register) + ", [R7]\n"
                       : "    FSTS F" + std::to_string(argument.fp_register) + ", [R7]\n";
            continue;
        }
        if (argument.on_stack) {
            const auto base = 4u + 2u * argument.first_stack_word;
            load_from_fp(base, "R7");
            if (argument.aggregate) {
                const auto copy_size = type_size(argument.value->type);
                copy_from_pointer(
                    "R7", destination, copy_size,
                    (copy_size % 2 != 0) &&
                        has_explicit_record_layout(argument.value->type));
            } else {
                for (std::uint32_t word = 0; word < argument.words; ++word) {
                    load_from_fp(base + 2 * word, "R7");
                    frame_store(destination + 2 * word, "R7");
                }
            }
        } else {
            const auto first = static_cast<std::uint32_t>(2 + argument.first_register);
            if (argument.aggregate) {
                out += "    MOV R7, R" + std::to_string(first) + "\n";
                const auto copy_size = type_size(argument.value->type);
                copy_from_pointer(
                    "R7", destination, copy_size,
                    (copy_size % 2 != 0) &&
                        has_explicit_record_layout(argument.value->type));
            } else {
                for (std::uint32_t word = 0; word < argument.words; ++word) {
                    frame_store(destination + 2 * word,
                                "R" + std::to_string(first + word));
                }
            }
        }
    }

    const auto folded_geps = collect_folded_geps(function, optimizes(level_));
    // A comparison whose only reader is a conditional branch needs no
    // materialized boolean. The branch emits the compare itself and the ICmp is
    // skipped, which removes the 0/1 frame store, the reload of that store and
    // the true/false move diamond around it. A comparison with any other reader
    // keeps the materialized form, and a wide comparison is left to it too:
    // moving the multi-word high-to-low ordering into the branch is a separate
    // change, so only the one-word compare (every comparison in the measured
    // code) fuses. The fused compare also names R0/R1 for a 0/1 constant, which
    // is where the constant-register fold reaches the branch.
    std::unordered_map<const ir::Value*, std::size_t> use_count;
    for (const auto& block : function.blocks) {
        if (!block) continue;
        for (const auto& instruction : block->instructions) {
            if (!instruction) continue;
            for (const ir::Value* operand : instruction->operands) {
                if (operand != nullptr) ++use_count[operand];
            }
        }
    }
    std::unordered_set<const ir::Instruction*> direct_icmp;
    for (const auto& block : function.blocks) {
        if (!block) continue;
        for (const auto& instruction : block->instructions) {
            if (!instruction || instruction->opcode != ir::Opcode::CondBr ||
                instruction->operands.empty()) {
                continue;
            }
            const auto* condition =
                dynamic_cast<const ir::Instruction*>(instruction->operands[0]);
            if (condition != nullptr && condition->opcode == ir::Opcode::ICmp &&
                condition->operands.size() >= 2 &&
                !is_wide(condition->operands[0]->type) &&
                use_count[condition] == 1) {
                direct_icmp.insert(condition);
            }
        }
    }
    const auto memory_operand = [](std::string_view reg, std::int64_t offset) {
        std::string address = "[";
        address += reg;
        if (offset != 0) {
            address += offset > 0 ? "+" : "";
            address += std::to_string(offset);
        }
        address += "]";
        return address;
    };
    std::size_t synthetic_label = 0;
    std::size_t debug_label_counter = 0;
    // A folded load or store loads the GEP base into R3. Consecutive folded
    // accesses with the same base can share it: data loads go to R2 and the GEPs
    // themselves emit no code. Any other instruction may write R3, so it drops
    // the cache.
    const ir::Value* cached_folded_base = nullptr;
    for (const auto& block : function.blocks) {
        cached_folded_base = nullptr;
        out += label_for(*block) + ":\n";
        for (const auto& instruction : block->instructions) {
            const bool elided_value =
                folded_geps.elided_casts.count(instruction.get()) != 0 ||
                folded_casts.renames.count(instruction.get()) != 0 ||
                folded_casts.constants.count(instruction.get()) != 0;
            const bool folded_gep =
                instruction->opcode == ir::Opcode::GetElementPtr &&
                (folded_geps.locations.count(instruction.get()) != 0 ||
                 folded_casts.renames.count(instruction.get()) != 0);
            const bool folded_store =
                instruction->opcode == ir::Opcode::Store &&
                dynamic_cast<const ir::Instruction*>(
                    instruction->operands.size() > 1
                        ? instruction->operands[1]
                        : nullptr) != nullptr &&
                folded_geps.locations.count(
                    dynamic_cast<const ir::Instruction*>(
                        instruction->operands[1])) != 0;
            const bool folded_load =
                instruction->opcode == ir::Opcode::Load &&
                !instruction->operands.empty() &&
                dynamic_cast<const ir::Instruction*>(
                    instruction->operands[0]) != nullptr &&
                folded_geps.locations.count(
                    dynamic_cast<const ir::Instruction*>(
                        instruction->operands[0])) != 0;
            if (!folded_gep && !folded_store && !folded_load && !elided_value) {
                cached_folded_base = nullptr;
            }
            // A coalesced store has no code of its own: a parameter alloca's ABI
            // home was written by the prologue, and an SSA alloca's home is the
            // slot the initialising value already writes. The store's source line
            // is the declaration's, which the function's begin label already maps.
            const bool coalesced_store =
                instruction->opcode == ir::Opcode::Store &&
                layout.coalesced_stores.count(instruction.get()) != 0;
            if (instruction->opcode != ir::Opcode::Alloca && !coalesced_store &&
                instruction->debug.valid()) {
                const auto label = ".Ldbg." + debug_function_id + "." +
                                   std::to_string(debug_label_counter++);
                out += label + ":\n";
                add_debug_line(label, instruction->debug);
            }
            switch (instruction->opcode) {
            case ir::Opcode::Alloca:
                break;
            case ir::Opcode::VaStart: {
                // A variadic call passes every argument on the stack; the first
                // variable one follows the named parameters as the caller pushed
                // them: one two-byte word for an integer, pointer or hidden
                // aggregate pointer, two for a long, and a four-word (eight-byte,
                // zero-padded) slot for a floating-point value.
                std::vector<const ir::Value*> named;
                named.reserve(function.parameters.size());
                for (const auto& parameter : function.parameters) {
                    named.push_back(parameter.get());
                }
                const bool variadic_named = function.type && function.type->variadic;
                const auto arguments = classify_arguments(named, variadic_named);
                std::uint32_t named_words = 0;
                for (const auto& argument : arguments) {
                    named_words += argument.words;
                }
                out += "    MOV R2, FP\n";
                add_immediate("R2", static_cast<std::int32_t>(4 + 2 * named_words));
                store_word(*instruction, "R2");
                break;
            }
            case ir::Opcode::Load: {
                const auto size = type_size(instruction->type);
                const bool byte_exact_tail =
                    size > 1 && (size % 2 != 0) &&
                    has_explicit_record_layout(instruction->type);
                if (is_aggregate(instruction->type)) {
                    load_word(instruction->operands[0], "R7");
                    copy_from_pointer(
                        "R7", slot(instruction.get()), size,
                        (size % 2 != 0) &&
                            has_explicit_record_layout(instruction->type));
                    break;
                }
                const auto* address_instruction =
                    dynamic_cast<const ir::Instruction*>(instruction->operands[0]);
                const auto folded =
                    address_instruction != nullptr
                        ? folded_geps.locations.find(address_instruction)
                        : folded_geps.locations.end();
                if (folded != folded_geps.locations.end()) {
                    // The GEP is a constant offset from a base pointer. Keep the
                    // previous folded base in R3 when it is the same, load the
                    // base when it is not, and spell the access as `[R3+off]`.
                    if (cached_folded_base != folded->second.first) {
                        load_word(folded->second.first, "R3");
                        cached_folded_base = folded->second.first;
                    }
                    const auto base_offset = folded->second.second;
                    if (size == 1) {
                        out += std::string(instruction->type &&
                                                   instruction->type->is_signed
                                               ? "    LDBS R2, "
                                               : "    LDBU R2, ") +
                               memory_operand("R3", base_offset) + "\n";
                        store_word(*instruction, "R2");
                    } else {
                        out += "    LD R2, " +
                               memory_operand("R3", base_offset) + "\n";
                        store_word(*instruction, "R2");
                        for (std::uint32_t offset = 2;
                             byte_exact_tail ? offset + 2 <= size : offset < size;
                             offset += 2) {
                            out += "    LD R2, " +
                                   memory_operand("R3", base_offset + offset) +
                                   "\n";
                            if (offset == 2) {
                                store_word(*instruction, "R2", true);
                            } else {
                                frame_store(slot(instruction.get()) + offset, "R2");
                            }
                        }
                        if (byte_exact_tail) {
                            const auto tail = size - 1;
                            out += "    LDBU R6, " +
                                   memory_operand("R3", base_offset + tail) +
                                   "\n";
                            frame_store_byte(slot(instruction.get()) + tail, "R6");
                        }
                    }
                    break;
                }
                load_word(instruction->operands[0], "R3");
                if (size == 1) {
                    out += (instruction->type && instruction->type->is_signed
                                ? "    LDBS R2, [R3]\n"
                                : "    LDBU R2, [R3]\n");
                    store_word(*instruction, "R2");
                } else {
                    out += "    LD R2, [R3]\n";
                    store_word(*instruction, "R2");
                    for (std::uint32_t offset = 2;
                         byte_exact_tail ? offset + 2 <= size : offset < size;
                         offset += 2) {
                        out += "    LD R2, [R3+" + std::to_string(offset) + "]\n";
                        if (offset == 2) {
                            store_word(*instruction, "R2", true);
                        } else {
                            frame_store(slot(instruction.get()) + offset, "R2");
                        }
                    }
                    if (byte_exact_tail) {
                        const auto tail = size - 1;
                        out += "    LDBU R6, [R3+" + std::to_string(tail) + "]\n";
                        frame_store_byte(slot(instruction.get()) + tail, "R6");
                    }
                }
                break;
            }
            case ir::Opcode::Store: {
                if (coalesced_store) {
                    // The variable's home is already written: the parameter
                    // prologue stores the ABI home, and an SSA value's own
                    // emitter case stores the colour slot this alloca aliases. The
                    // alloca is never read, so nothing is copied.
                    break;
                }
                const auto size = type_size(
                    instruction->operands[0] ? instruction->operands[0]->type : nullptr);
                int address_offset = 0;
                if (const auto* address =
                        dynamic_cast<const ir::Instruction*>(
                            instruction->operands[1])) {
                    const auto folded = folded_geps.locations.find(address);
                    if (folded != folded_geps.locations.end()) {
                        if (cached_folded_base != folded->second.first) {
                            load_word(folded->second.first, "R3");
                            cached_folded_base = folded->second.first;
                        }
                        address_offset =
                            static_cast<int>(folded->second.second);
                    } else {
                        load_word(instruction->operands[1], "R3");
                    }
                } else {
                    load_word(instruction->operands[1], "R3");
                }
                const auto r3_address = [&](std::uint32_t extra) {
                    return memory_operand("R3", address_offset + extra);
                };
                // A constant word stored through the computed address names R0
                // or R1 directly for 0/1; anything else still needs the one
                // `LD R2, #word`.
                const auto store_constant = [&](std::uint32_t extra,
                                                std::uint16_t bits,
                                                bool byte = false) {
                    if (const char* reg = constant_register(bits);
                        reg != nullptr) {
                        out += "    " + std::string(byte ? "STB " : "ST ") +
                               r3_address(extra) + ", " + reg + "\n";
                        return;
                    }
                    out += "    LD R2, #" + std::to_string(bits) + "\n";
                    out += "    " + std::string(byte ? "STB " : "ST ") +
                           r3_address(extra) + ", R2\n";
                };
                if (const auto* floating =
                        dynamic_cast<const ir::ConstantFloat*>(instruction->operands[0])) {
                    std::uint64_t bits = 0;
                    if (size == 4) {
                        const float narrowed = static_cast<float>(floating->value);
                        std::memcpy(&bits, &narrowed, sizeof(narrowed));
                    } else {
                        std::memcpy(&bits, &floating->value, sizeof(floating->value));
                    }
                    for (std::uint32_t offset = 0; offset < size; offset += 2) {
                        store_constant(offset,
                                       static_cast<std::uint16_t>(
                                           (bits >> (offset * 8)) & 0xFFFF));
                    }
                    break;
                }
                std::uint64_t integer_bits = 0;
                if (size > 2 &&
                    constant_value(instruction->operands[0], integer_bits)) {
                    for (std::uint32_t offset = 0; offset < size; offset += 2) {
                        store_constant(offset,
                                       static_cast<std::uint16_t>(
                                           (integer_bits >> (offset * 8)) & 0xFFFF));
                    }
                    break;
                }
                if (is_aggregate(instruction->operands[0] ? instruction->operands[0]->type
                                                          : nullptr)) {
                    const auto source_type = instruction->operands[0]->type;
                    const auto source = slot(instruction->operands[0]);
                    const bool byte_exact_tail =
                        (size % 2 != 0) &&
                        has_explicit_record_layout(source_type);
                    for (std::uint32_t offset = 0;
                         byte_exact_tail ? offset + 2 <= size : offset < size;
                         offset += kSlotSize) {
                        frame_load(source + offset, "R6");
                        out += "    ST " + r3_address(offset) + ", R6\n";
                    }
                    if (byte_exact_tail) {
                        const auto tail = size - 1;
                        frame_load(source + tail, "R6");
                        out += "    STB " + r3_address(tail) + ", R6\n";
                    }
                    break;
                }
                const auto* source = resolve_elided(instruction->operands[0]);
                if (size <= 2) {
                    std::uint16_t constant_bits = 0;
                    if (constant_word(source, 0, constant_bits)) {
                        store_constant(0, constant_bits, size == 1);
                        break;
                    }
                    load_word(source, "R2");
                    out += size == 1 ? "    STB " + r3_address(0) + ", R2\n" : "    ST " + r3_address(0) + ", R2\n";
                    break;
                }
                const bool has_slot =
                    source && (source->kind == ir::ValueKind::Instruction ||
                               source->kind == ir::ValueKind::Parameter);
                if (has_slot) {
                    load_address(source, "R6");
                    for (std::uint32_t offset = 0; offset < size; offset += 2) {
                        out += "    LD R2, [R6+" + std::to_string(offset) + "]\n";
                        out += "    ST " + r3_address(offset) + ", R2\n";
                    }
                } else {
                    load_word(source, "R2");
                    out += "    ST " + r3_address(0) + ", R2\n";
                    if (size > 2) {
                        load_word(source, "R2", true);
                        out += "    ST " + r3_address(2) + ", R2\n";
                    }
                }
                break;
            }
            case ir::Opcode::FAdd:
            case ir::Opcode::FSub:
            case ir::Opcode::FMul:
            case ir::Opcode::FDiv: {
                if (!instruction->type || !ir::is_float(instruction->type)) {
                    error = "kr216 floating-point opcode has a non-floating type";
                    return;
                }
                const auto width = type_size(instruction->type);
                const auto mnemonic = instruction->opcode == ir::Opcode::FAdd
                                          ? "FADD"
                                          : instruction->opcode == ir::Opcode::FSub
                                                ? "FSUB"
                                                : instruction->opcode == ir::Opcode::FMul
                                                      ? "FMUL"
                                                      : "FDIV";
                load_fp(instruction->operands[0], "F0", width);
                load_fp(instruction->operands[1], "F1", width);
                out += "    " + std::string(mnemonic) + " F0, F1\n";
                if (width == 4) out += "    FRND F0\n";
                load_address(instruction.get(), "R2");
                out += width == 8 ? "    FST F0, [R2]\n" : "    FSTS F0, [R2]\n";
                break;
            }
            case ir::Opcode::Add:
            case ir::Opcode::Sub:
            case ir::Opcode::And:
            case ir::Opcode::Or:
            case ir::Opcode::Xor: {
                const auto words = word_count(instruction->type);
                const auto mnemonic = instruction->opcode == ir::Opcode::Add
                                          ? "ADD"
                                          : instruction->opcode == ir::Opcode::Sub
                                                ? "SUB"
                                                : instruction->opcode == ir::Opcode::And
                                                      ? "AND"
                                                      : instruction->opcode == ir::Opcode::Or
                                                            ? "OR"
                                                            : "XOR";
                const auto carry = instruction->opcode == ir::Opcode::Add
                                       ? "ADDC"
                                       : instruction->opcode == ir::Opcode::Sub
                                             ? "SUBB"
                                             : mnemonic;
                // Both operands constant in a one-word operation: the result is
                // a compile-time word, so no register or ALU instruction is
                // involved. This covers `-1`-style idioms (`sub i16 0, 1`) that
                // the 32/64-bit IR folder leaves for the backend.
                if (words == 1 && instruction->type &&
                    instruction->type->bits <= 16) {
                    std::uint16_t left_bits = 0;
                    std::uint16_t right_bits = 0;
                    if (constant_word(instruction->operands[0], 0, left_bits) &&
                        constant_word(instruction->operands[1], 0, right_bits)) {
                        std::uint32_t result = 0;
                        switch (instruction->opcode) {
                        case ir::Opcode::Add:
                            result = static_cast<std::uint32_t>(left_bits) + right_bits;
                            break;
                        case ir::Opcode::Sub:
                            result = static_cast<std::uint32_t>(left_bits) - right_bits;
                            break;
                        case ir::Opcode::And:
                            result = left_bits & right_bits;
                            break;
                        case ir::Opcode::Or:
                            result = left_bits | right_bits;
                            break;
                        default:
                            result = left_bits ^ right_bits;
                            break;
                        }
                        store_constant_word_at(
                            *instruction, static_cast<std::uint16_t>(result), 0);
                        break;
                    }
                }
                // A multi-word add/sub keeps its carry in C between words, so
                // any far frame access in between must preserve the flags. The
                // word-wise AND/OR/XOR in this case have no cross-word carry and
                // keep the reuse-friendly form.
                const bool carry_chain =
                    (instruction->opcode == ir::Opcode::Add ||
                     instruction->opcode == ir::Opcode::Sub) &&
                    words > 1;
                if (carry_chain) preserve_flags = true;
                for (std::uint32_t word = 0; word < words; ++word) {
                    if (instruction->opcode == ir::Opcode::Sub && word != 0) {
                        const auto suffix = "." + function.name + "." +
                                            std::to_string(synthetic_label) + "." +
                                            std::to_string(word);
                        const auto borrow_label = ".Lsub.borrow" + suffix;
                        const auto done_label = ".Lsub.done" + suffix;
                        ++synthetic_label;
                        out += "    BCC " + borrow_label + "\n";
                        load_word_at(instruction->operands[0], "R2", word);
                        out += "    SUB R2, " +
                               alu_second_operand(instruction->operands[1], word) +
                               "\n";
                        out += "    BRA " + done_label + "\n";
                        out += borrow_label + ":\n";
                        load_word_at(instruction->operands[0], "R2", word);
                        // a - b - 1 is a + ~b modulo 2^16, and the carry out
                        // of that ADD is (a > b): the no-borrow bit the next
                        // word reads. Subtracting 1 with SUB instead takes C
                        // from the wrapped difference, which reports a borrow
                        // only when a == b and misses a < b.
                        load_word_at(instruction->operands[1], "R3", word);
                        out += "    NOT R3\n";
                        out += "    ADD R2, R3\n";
                        out += done_label + ":\n";
                    } else {
                        load_word_at(instruction->operands[0], "R2", word);
                        out += "    " + std::string(word == 0 ? mnemonic : carry) +
                               " R2, " +
                               alu_second_operand(instruction->operands[1], word) +
                               "\n";
                    }
                    store_word_at(*instruction, "R2", word);
                }
                preserve_flags = false;
                break;
            }
            case ir::Opcode::Mul:
            case ir::Opcode::SDiv:
            case ir::Opcode::UDiv:
            case ir::Opcode::SRem:
            case ir::Opcode::URem: {
                if (is_wide(instruction->type)) {
                    if (word_count(instruction->type) > 2) {
                        std::uint32_t pushed = 0;
                        const auto push_value = [&](const ir::Value* value) {
                            for (std::uint32_t word = 4; word > 0; --word) {
                                load_word_at(value, "R2", word - 1, pushed);
                                out += "    PUSH R2\n";
                                pushed += 2;
                            }
                        };
                        push_value(instruction->operands[0]);
                        push_value(instruction->operands[1]);
                        out += "    MOV R2, SP\n";
                        out += "    ADD R2, #8\n";
                        out += "    MOV R3, SP\n";
                        load_address(instruction.get(), "R4", 16);
                        const char* helper = "__krc_mul64";
                        if (instruction->opcode == ir::Opcode::UDiv) {
                            helper = "__krc_udiv64";
                        } else if (instruction->opcode == ir::Opcode::SDiv) {
                            helper = "__krc_sdiv64";
                        } else if (instruction->opcode == ir::Opcode::URem) {
                            helper = "__krc_urem64";
                        } else if (instruction->opcode == ir::Opcode::SRem) {
                            helper = "__krc_srem64";
                        }
                        out += "    CALL " + std::string(helper) + "\n";
                        out += "    ADD SP, #16\n";
                        break;
                    }
                    if (instruction->opcode == ir::Opcode::SDiv ||
                        instruction->opcode == ir::Opcode::UDiv ||
                        instruction->opcode == ir::Opcode::SRem ||
                        instruction->opcode == ir::Opcode::URem) {
                        const char* helper = "__krc_udiv32";
                        if (instruction->opcode == ir::Opcode::SDiv) helper = "__krc_sdiv32";
                        if (instruction->opcode == ir::Opcode::SRem) helper = "__krc_srem32";
                        if (instruction->opcode == ir::Opcode::URem) helper = "__krc_urem32";
                        load_word(instruction->operands[0], "R2");
                        load_word(instruction->operands[0], "R3", true);
                        load_word(instruction->operands[1], "R4");
                        load_word(instruction->operands[1], "R5", true);
                        out += "    CALL " + std::string(helper) + "\n";
                        store_word(*instruction, "R2");
                        store_word(*instruction, "R3", true);
                        break;
                    }
                    if (instruction->opcode != ir::Opcode::Mul) {
                        error = "kr216 32-bit arithmetic is not implemented";
                        return;
                    }
                    load_word(instruction->operands[0], "R2");
                    load_word(instruction->operands[0], "R3", true);
                    load_word(instruction->operands[1], "R4");
                    load_word(instruction->operands[1], "R5", true);
                    // Low 32 bits of a 32x32 signed product from 16-bit limbs:
                    // p00 + ((a0*b1 + a1*b0) << 16). Only the low words of the
                    // cross terms reach the high result. MULH is signed, so the
                    // unsigned high word of a0*b0 needs the ISA 10.2 correction.
                    out += "    MOV R6, R2\n";
                    out += "    MUL R6, R5\n";
                    out += "    MUL R3, R4\n";
                    out += "    MOV R5, R2\n";
                    out += "    MUL R2, R4\n";
                    out += "    MOV R7, R5\n";
                    out += "    MULH R7, R4\n";
                    const auto skip_a = ".Lmul.a." + function.name + "." +
                                        std::to_string(synthetic_label);
                    const auto skip_b = ".Lmul.b." + function.name + "." +
                                        std::to_string(synthetic_label);
                    ++synthetic_label;
                    compare_zero("R5");
                    out += "    BGE " + skip_a + "\n";
                    out += "    ADD R7, R4\n";
                    out += skip_a + ":\n";
                    compare_zero("R4");
                    out += "    BGE " + skip_b + "\n";
                    out += "    ADD R7, R5\n";
                    out += skip_b + ":\n";
                    out += "    ADD R7, R6\n";
                    out += "    ADD R7, R3\n";
                    // Store the high word first: a far low-word store uses R7
                    // as its address scratch, so a later high-word store would
                    // otherwise read the scratch address instead of the product.
                    store_word(*instruction, "R7", true);
                    store_word(*instruction, "R2");
                    break;
                }
                load_word(instruction->operands[0], "R2");
                load_word(instruction->operands[1], "R3");
                if (instruction->opcode == ir::Opcode::Mul) {
                    out += "    MUL R2, R3\n";
                    store_word(*instruction, "R2");
                } else if (instruction->opcode == ir::Opcode::SDiv ||
                           instruction->opcode == ir::Opcode::UDiv) {
                    out += instruction->opcode == ir::Opcode::SDiv ? "    DIVS R2, R3\n"
                                                                    : "    DIV R2, R3\n";
                    store_word(*instruction, "R2");
                } else {
                    out += "    MOV R4, R2\n";
                    out += instruction->opcode == ir::Opcode::SRem ? "    DIVS R2, R3\n"
                                                                    : "    DIV R2, R3\n";
                    out += "    MUL R2, R3\n";
                    out += "    SUB R4, R2\n";
                    store_word(*instruction, "R4");
                }
                break;
            }
            case ir::Opcode::Shl:
            case ir::Opcode::LShr:
            case ir::Opcode::AShr: {
                if (is_wide(instruction->type)) {
                    const auto* literal = [&]() -> const ir::ConstantInt* {
                        const auto* value = instruction->operands[1];
                        if (value && value->kind == ir::ValueKind::ConstantInt) {
                            return static_cast<const ir::ConstantInt*>(value);
                        }
                        if (value && value->kind == ir::ValueKind::Instruction) {
                            const auto* cast = static_cast<const ir::Instruction*>(value);
                            if (!cast->operands.empty() && cast->operands[0] &&
                                cast->operands[0]->kind == ir::ValueKind::ConstantInt) {
                                return static_cast<const ir::ConstantInt*>(cast->operands[0]);
                            }
                        }
                        return nullptr;
                    }();
                    if (word_count(instruction->type) > 2) {
                        if (!literal || literal->value < 0 || literal->value > 63) {
                            for (std::uint32_t word = 0; word < 4; ++word) {
                                load_word_at(instruction->operands[0], "R2", word);
                                store_word_at(*instruction, "R2", word);
                            }
                            const char* helper = "__krc_shl64";
                            if (instruction->opcode == ir::Opcode::LShr) helper = "__krc_shr64";
                            if (instruction->opcode == ir::Opcode::AShr) helper = "__krc_sar64";
                            load_address(instruction.get(), "R2");
                            load_word(instruction->operands[1], "R3");
                            out += "    CALL " + std::string(helper) + "\n";
                            break;
                        }
                        const auto count = static_cast<std::uint32_t>(literal->value);
                        const auto word_shift = count / 16;
                        const auto bit_shift = count % 16;
                        const bool left = instruction->opcode == ir::Opcode::Shl;
                        const bool arithmetic = instruction->opcode == ir::Opcode::AShr;
                        if (arithmetic) {
                            load_word_at(instruction->operands[0], "R4", 3);
                            out += "    SAR R4, #15\n";
                        }
                        for (std::uint32_t word = 0; word < 4; ++word) {
                            const auto source = left ? static_cast<int>(word) -
                                                           static_cast<int>(word_shift)
                                                     : static_cast<int>(word) +
                                                           static_cast<int>(word_shift);
                            if (source < 0 || source >= 4) {
                                if (arithmetic) {
                                    out += "    MOV R2, R4\n";
                                } else {
                                    out += "    LD R2, #0\n";
                                }
                                store_word_at(*instruction, "R2", word);
                                continue;
                            }
                            load_word_at(instruction->operands[0], "R2",
                                         static_cast<std::uint32_t>(source));
                            if (bit_shift != 0) {
                                out += std::string(left ? "    SHL R2, #" : "    SHR R2, #") +
                                       std::to_string(bit_shift) + "\n";
                                const auto next = left ? source - 1 : source + 1;
                                if (next >= 0 && next < 4) {
                                    load_word_at(instruction->operands[0], "R3",
                                                 static_cast<std::uint32_t>(next));
                                } else if (arithmetic) {
                                    out += "    MOV R3, R4\n";
                                } else {
                                    out += "    LD R3, #0\n";
                                }
                                out += std::string(left ? "    SHR R3, #" : "    SHL R3, #") +
                                       std::to_string(16 - bit_shift) + "\n";
                                out += "    OR R2, R3\n";
                            }
                            store_word_at(*instruction, "R2", word);
                        }
                        break;
                    }
                    if (!literal || literal->value < 0 || literal->value > 31) {
                        const char* helper = "__krc_shl32";
                        if (instruction->opcode == ir::Opcode::LShr) helper = "__krc_shr32";
                        if (instruction->opcode == ir::Opcode::AShr) helper = "__krc_sar32";
                        load_word(instruction->operands[0], "R2");
                        load_word(instruction->operands[0], "R3", true);
                        load_word(instruction->operands[1], "R4");
                        out += "    CALL " + std::string(helper) + "\n";
                        store_word(*instruction, "R2");
                        store_word(*instruction, "R3", true);
                        break;
                    }
                    const auto count = static_cast<int>(literal->value);
                    load_word(instruction->operands[0], "R2");
                    load_word(instruction->operands[0], "R3", true);
                    if (count == 0) {
                        store_word(*instruction, "R2");
                        store_word(*instruction, "R3", true);
                        break;
                    }
                    if (instruction->opcode == ir::Opcode::Shl) {
                        if (count < 16) {
                            out += "    MOV R4, R2\n";
                            out += "    SHL R2, #" + std::to_string(count) + "\n";
                            out += "    SHL R3, #" + std::to_string(count) + "\n";
                            out += "    SHR R4, #" + std::to_string(16 - count) + "\n";
                            out += "    OR R3, R4\n";
                        } else if (count == 16) {
                            out += "    MOV R3, R2\n";
                            out += "    LD R2, #0\n";
                        } else {
                            out += "    SHL R2, #" + std::to_string(count - 16) + "\n";
                            out += "    MOV R3, R2\n";
                            out += "    LD R2, #0\n";
                        }
                    } else if (instruction->opcode == ir::Opcode::LShr) {
                        if (count < 16) {
                            // Cross-word carry comes from the low count bits of
                            // the high word, not from the low word.
                            out += "    MOV R4, R3\n";
                            out += "    SHR R2, #" + std::to_string(count) + "\n";
                            out += "    SHL R4, #" + std::to_string(16 - count) + "\n";
                            out += "    OR R2, R4\n";
                            out += "    SHR R3, #" + std::to_string(count) + "\n";
                        } else if (count == 16) {
                            out += "    MOV R2, R3\n";
                            out += "    LD R3, #0\n";
                        } else {
                            out += "    MOV R2, R3\n";
                            out += "    SHR R2, #" + std::to_string(count - 16) + "\n";
                            out += "    LD R3, #0\n";
                        }
                    } else {
                        if (count < 16) {
                            // Arithmetic right shift takes the same high-word
                            // carry; R3 then supplies the sign fill.
                            out += "    MOV R4, R3\n";
                            out += "    SHR R2, #" + std::to_string(count) + "\n";
                            out += "    SHL R4, #" + std::to_string(16 - count) + "\n";
                            out += "    OR R2, R4\n";
                            out += "    SAR R3, #" + std::to_string(count) + "\n";
                        } else if (count == 16) {
                            out += "    MOV R2, R3\n";
                            out += "    SAR R3, #15\n";
                        } else {
                            out += "    MOV R2, R3\n";
                            out += "    SAR R2, #" + std::to_string(count - 16) + "\n";
                            out += "    SAR R3, #15\n";
                        }
                    }
                    store_word(*instruction, "R2");
                    store_word(*instruction, "R3", true);
                    break;
                }
                const auto mnemonic = instruction->opcode == ir::Opcode::Shl
                                          ? "SHL"
                                          : instruction->opcode == ir::Opcode::LShr ? "SHR"
                                                                                     : "SAR";
                load_word(instruction->operands[0], "R2");
                if (const auto* literal =
                        dynamic_cast<const ir::ConstantInt*>(instruction->operands[1]);
                    literal && literal->value >= 0 && literal->value <= 15) {
                    out += "    " + std::string(mnemonic) + " R2, #" +
                           std::to_string(literal->value) + "\n";
                } else {
                    load_word(instruction->operands[1], "R3");
                    out += "    " + std::string(mnemonic) + " R2, R3\n";
                }
                store_word(*instruction, "R2");
                break;
            }
            case ir::Opcode::FCmp: {
                const auto width = type_size(instruction->operands[0]->type);
                load_fp(instruction->operands[0], "F0", width);
                load_fp(instruction->operands[1], "F1", width);
                out += "    FCMP F0, F1\n";
                const auto suffix = "." + function.name + "." + std::to_string(synthetic_label);
                ++synthetic_label;
                const auto true_label = ".Lfcmp.true" + suffix;
                const auto false_label = ".Lfcmp.false" + suffix;
                const auto done_label = ".Lfcmp.done" + suffix;
                const auto jump = [&](std::string_view condition, const std::string& label) {
                    out += "    " + std::string(condition) + " " + label + "\n";
                };
                switch (instruction->fcmp_predicate) {
                case ir::FCmpPredicate::False:
                    jump("BRA", false_label);
                    break;
                case ir::FCmpPredicate::True:
                    jump("BRA", true_label);
                    break;
                case ir::FCmpPredicate::Uno:
                    jump("BVS", true_label);
                    jump("BRA", false_label);
                    break;
                case ir::FCmpPredicate::Ord:
                    jump("BVS", false_label);
                    jump("BRA", true_label);
                    break;
                case ir::FCmpPredicate::Oeq:
                    jump("BVS", false_label);
                    jump("BEQ", true_label);
                    jump("BRA", false_label);
                    break;
                case ir::FCmpPredicate::One:
                    jump("BVS", true_label);
                    jump("BNE", true_label);
                    jump("BRA", false_label);
                    break;
                case ir::FCmpPredicate::Olt:
                    jump("BVS", false_label);
                    jump("BMI", true_label);
                    jump("BRA", false_label);
                    break;
                case ir::FCmpPredicate::Ole:
                    jump("BVS", false_label);
                    jump("BEQ", true_label);
                    jump("BMI", true_label);
                    jump("BRA", false_label);
                    break;
                case ir::FCmpPredicate::Ogt:
                    jump("BVS", false_label);
                    jump("BEQ", false_label);
                    jump("BMI", false_label);
                    jump("BRA", true_label);
                    break;
                case ir::FCmpPredicate::Oge:
                    jump("BVS", false_label);
                    jump("BMI", false_label);
                    jump("BRA", true_label);
                    break;
                }
                out += true_label + ":\n";
                out += "    LD R2, #1\n";
                out += "    BRA " + done_label + "\n";
                out += false_label + ":\n";
                out += "    LD R2, #0\n";
                out += done_label + ":\n";
                store_word(*instruction, "R2");
                break;
            }
            case ir::Opcode::ICmp: {
                if (direct_icmp.count(instruction.get()) != 0) {
                    // The CondBr emits this comparison directly.
                    break;
                }
                if (is_wide(instruction->operands[0]->type)) {
                    if (instruction->icmp_predicate != ir::ICmpPredicate::Eq &&
                        instruction->icmp_predicate != ir::ICmpPredicate::Ne) {
                        const auto words = word_count(instruction->operands[0]->type);
                        const bool is_signed =
                            instruction->icmp_predicate == ir::ICmpPredicate::Slt ||
                            instruction->icmp_predicate == ir::ICmpPredicate::Sle ||
                            instruction->icmp_predicate == ir::ICmpPredicate::Sgt ||
                            instruction->icmp_predicate == ir::ICmpPredicate::Sge;
                        const auto predicate = instruction->icmp_predicate;
                        const auto suffix = "." + function.name + "." +
                                            std::to_string(synthetic_label);
                        ++synthetic_label;
                        const auto greater_label = ".Lcmp.greater" + suffix;
                        const auto less_label = ".Lcmp.less" + suffix;
                        const auto done_label = ".Lcmp.ordered.done" + suffix;
                        for (std::uint32_t word = words; word > 1; --word) {
                            load_word_at(instruction->operands[0], "R2", word - 1);
                            const auto compared =
                                compare_second_operand(instruction->operands[1], word - 1);
                            out += "    CMP R2, " + compared + "\n";
                            const bool high_signed = is_signed && word == words;
                            out += std::string(high_signed ? "    BGT " : "    BHI ") +
                                   greater_label + "\n";
                            out += std::string(high_signed ? "    BLT " : "    BCC ") +
                                   less_label + "\n";
                        }
                        load_word_at(instruction->operands[0], "R2", 0);
                        const auto compared =
                            compare_second_operand(instruction->operands[1], 0);
                        out += "    CMP R2, " + compared + "\n";
                        out += "    BHI " + greater_label + "\n";
                        out += "    BCC " + less_label + "\n";
                        const bool equal_true =
                            predicate == ir::ICmpPredicate::Uge ||
                            predicate == ir::ICmpPredicate::Sge ||
                            predicate == ir::ICmpPredicate::Ule ||
                            predicate == ir::ICmpPredicate::Sle;
                        const bool greater_true =
                            predicate == ir::ICmpPredicate::Ugt ||
                            predicate == ir::ICmpPredicate::Sgt ||
                            predicate == ir::ICmpPredicate::Uge ||
                            predicate == ir::ICmpPredicate::Sge;
                        const bool less_true =
                            predicate == ir::ICmpPredicate::Ult ||
                            predicate == ir::ICmpPredicate::Slt ||
                            predicate == ir::ICmpPredicate::Ule ||
                            predicate == ir::ICmpPredicate::Sle;
                        out += std::string("    LD R2, #") + (equal_true ? "1\n" : "0\n");
                        out += "    BRA " + done_label + "\n";
                        out += greater_label + ":\n";
                        out += std::string("    LD R2, #") +
                               (greater_true ? "1\n" : "0\n");
                        out += "    BRA " + done_label + "\n";
                        out += less_label + ":\n";
                        out += std::string("    LD R2, #") +
                               (less_true ? "1\n" : "0\n");
                        out += done_label + ":\n";
                        store_word(*instruction, "R2");
                        break;
                    }
                    const bool equality =
                        instruction->icmp_predicate == ir::ICmpPredicate::Eq;
                    const auto branch_label = ".Lcmp.branch." + function.name + "." +
                                              std::to_string(synthetic_label);
                    const auto done_label = ".Lcmp.done." + function.name + "." +
                                            std::to_string(synthetic_label);
                    ++synthetic_label;
                    const auto words = word_count(instruction->operands[0]->type);
                    for (std::uint32_t word = 0; word < words; ++word) {
                        load_word_at(instruction->operands[0], "R2", word);
                        const auto compared =
                            compare_second_operand(instruction->operands[1], word);
                        out += "    CMP R2, " + compared + "\n";
                        out += "    BNE " + branch_label + "\n";
                    }
                    out += std::string("    LD R2, #") + (equality ? "1\n" : "0\n");
                    out += "    BRA " + done_label + "\n";
                    out += branch_label + ":\n";
                    out += std::string("    LD R2, #") + (equality ? "0\n" : "1\n");
                    out += done_label + ":\n";
                    store_word(*instruction, "R2");
                    break;
                }
                load_word(instruction->operands[0], "R2");
                const auto compared = compare_second_operand(instruction->operands[1]);
                out += "    CMP R2, " + compared + "\n";
                const auto true_label = ".Lcmp.true." + function.name + "." +
                                        std::to_string(synthetic_label);
                const auto end_label = ".Lcmp.end." + function.name + "." +
                                       std::to_string(synthetic_label);
                ++synthetic_label;
                std::string condition = "BEQ";
                switch (instruction->icmp_predicate) {
                case ir::ICmpPredicate::Eq: condition = "BEQ"; break;
                case ir::ICmpPredicate::Ne: condition = "BNE"; break;
                case ir::ICmpPredicate::Ult: condition = "BCC"; break;
                case ir::ICmpPredicate::Ule: condition = "BLS"; break;
                case ir::ICmpPredicate::Ugt: condition = "BHI"; break;
                case ir::ICmpPredicate::Uge: condition = "BCS"; break;
                case ir::ICmpPredicate::Slt: condition = "BLT"; break;
                case ir::ICmpPredicate::Sle: condition = "BLE"; break;
                case ir::ICmpPredicate::Sgt: condition = "BGT"; break;
                case ir::ICmpPredicate::Sge: condition = "BGE"; break;
                }
                out += "    " + condition + " " + true_label + "\n";
                out += "    LD R2, #0\n";
                out += "    BRA " + end_label + "\n";
                out += true_label + ":\n";
                out += "    LD R2, #1\n";
                out += end_label + ":\n";
                store_word(*instruction, "R2");
                break;
            }
            case ir::Opcode::SIToFP:
            case ir::Opcode::UIToFP: {
                const auto source_bits = instruction->operands[0]->type->bits;
                const bool signed_source = instruction->opcode == ir::Opcode::SIToFP;
                if (source_bits <= 16) {
                    load_word(instruction->operands[0], "R2");
                    out += signed_source ? "    I2F F0, R2\n" : "    U2F F0, R2\n";
                } else if (source_bits == 32) {
                    load_word(instruction->operands[0], "R2");
                    load_word(instruction->operands[0], "R3", true);
                    out += std::string("    CALL ") +
                           (signed_source ? "__krc_i32_to_f64\n" : "__krc_u32_to_f64\n");
                } else {
                    for (std::uint32_t word = 0; word < 4; ++word) {
                        load_word_at(instruction->operands[0],
                                     "R" + std::to_string(2 + word), word);
                    }
                    out += std::string("    CALL ") +
                           (signed_source ? "__krc_i64_to_f64\n" : "__krc_u64_to_f64\n");
                }
                const auto width = type_size(instruction->type);
                if (width == 4) out += "    FRND F0\n";
                load_address(instruction.get(), "R2");
                out += width == 8 ? "    FST F0, [R2]\n" : "    FSTS F0, [R2]\n";
                break;
            }
            case ir::Opcode::FPTrunc:
            case ir::Opcode::FPExt: {
                // load_fp materialises a ConstantFloat operand. A constant has no
                // frame slot, and optimisation forwards a float local's initialiser
                // to its first use, so `float x = 2.5f; return x;` reaches this
                // case with `fpext f32 2.5 to f64` (load_address would diagnose
                // "has no frame slot"). The integer conversions below take the
                // same path for the same reason; KR32's load_fp is the model.
                const auto source_width = type_size(instruction->operands[0]->type);
                load_fp(instruction->operands[0], "F0", source_width);
                if (instruction->opcode == ir::Opcode::FPTrunc) out += "    FRND F0\n";
                const auto width = type_size(instruction->type);
                load_address(instruction.get(), "R2");
                out += width == 8 ? "    FST F0, [R2]\n" : "    FSTS F0, [R2]\n";
                break;
            }
            case ir::Opcode::FPToSI:
            case ir::Opcode::FPToUI: {
                const auto width = type_size(instruction->operands[0]->type);
                load_fp(instruction->operands[0], "F0", width);
                const auto target_bits = instruction->type->bits;
                const bool signed_target = instruction->opcode == ir::Opcode::FPToSI;
                if (target_bits <= 16) {
                    out += instruction->opcode == ir::Opcode::FPToSI
                               ? "    F2I R2, F0\n"
                               : "    F2U R2, F0\n";
                    store_word(*instruction, "R2");
                } else if (target_bits == 32) {
                    out += std::string("    CALL ") +
                           (signed_target ? "__krc_f64_to_i32\n"
                                          : "__krc_f64_to_u32\n");
                    store_word(*instruction, "R2");
                    store_word(*instruction, "R3", true);
                } else {
                    out += std::string("    CALL ") +
                           (signed_target ? "__krc_f64_to_i64\n"
                                          : "__krc_f64_to_u64\n");
                    for (std::uint32_t word = 0; word < 4; ++word) {
                        store_word_at(*instruction, "R" + std::to_string(2 + word),
                                      word);
                    }
                }
                break;
            }
            case ir::Opcode::ZExt:
            case ir::Opcode::SExt:
            case ir::Opcode::Trunc: {
                // A sub-word value of width W lives in the low W bits of its
                // first word. Every conversion normalizes those bits: a
                // truncation keeps the low target bits, a zero extension clears
                // the bits above the source width, and a sign extension copies
                // the source sign bit through every bit above it. The source's
                // higher bits are ignored, so a value from a load, a register or
                // a constant behaves the same. The 16-bit word has no immediate
                // AND wider than a byte, so a mask is two shifts.
                const auto source_bits = static_cast<unsigned>(
                    instruction->operands[0] && instruction->operands[0]->type
                        ? instruction->operands[0]->type->bits
                        : 0u);
                const auto target_bits = static_cast<unsigned>(
                    instruction->type ? instruction->type->bits : 0u);
                const auto source_words = word_count(instruction->operands[0]->type);
                const auto target_words = word_count(instruction->type);
                const auto low_mask = [](unsigned bits) -> std::uint64_t {
                    if (bits == 0) return 0;
                    return bits >= 64 ? ~std::uint64_t{0}
                                      : ((std::uint64_t{1} << bits) - 1u);
                };
                const auto shift_to_width = [&](std::string_view reg,
                                                unsigned width,
                                                bool arithmetic) {
                    if (width == 0 || width >= 16) return;
                    const auto amount = 16u - width;
                    out += "    SHL " + std::string(reg) + ", #" +
                           std::to_string(amount) + "\n";
                    out += std::string(arithmetic ? "    SAR " : "    SHR ") +
                           std::string(reg) + ", #" + std::to_string(amount) + "\n";
                };
                std::uint64_t source_constant = 0;
                if (constant_value(instruction->operands[0], source_constant)) {
                    std::uint64_t result = 0;
                    if (instruction->opcode == ir::Opcode::ZExt) {
                        result = source_constant & low_mask(source_bits);
                    } else if (instruction->opcode == ir::Opcode::SExt) {
                        result = source_constant & low_mask(source_bits);
                        if (source_bits != 0 && source_bits < 64 &&
                            (result & (std::uint64_t{1} << (source_bits - 1u))) !=
                                0) {
                            result |= ~low_mask(source_bits);
                        }
                    } else {
                        result = source_constant & low_mask(target_bits);
                    }
                    for (std::uint32_t word = 0; word < target_words; ++word) {
                        store_constant_word_at(
                            *instruction,
                            static_cast<std::uint16_t>(
                                (result >> (word * 16u)) & 0xFFFFu),
                            word);
                    }
                    break;
                }
                if (instruction->opcode == ir::Opcode::SExt) {
                    if (source_bits == 0) break;
                    // The sign lives in the word holding bit source_bits - 1,
                    // at a word-local bit that may be below bit 15.
                    const auto sign_word_index = (source_bits - 1u) / 16u;
                    const auto sign_shift = 15u - ((source_bits - 1u) % 16u);
                    if (target_words > source_words) {
                        // Fill words above the source repeat the sign.
                        load_word_at(instruction->operands[0], "R3",
                                     sign_word_index);
                        shift_to_width("R3", source_bits, true);
                        out += "    SAR R3, #15\n";
                    }
                    for (std::uint32_t word = 0; word < target_words; ++word) {
                        if (word < source_words) {
                            load_word_at(instruction->operands[0], "R2", word);
                            if (word == sign_word_index && sign_shift != 0) {
                                shift_to_width("R2", source_bits, true);
                            }
                            store_word_at(*instruction, "R2", word);
                        } else {
                            out += "    MOV R2, R3\n";
                            store_word_at(*instruction, "R2", word);
                        }
                    }
                    break;
                }
                if (instruction->opcode == ir::Opcode::ZExt) {
                    for (std::uint32_t word = 0; word < target_words; ++word) {
                        if (word < source_words) {
                            load_word_at(instruction->operands[0], "R2", word);
                            if (word == 0) {
                                shift_to_width("R2", source_bits, false);
                            }
                            store_word_at(*instruction, "R2", word);
                        } else {
                            store_constant_word_at(*instruction, 0, word);
                        }
                    }
                    break;
                }
                // Truncation keeps the low target bits and clears the rest.
                for (std::uint32_t word = 0; word < target_words; ++word) {
                    if (word < source_words) {
                        load_word_at(instruction->operands[0], "R2", word);
                        if (word == 0) {
                            shift_to_width("R2", target_bits, false);
                        }
                        store_word_at(*instruction, "R2", word);
                    } else {
                        store_constant_word_at(*instruction, 0, word);
                    }
                }
                break;
            }
            case ir::Opcode::BitCast:
                if (folded_geps.elided_casts.count(instruction.get()) != 0 ||
                    folded_casts.renames.count(instruction.get()) != 0 ||
                    folded_casts.constants.count(instruction.get()) != 0) {
                    break;
                }
                [[fallthrough]];
            case ir::Opcode::PtrToInt:
            case ir::Opcode::IntToPtr: {
                if (instruction->opcode == ir::Opcode::BitCast &&
                    (instruction->operands[0]->kind == ir::ValueKind::Function ||
                     instruction->operands[0]->kind == ir::ValueKind::Global)) {
                    out += "    LD R2, #" + instruction->operands[0]->name + "\n";
                    store_word(*instruction, "R2");
                    break;
                }
                const auto source_words = word_count(instruction->operands[0]->type);
                const auto target_words = word_count(instruction->type);
                for (std::uint32_t word = 0; word < target_words; ++word) {
                    if (word < source_words) {
                        std::uint16_t bits = 0;
                        if (constant_word(instruction->operands[0], word, bits)) {
                            store_constant_word_at(*instruction, bits, word);
                        } else {
                            load_word_at(instruction->operands[0], "R2", word);
                            store_word_at(*instruction, "R2", word);
                        }
                    } else {
                        store_constant_word_at(*instruction, 0, word);
                    }
                }
                break;
            }
            case ir::Opcode::GetElementPtr: {
                if (folded_geps.locations.count(instruction.get()) != 0 ||
                    folded_casts.renames.count(instruction.get()) != 0) {
                    break;
                }
                Kr216GepAddress address;
                if (!kr216_gep_address(*instruction, address, error)) return;
                load_word(instruction->operands[0], "R2");
                for (const auto& term : address.dynamic_indices) {
                    load_word(instruction->operands[term.operand], "R3");
                    const auto size = term.element_size;
                    if (size == 2) {
                        out += "    ADD R3, R3\n";
                    } else if (size == 4) {
                        out += "    SHL R3, #2\n";
                    } else if (size == 8) {
                        out += "    SHL R3, #3\n";
                    } else if (size != 1) {
                        out += "    LD R4, #" + std::to_string(size) + "\n";
                        out += "    MUL R3, R4\n";
                    }
                    out += "    ADD R2, R3\n";
                }
                if (address.offset != 0) {
                    add_immediate("R2", static_cast<std::int32_t>(address.offset));
                }
                store_word(*instruction, "R2");
                break;
            }
            case ir::Opcode::Br:
                if (instruction->successors.empty()) {
                    error = "kr216 branch has no destination";
                    return;
                }
                // BRA is the two-byte rel9 branch form; when the target is out of
                // range the assembler relaxes the site to an absolute JMP, so a
                // long jump pays three bytes and no more.
                out += "    BRA " + label_for(*instruction->successors[0]) + "\n";
                break;
            case ir::Opcode::CondBr:
                if (instruction->successors.size() < 2) {
                    error = "kr216 conditional branch needs two destinations";
                    return;
                }
                {
                    const auto* condition =
                        instruction->operands.empty()
                            ? nullptr
                            : dynamic_cast<const ir::Instruction*>(
                                  instruction->operands[0]);
                    if (condition != nullptr && direct_icmp.count(condition) != 0) {
                        // The comparison's only reader: compare its operands here
                        // and branch straight to the two successors. The inverse
                        // of the predicate names the false label, so the true
                        // successor stays first, exactly as the
                        // materialized-boolean path below branches on its zero
                        // test.
                        load_word(condition->operands[0], "R2");
                        const auto compared =
                            compare_second_operand(condition->operands[1]);
                        out += "    CMP R2, " + compared + "\n";
                        std::string inverse = "BNE";
                        switch (condition->icmp_predicate) {
                        case ir::ICmpPredicate::Eq: inverse = "BNE"; break;
                        case ir::ICmpPredicate::Ne: inverse = "BEQ"; break;
                        case ir::ICmpPredicate::Ult: inverse = "BCS"; break;
                        case ir::ICmpPredicate::Ule: inverse = "BHI"; break;
                        case ir::ICmpPredicate::Ugt: inverse = "BLS"; break;
                        case ir::ICmpPredicate::Uge: inverse = "BCC"; break;
                        case ir::ICmpPredicate::Slt: inverse = "BGE"; break;
                        case ir::ICmpPredicate::Sle: inverse = "BGT"; break;
                        case ir::ICmpPredicate::Sgt: inverse = "BLE"; break;
                        case ir::ICmpPredicate::Sge: inverse = "BLT"; break;
                        }
                        const auto false_label = ".Lcond.false." +
                                                 function.name + "." +
                                                 std::to_string(synthetic_label++);
                        out += "    " + inverse + " " + false_label + "\n";
                        out += "    BRA " + label_for(*instruction->successors[0]) +
                               "\n";
                        out += false_label + ":\n";
                        out += "    BRA " + label_for(*instruction->successors[1]) +
                               "\n";
                        break;
                    }
                }
                load_word(instruction->operands[0], "R2");
                compare_zero("R2");
                {
                    const auto false_label = ".Lcond.false." + function.name + "." +
                                             std::to_string(synthetic_label++);
                    out += "    BEQ " + false_label + "\n";
                    out += "    BRA " + label_for(*instruction->successors[0]) + "\n";
                    out += false_label + ":\n";
                    out += "    BRA " + label_for(*instruction->successors[1]) + "\n";
                }
                break;
            case ir::Opcode::Call:
            case ir::Opcode::Invoke: {
                const bool invoke = instruction->opcode == ir::Opcode::Invoke;
                const auto* callee = instruction->operands[0];
                std::vector<const ir::Value*> values;
                for (std::size_t index = 1; index < instruction->operands.size(); ++index) {
                    values.push_back(instruction->operands[index]);
                }
                const auto* callee_type = [&]() -> const ir::Type* {
                    if (!callee || !callee->type) return nullptr;
                    if (callee->type->kind == ir::TypeKind::Function) return callee->type;
                    if (callee->type->kind == ir::TypeKind::Pointer && callee->type->element &&
                        callee->type->element->kind == ir::TypeKind::Function) {
                        return callee->type->element;
                    }
                    return nullptr;
                }();
                // An unprototyped callee takes the all-stack path too: its type has no
        // parameter list to place arguments from (docs/abi-kr216.md, audit A9).
        const bool variadic_call =
            callee_type && (callee_type->variadic || callee_type->unprototyped);
                const auto arguments = classify_arguments(values, variadic_call);
                for (const auto& argument : arguments) {
                    if (argument.on_stack) continue;
                    if (argument.floating) {
                        const auto width = type_size(argument.value->type);
                        const bool constant =
                            argument.value->kind == ir::ValueKind::ConstantFloat;
                        if (constant) {
                            const auto* floating =
                                static_cast<const ir::ConstantFloat*>(argument.value);
                            std::uint64_t bits = 0;
                            if (width == 4) {
                                const float narrowed = static_cast<float>(floating->value);
                                std::memcpy(&bits, &narrowed, sizeof(narrowed));
                            } else {
                                std::memcpy(&bits, &floating->value, sizeof(floating->value));
                            }
                            for (std::uint32_t offset = width; offset > 0; offset -= 2) {
                                out += "    LD R7, #" +
                                       std::to_string(static_cast<std::uint16_t>(
                                           (bits >> ((offset - 2) * 8)) & 0xFFFF)) +
                                       "\n";
                                out += "    PUSH R7\n";
                            }
                            out += "    MOV R7, SP\n";
                        } else {
                            load_address(argument.value, "R7");
                        }
                        out += width == 8
                                   ? "    FLD F" +
                                         std::to_string(argument.fp_register) + ", [R7]\n"
                                   : "    FLDS F" +
                                         std::to_string(argument.fp_register) + ", [R7]\n";
                        if (constant) {
                            out += "    ADD SP, #" + std::to_string(width) + "\n";
                        }
                        continue;
                    }
                    const auto first = static_cast<std::uint32_t>(2 + argument.first_register);
                    if (argument.aggregate) {
                        load_address(argument.value, "R" + std::to_string(first));
                    } else {
                        for (std::uint32_t word = 0; word < argument.words; ++word) {
                            load_word_at(argument.value,
                                         "R" + std::to_string(first + word), word);
                        }
                    }
                }
                std::uint32_t pushed_words = 0;
                for (std::size_t index = arguments.size(); index > 0; --index) {
                    const auto& argument = arguments[index - 1];
                    if (!argument.on_stack) continue;
                    // Stage through R7, not R2: the register arguments already
                    // occupy R2-R5 and loading a stack argument into R2 would
                    // destroy argument 0 before the call.
                    if (argument.aggregate) {
                        load_address(argument.value, "R7",
                                     static_cast<std::uint32_t>(2 * pushed_words));
                        out += "    PUSH R7\n";
                        ++pushed_words;
                        continue;
                    }
                    if (argument.floating) {
                        const auto words = type_size(argument.value->type) / 2;
                        std::uint64_t bits = 0;
                        const auto* floating =
                            argument.value->kind == ir::ValueKind::ConstantFloat
                                ? static_cast<const ir::ConstantFloat*>(argument.value)
                                : nullptr;
                        if (floating) {
                            if (words == 2) {
                                const float narrowed = static_cast<float>(floating->value);
                                std::memcpy(&bits, &narrowed, sizeof(narrowed));
                            } else {
                                std::memcpy(&bits, &floating->value, sizeof(floating->value));
                            }
                        }
                        for (std::uint32_t word = 4; word > 0; --word) {
                            if (word <= words) {
                                if (floating) {
                                    out += "    LD R7, #" +
                                           std::to_string(static_cast<std::uint16_t>(
                                               (bits >> ((word - 1) * 16)) & 0xFFFF)) +
                                           "\n";
                                } else {
                                    load_word_at(argument.value, "R7", word - 1,
                                                 static_cast<std::uint32_t>(
                                                     2 * pushed_words));
                                }
                            } else {
                                out += "    LD R7, #0\n";
                            }
                            out += "    PUSH R7\n";
                            ++pushed_words;
                        }
                        continue;
                    }
                    for (std::uint32_t word = argument.words; word > 0; --word) {
                        load_word_at(argument.value, "R7", word - 1,
                                     static_cast<std::uint32_t>(2 * pushed_words));
                        out += "    PUSH R7\n";
                        ++pushed_words;
                    }
                }
                const ir::Value* direct_callee = resolve_elided(callee);
                const bool indirect_call =
                    direct_callee == nullptr ||
                    direct_callee->kind != ir::ValueKind::Function;
                // Load an indirect target before R6 receives the aggregate
                // destination: a far target load uses R6 as its address scratch,
                // so setting R6 first would leave the callee with a garbage
                // destination pointer.
                if (indirect_call) {
                    load_word(callee, "R7", false, pushed_words * 2);
                }
                const bool aggregate_return = is_aggregate(instruction->type);
                if (aggregate_return) {
                    const auto destination = slot(instruction.get()) + pushed_words * 2;
                    if (destination > 127) {
                        error = "kr216 aggregate destination offset is too large";
                        return;
                    }
                    out += "    MOV R6, SP\n";
                    add_immediate("R6", static_cast<std::int32_t>(destination));
                }
                std::string region_start;
                if (invoke) {
                    region_start = ".Linvoke." + function.name + "." +
                                   std::to_string(eh_regions_.size());
                    out += region_start + ":\n";
                }
                if (indirect_call) {
                    out += "    CALL R7\n";
                } else {
                    out += "    CALL " + direct_callee->name + "\n";
                }
                if (invoke) {
                    const std::string region_end = region_start + ".end";
                    out += region_end + ":\n";
                    if (instruction->successors.size() >= 2 &&
                        instruction->successors[1]) {
                        // A cleanup pad that resumes into itself must not be a
                        // protected region: the unwinder would re-enter the pad
                        // instead of continuing in the caller.
                        const bool self_resume =
                            direct_callee != nullptr &&
                            direct_callee->kind == ir::ValueKind::Function &&
                            direct_callee->name == "_Unwind_Resume" &&
                            instruction->successors[1] == block.get();
                        if (!self_resume) {
                            eh_regions_.push_back(
                                {region_start, region_end,
                                 label_for(*instruction->successors[1])});
                        }
                    }
                }
                if (pushed_words > 0) add_immediate("SP", static_cast<std::int32_t>(pushed_words * 2));
                if (!aggregate_return && instruction->type && !ir::is_void(instruction->type)) {
                    if (ir::is_float(instruction->type)) {
                        const auto width = type_size(instruction->type);
                        load_address(instruction.get(), "R2");
                        out += width == 8 ? "    FST F0, [R2]\n" : "    FSTS F0, [R2]\n";
                    } else {
                        const auto words = word_count(instruction->type);
                        for (std::uint32_t word = 0; word < words; ++word) {
                            store_word_at(*instruction, "R" + std::to_string(2 + word),
                                          word);
                        }
                    }
                }
                if (invoke && !instruction->successors.empty() &&
                    instruction->successors[0]) {
                    out += "    BRA " + label_for(*instruction->successors[0]) + "\n";
                }
                break;
            }
            case ir::Opcode::LandingPad: {
                if (!layout.has_eh_scratch) {
                    error = "kr216 landing pad has no frame scratch";
                    return;
                }
                frame_store(layout.eh_scratch, "R2");
                frame_store(layout.eh_scratch + 4, "R3");
                out += "    MOV R2, SP\n";
                add_immediate("R2", static_cast<std::int32_t>(layout.eh_scratch));
                store_word(*instruction, "R2");
                break;
            }
            case ir::Opcode::Resume:
                load_word(instruction->operands[0], "R2");
                out += "    CALL _Unwind_Resume\n";
                out += "    HALT\n";
                break;
            case ir::Opcode::Ret:
                if (!instruction->operands.empty() && instruction->operands[0]) {
                    const auto& value = instruction->operands[0];
                    if (is_aggregate(value->type)) {
                        if (!layout.has_return_pointer) {
                            error = "kr216 aggregate return has no destination";
                            return;
                        }
                        const auto size = type_size(value->type);
                        const auto source = slot(value);
                        // Mirror the Load/Store byte-exact tail: an odd
                        // explicit-layout record copies its last byte with
                        // LDBU/STB rather than reading and writing one byte past
                        // the object as a final 2-byte word.
                        const bool byte_exact_tail =
                            (size % kSlotSize != 0) &&
                            has_explicit_record_layout(value->type);
                        frame_load(layout.return_pointer, "R7");
                        for (std::uint32_t offset = 0;
                             byte_exact_tail ? offset + kSlotSize <= size
                                             : offset < size;
                             offset += kSlotSize) {
                            frame_load(source + offset, "R6");
                            out += "    ST [R7+" + std::to_string(offset) + "], R6\n";
                        }
                        if (byte_exact_tail) {
                            const auto tail = size - 1;
                            frame_load_byte(source + tail, "R6");
                            out += "    STB [R7+" + std::to_string(tail) +
                                   "], R6\n";
                        }
                    } else if (ir::is_float(value->type)) {
                        load_fp(value, "F0", type_size(value->type));
                    } else {
                        const auto words = word_count(value->type);
                        for (std::uint32_t word = 0; word < words; ++word) {
                            load_word_at(value, "R" + std::to_string(2 + word), word);
                        }
                    }
                }
                out += "    BRA " + ret_label + "\n";
                break;
            case ir::Opcode::Unreachable:
                out += "    BRA " + ret_label + "\n";
                break;
            default:
                error = "kr216 backend does not support opcode " +
                        std::string(ir::opcode_name(instruction->opcode));
                return;
            }
        }
    }
    const auto& display_name =
        function.debug_name.empty() ? function.name : function.debug_name;
    // The F range is [begin label, ret label): the ret label sits before the
    // epilogue, so a pc in the epilogue names no function (KR32/KR16's policy) and
    // every call site's return address stays inside the caller's range. The
    // second F token is the start label, no longer the bare symbol, so two
    // translation units with the same internal name keep their own ranges; the
    // display name is the first token and is what a debugger shows.
    // A display name such as `S::operator bool` contains a space; quote it so
    // the linker's F and K record parsers read it as one field.
    const auto scope_name =
        debug_identity == function.name ? function.name : display_name;
    debug_info_ += "F " + krc::debug::encode_debug_name(display_name) + " " +
                   begin_label + " " + ret_label + " " +
                   std::to_string(layout.frame_size) + " " +
                   debug_type_name(function.type ? function.type->return_type : nullptr) +
                   std::string(1, '\0');
    debug_info_ += "K " + krc::debug::encode_debug_name(debug_identity) + " " +
                   krc::debug::encode_debug_name(scope_name) + " - " + begin_label +
                   " " + ret_label + std::string(1, '\0');
    const auto frame_offset = [&](std::uint32_t slot_offset) {
        return layout.frame_size >= slot_offset ? layout.frame_size - slot_offset : 0u;
    };
    std::unordered_set<std::string> debug_variable_names;
    std::unordered_set<std::string> parameter_names;
    for (const auto& parameter : function.parameters) {
        parameter_names.insert(parameter->name);
        const auto found = layout.slots.find(parameter.get());
        if (found == layout.slots.end() || !parameter->type) continue;
        if (!debug_variable_names.insert(function.name + "." + parameter->name).second) {
            continue;
        }
        // A by-value record parameter's hidden pointer is spilled by IRGen to a
        // `<parameter>.indirect` slot; record it as an indirect variable (v1.2,
        // ADR 0067) so the debugger dereferences the slot and shows the live
        // object. The marker distinguishes it from an ordinary pointer parameter.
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
            const auto home = layout.allocas.find(indirect_home);
            const auto element = indirect_home->allocated_type->element;
            if (home != layout.allocas.end()) {
                add_debug_type(element);
                debug_info_ += "I " + debug_identity + " " + parameter->name + " " +
                               std::to_string(frame_offset(home->second)) + " " +
                               debug_type_name(element) + " " +
                               std::to_string(type_size(element)) +
                               std::string(1, '\0');
                debug_info_ += "W " + debug_identity + " " + parameter->name +
                               " param " +
                               krc::debug::encode_debug_name(display_name) +
                               " 0x0" + std::string(1, '\0');
                continue;
            }
        }
        add_debug_type(parameter->type);
        debug_info_ += "V " + debug_identity + " " + parameter->name + " " +
                       std::to_string(frame_offset(found->second)) + " " +
                       debug_type_name(parameter->type) + " " +
                       std::to_string(type_size(parameter->type)) +
                       std::string(1, '\0');
        debug_info_ += "W " + debug_identity + " " + parameter->name + " param " +
                       krc::debug::encode_debug_name(display_name) + " 0x0" +
                       std::string(1, '\0');
    }
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode != ir::Opcode::Alloca ||
                !instruction->allocated_type) {
                continue;
            }
            const auto recorded = recorded_variable_name(instruction->name);
            if (!recorded) {
                continue;
            }
            const std::string& name = *recorded;
            if (parameter_names.contains(name)) continue;
            const auto found = layout.allocas.find(instruction.get());
            if (found == layout.allocas.end()) continue;
            if (!debug_variable_names.insert(function.name + "." + name).second) continue;
            add_debug_type(instruction->allocated_type);
            debug_info_ += "V " + debug_identity + " " + name + " " +
                           std::to_string(frame_offset(found->second)) + " " +
                           debug_type_name(instruction->allocated_type) + " " +
                           std::to_string(type_size(instruction->allocated_type)) +
                           std::string(1, '\0');
            debug_info_ += "W " + debug_identity + " " + name + " local " +
                           krc::debug::encode_debug_name(display_name) + " 0x0" +
                           std::string(1, '\0');
        }
    }

    out += ret_label + ":\n";
    out += "    LEAVE #0\n";
    out += "    RET\n";
    if (!eh_regions_.empty()) {
        out += ".section .cpp_except\n";
        out += ".align 2\n";
        out += ".word 0xE216\n";
        out += ".word " + function.name + "\n";
        out += ".word " + ret_label + "\n";
        out += ".word " + std::to_string(layout.frame_size) + "\n";
        out += ".word " + std::to_string(eh_regions_.size()) + "\n";
        for (const auto& region : eh_regions_) {
            out += ".word " + region.start + "\n";
            out += ".word " + region.end + "\n";
            out += ".word " + region.pad + "\n";
        }
        out += ".text\n";
    }
}

std::string fold_sp_arithmetic_to_lea(std::string_view assembly);
std::string reuse_frame_addresses(std::string_view assembly);
std::string fold_stack_self_address(std::string_view assembly);
std::string fold_bool_stores(std::string_view assembly);
std::string eliminate_kr216_redundant_frame_loads(std::string_view assembly);
std::string forward_kr216_frame_loads_across_blocks(std::string_view assembly);
std::string eliminate_kr216_dead_stores(std::string_view assembly);
std::string coalesce_store_values(std::string_view assembly);
std::string invert_branch_diamonds(std::string_view assembly);
std::string remove_kr216_redundant_jumps(std::string_view assembly);

std::optional<std::string> Kr216Backend::emit(std::string& error) const {
    static_cast<void>(profile_);
    static_cast<void>(level_);
    std::string out = "; KR216 assembly generated by krc\n";
    debug_info_.clear();
    debug_sources_.clear();
    debug_types_.clear();
    next_debug_source_ = 0;
    debug_label_prefix_ = make_debug_label_prefix();
    out += ".text\n";
    out += ".extern __krc_udiv32\n";
    out += ".extern __krc_urem32\n";
    out += ".extern __krc_sdiv32\n";
    out += ".extern __krc_srem32\n";

    out += ".extern __krc_shl32\n";
    out += ".extern __krc_shr32\n";
    out += ".extern __krc_sar32\n";
    out += ".extern __krc_shl64\n";
    out += ".extern __krc_shr64\n";
    out += ".extern __krc_sar64\n";
    out += ".extern __krc_mul64\n";
    out += ".extern __krc_udiv64\n";
    out += ".extern __krc_urem64\n";
    out += ".extern __krc_sdiv64\n";
    out += ".extern __krc_srem64\n";
    out += ".extern __krc_i32_to_f64\n";
    out += ".extern __krc_u32_to_f64\n";
    out += ".extern __krc_i64_to_f64\n";
    out += ".extern __krc_u64_to_f64\n";
    out += ".extern __krc_f64_to_i32\n";
    out += ".extern __krc_f64_to_u32\n";
    out += ".extern __krc_f64_to_i64\n";
    out += ".extern __krc_f64_to_u64\n";
    out += ".extern _Unwind_Resume\n";
    std::size_t debug_function_index = 0;
    for (const auto& function : module_.functions()) {
        if (function->declaration) {
            out += ".extern " + function->name + "\n";
            continue;
        }
        for (const auto& parameter : function->parameters) {
            if (!parameter->type) continue;

        }
        const auto layout = layout_function(*function, error);
        if (!error.empty()) return std::nullopt;
        out += ".section .text." + function->name + "\n";
        emit_function(out, *function, layout, debug_function_index, error);
        if (!error.empty()) return std::nullopt;
        ++debug_function_index;
    }
    // An internal-linkage object's bridge label is per object: the linker's
    // name-keyed map keeps the first definition, so a bare `counter` from a
    // second unit would resolve to the first unit's storage. External and weak
    // definitions keep their bare symbol, whose name is already link-unique (a
    // weak definition that another object also has is one object after the link,
    // and one G record should describe it).
    std::unordered_map<const ir::GlobalVariable*, std::string> debug_global_labels;
    std::size_t debug_global_index = 0;
    for (const auto& global : module_.globals()) {
        if (global->external) {
            out += ".extern " + global->name + "\n";
            continue;
        }
        const auto size = type_size(global->element_type);
        const auto* data =
            dynamic_cast<const ir::ConstantDataArray*>(global->initializer);
        const auto* constant =
            dynamic_cast<const ir::ConstantInt*>(global->initializer);
        const bool zero_initialized =
            global->initializer == nullptr ||
            (constant != nullptr && constant->value == 0) ||
            (data != nullptr &&
             std::all_of(data->bytes.begin(), data->bytes.end(),
                         [](std::uint8_t byte) { return byte == 0; }));
        if (global->section == ir::GlobalSection::InitArray) {
            out += ".init_array\n";
        } else if (global->section == ir::GlobalSection::FiniArray) {
            out += ".fini_array\n";
        } else if (global->name.starts_with(".str.")) {
            out += ".rodata\n";
        } else {
            out += zero_initialized ? ".bss\n" : ".data\n";
        }
        // The IR global carries the declaration's alignment (its natural type
        // alignment, raised by `alignas`). Emitting it keeps a `double` at an
        // eight-byte offset and raises the section's own alignment in the
        // assembler, so the linker places the section base at the same boundary.
        const auto natural =
            std::min<std::uint32_t>(type_alignment(global->element_type), 8);
        const auto alignment =
            std::max<std::uint32_t>(global->alignment, natural);
        out += "    .align " + std::to_string(alignment) + "\n";
        if (!global->internal) out += ".global " + global->name + "\n";
        out += global->name + ":\n";
        if (global->internal) {
            const std::string label = ".L" + debug_label_prefix_ + ".glb" +
                                      std::to_string(debug_global_index);
            out += label + ":\n";
            debug_global_labels.emplace(global.get(), label);
        }
        ++debug_global_index;
        if (zero_initialized) {
            out += "    .space " + std::to_string(size) + "\n";
            continue;
        }
        if (const auto* addresses =
                dynamic_cast<const ir::ConstantAddressArray*>(global->initializer)) {
            for (const auto* element : addresses->elements) {
                if (element && (element->kind == ir::ValueKind::Function ||
                                element->kind == ir::ValueKind::Global)) {
                    out += "    .word " + element->name + "\n";
                } else {
                    out += "    .word 0\n";
                }
            }
            continue;
        }
        if (data != nullptr) {
            out += "    .byte ";
            for (std::size_t index = 0; index < data->bytes.size(); ++index) {
                if (index != 0) out += ", ";
                out += std::to_string(data->bytes[index]);
            }
            out += "\n";
            if (data->bytes.size() % 2 != 0) out += "    .byte 0\n";
            continue;
        }
        if (constant != nullptr) {
            // Emit exactly the declared object's bytes. Rounding an i8 global up
            // to one 16-bit word made the next global start two bytes later than
            // its size and alignment allowed.
            const auto value = static_cast<std::uint64_t>(constant->value);
            std::uint32_t offset = 0;
            for (; offset + 2 <= size; offset += 2) {
                out += "    .word " +
                       std::to_string(static_cast<std::uint16_t>(
                           (value >> (offset * 8)) & 0xFFFF)) +
                       "\n";
            }
            if (offset < size) {
                out += "    .byte " +
                       std::to_string(static_cast<unsigned>(
                           (value >> (offset * 8)) & 0xFF)) +
                       "\n";
            }
            continue;
        }
        for (std::uint32_t offset = 0; offset < size; offset += 2) out += "    .word 0\n";
    }
    for (const auto& global : module_.globals()) {
        if (global->external ||
            global->section != ir::GlobalSection::Default) {
            continue;
        }
        add_debug_type(global->element_type);
        std::string label = global->name;
        const auto found = debug_global_labels.find(global.get());
        if (found != debug_global_labels.end()) {
            label = found->second;
        }
        debug_info_ += "G " + global->name + " " + label + " " +
                       debug_type_name(global->element_type) + " " +
                       std::to_string(type_size(global->element_type)) +
                       std::string(1, '\0');
    }
    // The Register class carries a 16-bit immediate in three bytes, but R0/R1
    // already hold 0/1. An immediate 0 or 1 is a two-byte MOV, and it is the
    // most common constant in lowered address and condition code.
    for (int reg = 2; reg <= 10; ++reg) {
        const std::string name = "R" + std::to_string(reg);
        const auto replace_all = [&](const std::string& from,
                                     const std::string& to) {
            std::size_t position = 0;
            while ((position = out.find(from, position)) != std::string::npos) {
                out.replace(position, from.size(), to);
                position += to.size();
            }
        };
        replace_all("    LD " + name + ", #0\n", "    MOV " + name + ", R0\n");
        replace_all("    LD " + name + ", #1\n", "    MOV " + name + ", R1\n");
        replace_all("    ADD " + name + ", #0\n", "");
    }
    if (optimizes(level_)) {
        const int passes = is_aggressive(level_) ? 2 : 1;
        for (int pass = 0; pass < passes; ++pass) {
            const auto before = out;
            out = fold_sp_arithmetic_to_lea(out);
            out = reuse_frame_addresses(out);
            // The frame-address fold runs after the SP-to-LEA and address-reuse
            // passes so it can rewrite the LEAs and the surviving long-form
            // setups they leave behind; see fold_frame_addresses.
            out = fold_frame_addresses(out);
            out = fold_stack_self_address(out);
            out = coalesce_store_values(out);
            out = fold_bool_stores(out);
            out = eliminate_kr216_redundant_frame_loads(out);
            out = eliminate_kr216_dead_stores(out);
            out = invert_branch_diamonds(out);
            out = remove_kr216_redundant_jumps(out);
            out = forward_kr216_frame_loads_across_blocks(out);
            if (pass > 0 && out.size() >= before.size()) {
                out = before;
            }
        }
        // Run once after the older text passes: they predate auto-increment
        // operands and must not be asked to reason about the updated base.
        out = fold_kr216_auto_increment_addresses(out);
    }
    return out;
}

std::string coalesce_store_values(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim(lines[index]);
        if (move.rfind("MOV ", 0) != 0) {
            continue;
        }
        const auto move_comma = move.find(',');
        if (move_comma == std::string_view::npos) {
            continue;
        }
        const auto destination = trim(move.substr(4, move_comma - 4));
        const auto source = trim(move.substr(move_comma + 1));
        if (destination.empty() || source.empty()) {
            continue;
        }
        std::size_t store = index + 1;
        while (store < lines.size()) {
            const auto candidate = trim(lines[store]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++store;
                continue;
            }
            break;
        }
        if (store >= lines.size()) {
            continue;
        }
        const auto store_text = trim(lines[store]);
        const auto space = store_text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = store_text.substr(0, space);
        if (mnemonic != "ST" && mnemonic != "STB" && mnemonic != "STW") {
            continue;
        }
        const auto comma = store_text.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        const auto address = trim(store_text.substr(
            mnemonic.size(), comma - mnemonic.size()));
        const auto value = trim(store_text.substr(comma + 1));
        if (value != destination || address.empty() || address.front() != '[') {
            continue;
        }
        bool safe = false;
        for (std::size_t after = store + 1; after < lines.size(); ++after) {
            const auto candidate = trim(lines[after]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (candidate.back() == ':') {
                break;
            }
            const auto candidate_space = candidate.find_first_of(" \t");
            const auto candidate_mnemonic =
                candidate_space == std::string_view::npos
                    ? candidate
                    : candidate.substr(0, candidate_space);
            if (candidate_mnemonic == "RET" || candidate_mnemonic == "HLT") {
                safe = true;
                break;
            }
            if (candidate_mnemonic == "CALL" || candidate_mnemonic == "JMP" ||
                (candidate_mnemonic.size() > 1 &&
                 candidate_mnemonic[0] == 'B')) {
                break;
            }
            if (candidate.find(destination) == std::string_view::npos) {
                continue;
            }
            const auto candidate_comma = candidate.find(',');
            const auto first = trim(candidate.substr(
                candidate_mnemonic.size(),
                candidate_comma == std::string_view::npos
                    ? std::string_view::npos
                    : candidate_comma - candidate_mnemonic.size()));
            safe = first == destination;
            break;
        }
        if (safe) {
            dead[index] = true;
        }
        replacements[store] = "    " + std::string(mnemonic) + " " +
                              std::string(address) + ", " + std::string(source);
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

// The backend spells an unconditional branch to a label `BRA` so the assembler
// can use the two-byte rel9 form (and relax it to an absolute JMP when the
// target is out of range). The text passes below pattern-match the
// unconditional jump, so they accept both spellings: `JMP` still reaches them
// from hand-written assembly and from text produced before a pass runs.
bool is_unconditional_label_jump(std::string_view text) {
    return text.rfind("JMP ", 0) == 0 || text.rfind("BRA ", 0) == 0;
}

// A conditional branch over a following branch is a two-step fold:
//   `Bcc target; BRA body; target:; BRA else; body:`
// first becomes `B!cc body; target:; BRA else; body:` and then, because `body`
// follows the unconditional branch, `Bcc else; body:`. The emitter names the
// false target with the synthetic `.Lcond.false.*` prefix and that conditional
// is its only reader, so rewriting it also removes the now-dead label; the
// branch-reference count guards that deletion. Both folds run to a fixed point
// here so the single text pass at `-O1` reaches the one-branch form as well as
// the two-pass `-O2` pipeline. A folded conditional can name a farther block
// than before, so this pass computes no distance: the assembler's disp9
// relaxation widens an out-of-range branch to an inverted branch over a JMP.
std::string invert_branch_diamonds(std::string_view assembly) {
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto inverse = [](std::string_view condition) -> std::string_view {
        if (condition == "BEQ") return "BNE";
        if (condition == "BNE") return "BEQ";
        if (condition == "BLT") return "BGE";
        if (condition == "BGE") return "BLT";
        if (condition == "BGT") return "BLE";
        if (condition == "BLE") return "BGT";
        if (condition == "BCS") return "BCC";
        if (condition == "BCC") return "BCS";
        if (condition == "BMI") return "BPL";
        if (condition == "BPL") return "BMI";
        if (condition == "BVS") return "BVC";
        if (condition == "BVC") return "BVS";
        if (condition == "BHI") return "BLS";
        if (condition == "BLS") return "BHI";
        return {};
    };
    const auto is_synthetic_false_label = [](std::string_view label) {
        return label.rfind(".Lcond.false.", 0) == 0;
    };
    const auto branch_target = [&](std::string_view candidate)
        -> std::string_view {
        candidate = trim(candidate);
        if (candidate.empty() || candidate.front() == ';') return {};
        const auto space = candidate.find_first_of(" \t");
        if (space == std::string_view::npos) return {};
        const auto mnemonic = candidate.substr(0, space);
        if (mnemonic.rfind("B", 0) != 0 && mnemonic != "JMP" &&
            mnemonic != "CALL") {
            return {};
        }
        auto operand = trim(candidate.substr(space));
        const auto comment = operand.find(';');
        if (comment != std::string_view::npos) {
            operand = trim(operand.substr(0, comment));
        }
        return operand;
    };
    std::string text(assembly);
    for (;;) {
        std::istringstream input{text};
        std::string line;
        std::vector<std::string> lines;
        while (std::getline(input, line)) {
            lines.push_back(line);
        }
        // Deleting a label is only safe while the branch being rewritten is its
        // sole reader, so count every branch target before folding.
        std::unordered_map<std::string, std::size_t> branch_references;
        for (const auto& candidate : lines) {
            const auto target = branch_target(candidate);
            if (!target.empty()) ++branch_references[std::string(target)];
        }
        std::vector<bool> dead(lines.size(), false);
        std::vector<std::string> replacements(lines.size());
        bool changed = false;
        for (std::size_t index = 0; index < lines.size(); ++index) {
            const auto branch = trim(lines[index]);
            const auto space = branch.find_first_of(" \t");
            if (space == std::string_view::npos) {
                continue;
            }
            const auto condition = branch.substr(0, space);
            const auto inverted = inverse(condition);
            if (inverted.empty()) {
                continue;
            }
            const auto target = trim(branch.substr(space));
            std::size_t jump = index + 1;
            while (jump < lines.size()) {
                const auto candidate = trim(lines[jump]);
                if (candidate.empty() || candidate.front() == ';' ||
                    (candidate.back() == ':' &&
                     candidate.rfind(".Ldbg.", 0) == 0)) {
                    ++jump;
                    continue;
                }
                break;
            }
            if (jump >= lines.size()) {
                continue;
            }
            const auto jump_text = trim(lines[jump]);
            if (!is_unconditional_label_jump(jump_text)) {
                continue;
            }
            const auto body = trim(jump_text.substr(4));
            std::size_t label = jump + 1;
            while (label < lines.size()) {
                const auto candidate = trim(lines[label]);
                if (candidate.empty() || candidate.front() == ';' ||
                    (candidate.back() == ':' &&
                     candidate.rfind(".Ldbg.", 0) == 0)) {
                    ++label;
                    continue;
                }
                break;
            }
            if (label >= lines.size()) {
                continue;
            }
            const auto label_text = trim(lines[label]);
            if (label_text.back() != ':' ||
                label_text.substr(0, label_text.size() - 1) != target) {
                continue;
            }
            replacements[index] =
                "    " + std::string(inverted) + " " + std::string(body);
            dead[jump] = true;
            if (is_synthetic_false_label(target) &&
                branch_references[std::string(target)] == 1) {
                dead[label] = true;
            }
            changed = true;
        }
        if (!changed) {
            return text;
        }
        std::string result;
        for (std::size_t index = 0; index < lines.size(); ++index) {
            if (dead[index]) {
                continue;
            }
            if (!replacements[index].empty()) {
                result += replacements[index];
                result += '\n';
                continue;
            }
            result += lines[index];
            result += '\n';
        }
        text = std::move(result);
    }
}

std::string remove_kr216_redundant_jumps(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    std::vector<bool> dead(lines.size(), false);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto text = trim(lines[index]);
        if (!is_unconditional_label_jump(text)) {
            continue;
        }
        const auto target = trim(text.substr(4));
        std::size_t next = index + 1;
        while (next < lines.size()) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++next;
                continue;
            }
            break;
        }
        if (next >= lines.size()) {
            continue;
        }
        const auto candidate = trim(lines[next]);
        if (candidate.back() != ':' || candidate.size() <= target.size()) {
            continue;
        }
        if (candidate.substr(0, candidate.size() - 1) == target) {
            dead[index] = true;
        }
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

std::string eliminate_kr216_dead_stores(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto frame_address = [&](std::string_view text, std::string& slot) {
        text = trim(text);
        if (text.rfind("[SP+", 0) != 0 || text.back() != ']') {
            return false;
        }
        slot = std::string(text.substr(4, text.size() - 5));
        return true;
    };
    std::vector<bool> dead(lines.size(), false);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto text = trim(lines[index]);
        const auto space = text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = text.substr(0, space);
        if (mnemonic != "ST" && mnemonic != "STB" && mnemonic != "STW") {
            continue;
        }
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string slot;
        if (!frame_address(text.substr(mnemonic.size(),
                                       comma - mnemonic.size()),
                           slot)) {
            continue;
        }
        for (std::size_t next = index + 1; next < lines.size(); ++next) {
            const auto candidate = trim(lines[next]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            if (candidate.back() == ':') {
                break;
            }
            const auto next_space = candidate.find_first_of(" \t");
            const auto next_mnemonic =
                next_space == std::string_view::npos
                    ? candidate
                    : candidate.substr(0, next_space);
            if (next_mnemonic == "CALL" || next_mnemonic == "JMP" ||
                next_mnemonic == "RET" || next_mnemonic == "HLT" ||
                (next_mnemonic.size() > 1 && next_mnemonic.front() == 'B')) {
                break;
            }
            if (next_mnemonic == "ST" || next_mnemonic == "STB" ||
                next_mnemonic == "STW") {
                const auto next_comma = candidate.find(',');
                std::string next_slot;
                if (next_comma != std::string_view::npos &&
                    frame_address(candidate.substr(
                                      next_mnemonic.size(),
                                      next_comma - next_mnemonic.size()),
                                  next_slot)) {
                    if (next_slot == slot) {
                        dead[index] = true;
                    }
                    break;
                }
                break;  // a store through a pointer may alias the frame slot
            }
            if (next_mnemonic == "LD" || next_mnemonic == "LDB" ||
                next_mnemonic == "LDW" || next_mnemonic == "LDBU" ||
                next_mnemonic == "LDBS") {
                const auto next_comma = candidate.find(',');
                std::string next_slot;
                if (next_comma != std::string_view::npos &&
                    frame_address(candidate.substr(
                                      next_comma + 1),
                                  next_slot)) {
                    if (next_slot == slot) {
                        break;
                    }
                    continue;
                }
                break;  // a pointer load may observe the frame slot
            }
        }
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

std::string reuse_frame_addresses(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++at;
                continue;
            }
            break;
        }
        return at;
    };
    const auto parse_offset = [](std::string_view text) -> int {
        const auto hash = text.rfind('#');
        if (hash == std::string_view::npos || hash + 1 >= text.size()) {
            return -1;
        }
        int value = 0;
        for (std::size_t index = hash + 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return -1;
            }
            value = value * 10 + (text[index] - '0');
            if (value > 0x7FFF) {
                return -1;
            }
        }
        return value;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    int active = 0;
    bool has_active = false;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto text = trim(lines[index]);
        if (text.empty() || text.front() == ';' ||
            (text.back() == ':' && text.rfind(".Ldbg.", 0) == 0)) {
            continue;
        }
        if (text == "MOV R7, SP") {
            const auto load = next_instruction(index + 1);
            if (load < lines.size() &&
                trim(lines[load]).rfind("LD R6, #", 0) == 0) {
                const auto add = next_instruction(load + 1);
                if (add < lines.size() &&
                    trim(lines[add]) == "ADD R7, R6") {
                    const int offset = parse_offset(trim(lines[load]));
                    if (offset < 0) {
                        has_active = false;
                        index = add;
                        continue;
                    }
                    if (has_active) {
                        const int delta = offset - active;
                        if (delta == 0) {
                            dead[index] = true;
                            dead[load] = true;
                            dead[add] = true;
                        } else if (delta > 0 && delta <= 127) {
                            dead[index] = true;
                            dead[load] = true;
                            replacements[add] = "    ADD R7, #";
                            replacements[add] += std::to_string(delta);
                        } else if (delta < 0 && -delta <= 127) {
                            dead[index] = true;
                            dead[load] = true;
                            replacements[add] = "    SUB R7, #";
                            replacements[add] += std::to_string(-delta);
                        }
                    }
                    active = offset;
                    has_active = true;
                    index = add;
                    continue;
                }
            }
        }
        if (!has_active) {
            continue;
        }
        if (text.back() == ':') {
            has_active = false;
            continue;
        }
        const auto space = text.find_first_of(" \t");
        const auto mnemonic =
            space == std::string_view::npos ? text : text.substr(0, space);
        if (mnemonic == "CALL" || mnemonic == "RET" || mnemonic == "HLT" ||
            mnemonic == "ENTER" || mnemonic == "LEAVE" ||
            mnemonic == "JMP" || mnemonic == "BRA" ||
            (mnemonic.size() > 1 && mnemonic.front() == 'B')) {
            has_active = false;
            continue;
        }
        if (text.find("R7") == std::string_view::npos) {
            continue;
        }
        const auto comma = text.find(',');
        const auto first = trim(text.substr(
            mnemonic.size(), comma == std::string_view::npos
                                  ? std::string_view::npos
                                  : comma - mnemonic.size()));
        const bool access = text.find("[R7") != std::string_view::npos;
        if (!access || first == "R7") {
            has_active = false;
        }
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

std::string fold_stack_self_address(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++at;
                continue;
            }
            break;
        }
        return at;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (trim(lines[index]) != "MOV R3, SP") {
            continue;
        }
        const auto access = next_instruction(index + 1);
        if (access >= lines.size()) {
            continue;
        }
        const auto text = trim(lines[access]);
        const auto space = text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = text.substr(0, space);
        const bool is_load = mnemonic == "LD" || mnemonic == "LDB" ||
                             mnemonic == "LDW" || mnemonic == "LDBU" ||
                             mnemonic == "LDBS";
        const bool is_store = mnemonic == "ST" || mnemonic == "STB" ||
                              mnemonic == "STW";
        if (!is_load && !is_store) {
            continue;
        }
        const auto comma = text.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string load_destination;
        std::string store_value;
        auto address = trim(text.substr(comma + 1));
        if (is_load) {
            load_destination =
                std::string(trim(text.substr(mnemonic.size(),
                                             comma - mnemonic.size())));
        } else {
            address = trim(text.substr(mnemonic.size(),
                                       comma - mnemonic.size()));
            store_value = std::string(trim(text.substr(comma + 1)));
        }
        if (address != "[R3]") {
            continue;
        }
        bool safe = false;
        for (auto after = next_instruction(access + 1); after < lines.size();
             after = next_instruction(after + 1)) {
            const auto candidate = trim(lines[after]);
            if (candidate.back() == ':') {
                continue;
            }
            const auto candidate_space = candidate.find_first_of(" \t");
            const auto candidate_mnemonic =
                candidate_space == std::string_view::npos
                    ? candidate
                    : candidate.substr(0, candidate_space);
            if (candidate_mnemonic == "RET" || candidate_mnemonic == "HLT") {
                safe = true;
                break;
            }
            if (candidate_mnemonic == "CALL" || candidate_mnemonic == "JMP" ||
                (candidate_mnemonic.size() > 1 &&
                 candidate_mnemonic.front() == 'B')) {
                break;
            }
            if (candidate.find("R3") == std::string_view::npos) {
                continue;
            }
            const auto candidate_comma = candidate.find(',');
            const auto first = trim(candidate.substr(
                candidate_mnemonic.size(),
                candidate_comma == std::string_view::npos
                    ? std::string_view::npos
                    : candidate_comma - candidate_mnemonic.size()));
            safe = first == "R3";
            break;
        }
        if (!safe) {
            continue;
        }
        replacements[access] =
            is_load ? "    " + std::string(mnemonic) + " " + load_destination +
                          ", [SP]"
                    : "    " + std::string(mnemonic) + " [SP], " +
                          store_value;
        dead[index] = true;
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

std::string fold_bool_stores(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++at;
                continue;
            }
            break;
        }
        return at;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (trim(lines[index]) != "MOV R2, R0") {
            continue;
        }
        const auto jump = index + 1;
        if (jump >= lines.size() ||
            !is_unconditional_label_jump(trim(lines[jump]))) {
            continue;
        }
        const auto end_label = std::string(trim(trim(lines[jump]).substr(4)));
        const auto true_label = next_instruction(jump + 1);
        if (true_label >= lines.size()) {
            continue;
        }
        const auto true_text = trim(lines[true_label]);
        if (true_text.back() != ':') {
            continue;
        }
        const auto one = next_instruction(true_label + 1);
        if (one >= lines.size() || trim(lines[one]) != "MOV R2, R1") {
            continue;
        }
        const auto end = next_instruction(one + 1);
        if (end >= lines.size()) {
            continue;
        }
        const auto end_text = trim(lines[end]);
        if (end_text.back() != ':' ||
            end_text.substr(0, end_text.size() - 1) != end_label) {
            continue;
        }
        const auto store = next_instruction(end + 1);
        if (store >= lines.size()) {
            continue;
        }
        const auto store_text = trim(lines[store]);
        if (store_text.rfind("ST [", 0) != 0) {
            continue;
        }
        const auto comma = store_text.find(',');
        if (comma == std::string_view::npos ||
            trim(store_text.substr(comma + 1)) != "R2") {
            continue;
        }
        const auto address = trim(store_text.substr(
            3, comma - 3));
        if (address.find("R2") != std::string_view::npos) {
            continue;
        }
        bool r2_live = false;
        for (auto after = next_instruction(store + 1); after < lines.size();
             after = next_instruction(after + 1)) {
            const auto candidate = trim(lines[after]);
            if (candidate.back() == ':') {
                r2_live = true;
                break;
            }
            const auto space = candidate.find_first_of(" \t");
            const auto mnemonic =
                space == std::string_view::npos ? candidate
                                                : candidate.substr(0, space);
            if (mnemonic == "RET" || mnemonic == "HLT" ||
                mnemonic == "CALL" || mnemonic == "JMP" ||
                (mnemonic.size() > 1 && mnemonic.front() == 'B')) {
                r2_live = true;
                break;
            }
            if (candidate.find("R2") == std::string_view::npos) {
                continue;
            }
            const auto candidate_comma = candidate.find(',');
            const auto first = trim(candidate.substr(
                mnemonic.size(), candidate_comma == std::string_view::npos
                                      ? std::string_view::npos
                                      : candidate_comma - mnemonic.size()));
            r2_live = first != "R2";
            break;
        }
        if (r2_live) {
            continue;
        }
        replacements[index] = "    ST " + std::string(address) + ", R0";
        replacements[one] = "    ST " + std::string(address) + ", R1";
        dead[store] = true;
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

// A frame store leaves its value in the register that held it, so an immediately
// following reload of the same word is redundant: the frame-per-value emitter
// produces `ST [SP+k], Rx` and then `LD Rx, [SP+k]` (same register) or
// `LD Ry, [SP+k]` (another register, e.g. the folded-store base loaded into R3
// while R2 still holds the call result). The store stays (a later load through
// the frame must still observe it); the same-register reload is dropped and a
// different-register reload becomes `MOV Ry, Rx`, which reads no memory and is
// one byte smaller than a displacement load.
//
// Adjacency is literal in the instruction stream. The emitter writes a label at
// every block start, so a branch target between the store and the reload breaks
// the window and the reload stays; `.Ldbg.` line labels carry no control flow and
// are looked through, as the other kr216 text passes do. A call, a directive, or
// any other instruction between the pair likewise keeps the reload. Only the
// direct `[SP+k]` form is folded: a deep frame is addressed through R7 with two
// different setup spellings, so those pairs are deliberately left alone.
std::string eliminate_kr216_redundant_frame_loads(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++at;
                continue;
            }
            break;
        }
        return at;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto store = trim(lines[index]);
        const auto store_space = store.find_first_of(" \t");
        if (store_space == std::string_view::npos) {
            continue;
        }
        if (store.substr(0, store_space) != "ST") {
            continue;
        }
        const auto store_comma = store.find(',');
        if (store_comma == std::string_view::npos) {
            continue;
        }
        const auto address =
            trim(store.substr(store_space, store_comma - store_space));
        if (address.rfind("[SP+", 0) != 0 || address.empty() ||
            address.back() != ']') {
            continue;
        }
        const auto value = trim(store.substr(store_comma + 1));
        if (value.size() < 2 || value.front() != 'R') {
            continue;
        }
        const auto load = next_instruction(index + 1);
        if (load >= lines.size()) {
            continue;
        }
        const auto load_text = trim(lines[load]);
        const auto load_space = load_text.find_first_of(" \t");
        if (load_space == std::string_view::npos) {
            continue;
        }
        if (load_text.substr(0, load_space) != "LD") {
            continue;
        }
        const auto load_comma = load_text.find(',');
        if (load_comma == std::string_view::npos) {
            continue;
        }
        const auto destination =
            trim(load_text.substr(load_space, load_comma - load_space));
        if (trim(load_text.substr(load_comma + 1)) != address) {
            continue;
        }
        if (destination == value) {
            dead[load] = true;
            continue;
        }
        // Writing R0 or R1 discards the value, so a load into a constant
        // register cannot be forwarded; leave it alone.
        if (destination.size() < 2 || destination.front() != 'R' ||
            destination == "R0" || destination == "R1") {
            continue;
        }
        replacements[load] = "    MOV " + std::string(destination) + ", " +
                             std::string(value);
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

// A direct frame slot can hold the same value in a register across a join. This
// pass tracks, for each direct `[SP+k]`/`[FP+k]` slot, the set of registers known
// to equal the slot's current value, propagates the facts with an intersection
// meet at joins and removes a load whose destination already equals its slot on
// every predecessor. A join load can also be moved onto the single predecessor
// that lacks the fact: the join load is removed and that edge gets an equivalent
// load, so static size does not grow, the other paths lose the load and later
// loads can see the fact. A load is never removed unless every reachable
// predecessor proves it, and a join without an eligible single-successor
// predecessor is left alone.
//
// Only functions whose frame address never escapes the direct operands are
// analysed: PUSH/POP, SP/FP copies and arithmetic, LEA with SP/FP, stores of
// SP/FP, EH regions and data tables refuse the whole region. In such a function
// an indirect store or a call cannot write a frame slot, so slot facts survive;
// a call still forgets the caller-saved R2-R7 and R10. Removed and inserted loads
// touch no flags and no memory, so comparisons, branches, debug homes and call
// results keep their meaning. Adjacent store-load forwarding and register moves
// are handled by the earlier text passes; this pass supplies the cross-block
// half.
std::string forward_kr216_frame_loads_across_blocks(std::string_view assembly) {
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto without_comment = [](std::string_view text) {
        const auto semicolon = text.find(';');
        return semicolon == std::string_view::npos ? text
                                                   : text.substr(0, semicolon);
    };
    const auto text_of = [&](const std::string& line) {
        return trim(without_comment(line));
    };
    const auto mnemonic_of = [](std::string_view text) {
        const auto space = text.find_first_of(" \t");
        return space == std::string_view::npos ? text : text.substr(0, space);
    };
    const auto operands_of = [&](std::string_view text) {
        const auto space = text.find_first_of(" \t");
        return space == std::string_view::npos ? std::string_view{}
                                               : trim(text.substr(space));
    };
    const auto split_operands = [&](std::string_view operands) {
        std::vector<std::string_view> parts;
        while (true) {
            const auto comma = operands.find(',');
            parts.push_back(trim(comma == std::string_view::npos
                                     ? operands
                                     : operands.substr(0, comma)));
            if (comma == std::string_view::npos) {
                break;
            }
            operands = operands.substr(comma + 1);
        }
        return parts;
    };
    const auto parse_register = [&](std::string_view text, int& reg) {
        text = trim(text);
        if (text.size() < 2 || text[0] != 'R') {
            return false;
        }
        unsigned value = 0;
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
            value = value * 10 + static_cast<unsigned>(text[index] - '0');
            if (value > 15) {
                return false;
            }
        }
        reg = static_cast<int>(value);
        return true;
    };
    const auto parse_base = [&](std::string_view text, int& base) {
        text = trim(text);
        if (text == "SP") {
            base = 15;
            return true;
        }
        if (text == "FP") {
            base = 13;
            return true;
        }
        return parse_register(text, base);
    };
    const auto parse_frame_slot = [&](std::string_view operand, int& base,
                                      int& offset) {
        operand = trim(operand);
        if (operand.size() < 4 || operand.front() != '[' ||
            operand.back() != ']') {
            return false;
        }
        const auto inner = trim(operand.substr(1, operand.size() - 2));
        const auto split = inner.find_first_of("+-");
        const auto name =
            split == std::string_view::npos ? inner : trim(inner.substr(0, split));
        int parsed_base = 0;
        if (!parse_base(name, parsed_base) ||
            (parsed_base != 13 && parsed_base != 15)) {
            return false;
        }
        base = parsed_base;
        if (split == std::string_view::npos) {
            offset = 0;
            return true;
        }
        const auto signed_offset = trim(inner.substr(split));
        if (signed_offset.empty() ||
            (signed_offset.front() != '+' && signed_offset.front() != '-')) {
            return false;
        }
        const bool negative = signed_offset.front() == '-';
        const auto digits = trim(signed_offset.substr(1));
        if (digits.empty()) {
            return false;
        }
        std::string buffer(digits);
        char* end = nullptr;
        const long magnitude = std::strtol(buffer.c_str(), &end, 0);
        if (end == nullptr || *end != '\0' || magnitude > 32767) {
            return false;
        }
        offset = static_cast<int>(negative ? -magnitude : magnitude);
        return true;
    };
    const auto format_frame_slot = [](int base, int offset) {
        std::string result = base == 15 ? "[SP" : "[FP";
        result += offset >= 0 ? "+" : "";
        result += std::to_string(offset);
        result += "]";
        return result;
    };
    const auto bracket_base = [&](std::string_view operand, int& base) {
        if (operand.size() < 3 || operand.front() != '[' ||
            operand.back() != ']') {
            return false;
        }
        const auto inner = trim(operand.substr(1, operand.size() - 2));
        const auto split = inner.find_first_of("+-");
        const auto name =
            split == std::string_view::npos ? inner : trim(inner.substr(0, split));
        return parse_base(name, base);
    };
    const auto is_label = [](std::string_view text) {
        return !text.empty() && text.back() == ':';
    };
    const auto is_debug_label = [](std::string_view text) {
        return text.rfind(".Ldbg.", 0) == 0;
    };
    const auto is_directive = [](std::string_view text) {
        return !text.empty() && text.front() == '.' && text.back() != ':';
    };
    const auto is_conditional_branch = [](std::string_view mnemonic) {
        return mnemonic == "BEQ" || mnemonic == "BNE" || mnemonic == "BCS" ||
               mnemonic == "BCC" || mnemonic == "BMI" || mnemonic == "BPL" ||
               mnemonic == "BVS" || mnemonic == "BVC" || mnemonic == "BHI" ||
               mnemonic == "BLS" || mnemonic == "BGE" || mnemonic == "BLT" ||
               mnemonic == "BGT" || mnemonic == "BLE";
    };
    const auto is_unconditional_branch = [](std::string_view mnemonic) {
        return mnemonic == "BRA" || mnemonic == "BAL" || mnemonic == "JMP";
    };
    const auto is_branch = [&](std::string_view mnemonic) {
        return is_conditional_branch(mnemonic) ||
               is_unconditional_branch(mnemonic);
    };
    const auto is_terminator = [&](std::string_view mnemonic) {
        return is_branch(mnemonic) || mnemonic == "RET" || mnemonic == "HALT";
    };
    const auto is_known_mnemonic = [](std::string_view mnemonic) {
        static const std::unordered_set<std::string_view> known = {
            "ADD", "ADDC", "SUB", "SUBB", "AND", "OR", "XOR", "CMP",
            "MUL", "MULH", "MULHU", "DIV", "DIVS", "SHL", "SHR", "SAR",
            "NEG", "NOT", "INC", "DEC", "MOV", "LEA", "LD", "LDBU",
            "LDBS", "ST", "STB", "JMP", "CALL", "RET", "BRK", "SYS",
            "EI", "DI", "HALT", "IRET", "RDCYCLE", "NOP", "ENTER",
            "LEAVE", "PUSH", "POP", "FADD", "FSUB", "FMUL", "FDIV",
            "FMOV", "FCMP", "FNEG", "FABS", "FSQRT", "FRND", "I2F",
            "U2F", "F2I", "F2U", "FLD", "FLDS", "FST", "FSTS", "FPUSH",
            "FPOP", "BEQ", "BNE", "BCS", "BCC", "BMI", "BPL", "BVS",
            "BVC", "BHI", "BLS", "BGE", "BLT", "BGT", "BLE", "BAL",
            "BRA"};
        return known.count(mnemonic) != 0;
    };
    const auto is_write_first_alu = [](std::string_view mnemonic) {
        return mnemonic == "ADD" || mnemonic == "ADDC" || mnemonic == "SUB" ||
               mnemonic == "SUBB" || mnemonic == "AND" || mnemonic == "OR" ||
               mnemonic == "XOR" || mnemonic == "MUL" || mnemonic == "MULH" ||
               mnemonic == "MULHU" || mnemonic == "DIV" ||
               mnemonic == "DIVS" || mnemonic == "SHL" || mnemonic == "SHR" ||
               mnemonic == "SAR" || mnemonic == "NEG" || mnemonic == "NOT" ||
               mnemonic == "INC" || mnemonic == "DEC" ||
               mnemonic == "F2I" || mnemonic == "F2U";
    };
    struct Slot {
        int base = 0;
        int offset = 0;
        bool operator<(const Slot& other) const {
            return base != other.base ? base < other.base
                                      : offset < other.offset;
        }
        bool operator==(const Slot& other) const {
            return base == other.base && offset == other.offset;
        }
    };
    using State = std::map<Slot, std::uint16_t>;
    const std::uint16_t tracked_mask = 0x07FC;  // R2..R10
    const auto register_bit = [](int reg) -> std::uint16_t {
        return static_cast<std::uint16_t>(1u << reg);
    };
    const auto invalidate_register = [&](State& state, int reg) {
        if (reg < 0 || reg > 15) {
            return;
        }
        const auto mask = static_cast<std::uint16_t>(~register_bit(reg));
        for (auto entry = state.begin(); entry != state.end();) {
            entry->second = static_cast<std::uint16_t>(entry->second & mask);
            if (entry->second == 0) {
                entry = state.erase(entry);
            } else {
                ++entry;
            }
        }
    };
    const auto meet_states = [](const State& left, const State& right) {
        State result;
        for (const auto& [slot, mask] : left) {
            const auto found = right.find(slot);
            if (found == right.end()) {
                continue;
            }
            const auto common =
                static_cast<std::uint16_t>(mask & found->second);
            if (common != 0) {
                result.emplace(slot, common);
            }
        }
        return result;
    };

    const auto region_eligible = [&](const std::vector<std::string>& lines) {
        for (const auto& line : lines) {
            const auto text = text_of(line);
            if (text.find(".Linvoke.") != std::string_view::npos) {
                return false;
            }
            if (text.empty() || is_debug_label(text)) {
                continue;
            }
            if (is_label(text)) {
                if (text.find(".pad:") != std::string_view::npos) {
                    return false;
                }
                continue;
            }
            if (is_directive(text)) {
                if (text.rfind(".word", 0) == 0 || text.rfind(".byte", 0) == 0 ||
                    text.rfind(".half", 0) == 0 ||
                    text.rfind(".short", 0) == 0 ||
                    text.rfind(".long", 0) == 0 ||
                    text.rfind(".quad", 0) == 0 ||
                    text.rfind(".ascii", 0) == 0 ||
                    text.rfind(".asciz", 0) == 0 ||
                    text.rfind(".string", 0) == 0 ||
                    text.rfind(".zero", 0) == 0 ||
                    text.rfind(".space", 0) == 0) {
                    return false;
                }
                continue;
            }
            const auto mnemonic = mnemonic_of(text);
            if (!is_known_mnemonic(mnemonic)) {
                return false;
            }
            if (mnemonic == "PUSH" || mnemonic == "POP" || mnemonic == "FPUSH" ||
                mnemonic == "FPOP" || mnemonic == "BRK" || mnemonic == "SYS" ||
                mnemonic == "IRET" || mnemonic == "EI" || mnemonic == "DI" ||
                mnemonic == "RDCYCLE") {
                return false;
            }
            if (mnemonic == "ENTER" || mnemonic == "LEAVE") {
                continue;
            }
            const auto operands_text = operands_of(text);
            if (is_branch(mnemonic)) {
                const auto target = trim(operands_text);
                if (target.empty() ||
                    target.find(',') != std::string_view::npos ||
                    target.front() == '#' || target.front() == '-' ||
                    target.front() == '+') {
                    return false;
                }
                int ignored = 0;
                if (parse_register(target, ignored)) {
                    return false;
                }
                std::string buffer(target);
                char* end = nullptr;
                static_cast<void>(std::strtol(buffer.c_str(), &end, 0));
                if (end != nullptr && *end == '\0') {
                    return false;
                }
            }
            if (operands_text.empty()) {
                continue;
            }
            for (const auto operand : split_operands(operands_text)) {
                if (operand.empty()) {
                    return false;
                }
                if (operand.front() == '[') {
                    if (operand.back() != ']') {
                        return false;
                    }
                    int base = 0;
                    if (bracket_base(operand, base) &&
                        (base == 13 || base == 15)) {
                        const bool direct_memory =
                            mnemonic == "LD" || mnemonic == "LDBU" ||
                            mnemonic == "LDBS" || mnemonic == "ST" ||
                            mnemonic == "STB" || mnemonic == "FLD" ||
                            mnemonic == "FLDS" || mnemonic == "FST" ||
                            mnemonic == "FSTS";
                        if (!direct_memory) {
                            return false;
                        }
                        int base_value = 0;
                        int offset = 0;
                        if (!parse_frame_slot(operand, base_value, offset)) {
                            return false;
                        }
                    }
                } else if (operand == "SP" || operand == "FP" ||
                           operand == "R13" || operand == "R15") {
                    return false;
                }
            }
        }
        return true;
    };

    const auto collect_slots = [&](const std::vector<std::string>& lines) {
        std::vector<Slot> slots;
        for (const auto& line : lines) {
            const auto text = text_of(line);
            if (text.empty() || is_debug_label(text) || is_label(text) ||
                is_directive(text)) {
                continue;
            }
            const auto mnemonic = mnemonic_of(text);
            if (mnemonic == "ENTER" || mnemonic == "LEAVE") {
                continue;
            }
            for (const auto operand : split_operands(operands_of(text))) {
                int base = 0;
                int offset = 0;
                if (parse_frame_slot(operand, base, offset)) {
                    slots.push_back(Slot{base, offset});
                }
            }
        }
        std::sort(slots.begin(), slots.end());
        slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
        return slots;
    };

    const auto parse_direct_frame_load = [&](std::string_view text, int& dest,
                                             Slot& slot) {
        if (mnemonic_of(text) != "LD") {
            return false;
        }
        const auto operands = split_operands(operands_of(text));
        if (operands.size() < 2 || !parse_register(operands[0], dest) ||
            dest < 2 || dest > 10) {
            return false;
        }
        int base = 0;
        int offset = 0;
        if (!parse_frame_slot(operands[1], base, offset)) {
            return false;
        }
        slot = Slot{base, offset};
        return true;
    };

    // Apply one instruction's effect to the register/slot facts. A redundant
    // direct frame load is recorded through `dead` and leaves the state alone;
    // every other instruction either updates a register or a direct slot, or
    // clears the facts when its effect is unknown.
    const auto apply_transfer = [&](std::string_view text, State& state,
                                    std::vector<bool>* dead,
                                    std::size_t line_index) {
        const auto mnemonic = mnemonic_of(text);
        const auto operands_text = operands_of(text);
        const auto operands = operands_text.empty()
                                  ? std::vector<std::string_view>{}
                                  : split_operands(operands_text);
        if (mnemonic == "ENTER" || mnemonic == "LEAVE" || mnemonic == "PUSH" ||
            mnemonic == "POP") {
            state.clear();
            return;
        }
        if (mnemonic == "CALL") {
            for (int reg = 2; reg <= 7; ++reg) {
                invalidate_register(state, reg);
            }
            invalidate_register(state, 10);
            return;
        }
        if (mnemonic == "CMP" || mnemonic == "RET" || mnemonic == "HALT" ||
            mnemonic == "NOP" || is_branch(mnemonic)) {
            return;
        }
        if (mnemonic == "LD" || mnemonic == "LDBU" || mnemonic == "LDBS") {
            int dest = -1;
            if (operands.empty() || !parse_register(operands[0], dest)) {
                state.clear();
                return;
            }
            if (dest == 0 || dest == 1) {
                return;
            }
            if (dest < 2 || dest > 10) {
                state.clear();
                return;
            }
            if (mnemonic == "LD" && operands.size() > 1) {
                int base = 0;
                int offset = 0;
                if (parse_frame_slot(operands[1], base, offset)) {
                    const Slot slot{base, offset};
                    const auto found = state.find(slot);
                    if (found != state.end() &&
                        (found->second & register_bit(dest))) {
                        if (dead != nullptr) {
                            (*dead)[line_index] = true;
                        }
                        return;
                    }
                    invalidate_register(state, dest);
                    auto entry = state.find(slot);
                    if (entry == state.end()) {
                        state.emplace(slot, register_bit(dest));
                    } else {
                        entry->second = static_cast<std::uint16_t>(
                            entry->second | register_bit(dest));
                    }
                    return;
                }
            }
            invalidate_register(state, dest);
            return;
        }
        if (mnemonic == "ST" || mnemonic == "STB") {
            std::string_view slot_operand;
            std::string_view source_operand;
            if (!operands.empty() && operands[0].front() == '[') {
                slot_operand = operands[0];
                if (operands.size() > 1) {
                    source_operand = operands[1];
                }
            } else if (operands.size() > 1 &&
                       operands[1].front() == '[') {
                slot_operand = operands[1];
                source_operand = operands[0];
            }
            int base = 0;
            int offset = 0;
            if (!slot_operand.empty() &&
                parse_frame_slot(slot_operand, base, offset)) {
                const Slot slot{base, offset};
                if (mnemonic == "STB") {
                    state.erase(slot);
                    return;
                }
                int source = -1;
                if (parse_register(source_operand, source) && source >= 2 &&
                    source <= 10) {
                    std::uint16_t same = register_bit(source);
                    for (const auto& fact : state) {
                        if (fact.second & register_bit(source)) {
                            same = static_cast<std::uint16_t>(same |
                                                              fact.second);
                        }
                    }
                    state[slot] = same;
                } else {
                    state.erase(slot);
                }
            }
            return;
        }
        if (mnemonic == "MOV") {
            int dest = -1;
            int source = -1;
            if (operands.size() < 2 || !parse_register(operands[0], dest)) {
                state.clear();
                return;
            }
            if (dest == 0 || dest == 1) {
                return;
            }
            if (dest < 2 || dest > 10) {
                state.clear();
                return;
            }
            if (!parse_register(operands[1], source)) {
                invalidate_register(state, dest);
                return;
            }
            if (source == dest) {
                return;
            }
            if (source >= 2 && source <= 10) {
                bool tracked = false;
                for (const auto& fact : state) {
                    if (fact.second & register_bit(source)) {
                        tracked = true;
                        break;
                    }
                }
                invalidate_register(state, dest);
                if (tracked) {
                    for (auto& fact : state) {
                        if (fact.second & register_bit(source)) {
                            fact.second = static_cast<std::uint16_t>(
                                fact.second | register_bit(dest));
                        }
                    }
                }
            } else {
                invalidate_register(state, dest);
            }
            return;
        }
        if (mnemonic == "FST" || mnemonic == "FSTS") {
            for (const auto operand : operands) {
                int base = 0;
                int offset = 0;
                if (parse_frame_slot(operand, base, offset)) {
                    state.erase(Slot{base, offset});
                }
            }
            return;
        }
        if (mnemonic == "FLD" || mnemonic == "FLDS" || mnemonic == "I2F" ||
            mnemonic == "U2F" || mnemonic == "FADD" || mnemonic == "FSUB" ||
            mnemonic == "FMUL" || mnemonic == "FDIV" || mnemonic == "FMOV" ||
            mnemonic == "FCMP" || mnemonic == "FNEG" || mnemonic == "FABS" ||
            mnemonic == "FSQRT" || mnemonic == "FRND") {
            return;
        }
        if (mnemonic == "LEA" || is_write_first_alu(mnemonic)) {
            int dest = -1;
            if (!operands.empty() && parse_register(operands[0], dest)) {
                if (dest == 0 || dest == 1) {
                    return;
                }
                if (dest >= 2 && dest <= 10) {
                    invalidate_register(state, dest);
                    return;
                }
            }
            state.clear();
            return;
        }
        state.clear();
    };

    struct Block {
        std::size_t start = 0;
        std::size_t end = 0;
        std::vector<std::size_t> instructions;
        std::vector<std::size_t> successors;
        std::vector<std::size_t> predecessors;
        std::vector<std::string> labels;
        int terminator = 0;  // 0 none, 1 ret, 2 halt, 3 unconditional, 4 conditional
        std::string target;
    };

    const auto build_blocks = [&](const std::vector<std::string>& lines,
                                  std::vector<Block>& blocks,
                                  std::unordered_map<std::string, std::size_t>&
                                      label_blocks) {
        blocks.clear();
        label_blocks.clear();
        std::size_t current = 0;
        const auto begin_block = [&](std::size_t at) {
            if (!blocks.empty()) {
                blocks[current].end = at;
            }
            blocks.push_back(Block{});
            current = blocks.size() - 1;
            blocks[current].start = at;
        };
        begin_block(0);
        const auto last_is_terminator = [&]() {
            if (blocks[current].instructions.empty()) {
                return false;
            }
            const auto text = text_of(
                lines[blocks[current].instructions.back()]);
            return is_terminator(mnemonic_of(text));
        };
        for (std::size_t index = 0; index < lines.size(); ++index) {
            const auto text = text_of(lines[index]);
            if (text.empty()) {
                if (last_is_terminator()) {
                    begin_block(index);
                }
                continue;
            }
            if (is_label(text)) {
                if (is_debug_label(text)) {
                    if (last_is_terminator()) {
                        begin_block(index);
                    }
                    continue;
                }
                if (!blocks[current].instructions.empty()) {
                    begin_block(index);
                }
                const auto name = std::string(
                    trim(std::string_view(text).substr(0, text.size() - 1)));
                blocks[current].labels.push_back(name);
                if (!label_blocks.emplace(name, current).second) {
                    return false;
                }
                continue;
            }
            if (is_directive(text)) {
                if (last_is_terminator()) {
                    begin_block(index);
                }
                continue;
            }
            if (last_is_terminator()) {
                begin_block(index);
            }
            blocks[current].instructions.push_back(index);
        }
        if (!blocks.empty()) {
            blocks[current].end = lines.size();
        }
        return true;
    };

    const auto process_region =
        [&](const std::vector<std::string>& original) {
            std::vector<std::string> current = original;
            for (int round = 0; round < 8; ++round) {
                if (!region_eligible(current)) {
                    return round == 0 ? original : current;
                }
                std::vector<Block> blocks;
                std::unordered_map<std::string, std::size_t> label_blocks;
                if (!build_blocks(current, blocks, label_blocks) ||
                    blocks.empty() || blocks[0].instructions.empty()) {
                    return round == 0 ? original : current;
                }
                bool valid = true;
                for (std::size_t index = 0; index < blocks.size(); ++index) {
                    auto& block = blocks[index];
                    if (block.instructions.empty()) {
                        continue;
                    }
                    const auto last_text =
                        text_of(current[block.instructions.back()]);
                    const auto mnemonic = mnemonic_of(last_text);
                    if (mnemonic == "RET") {
                        block.terminator = 1;
                    } else if (mnemonic == "HALT") {
                        block.terminator = 2;
                    } else if (is_unconditional_branch(mnemonic)) {
                        block.terminator = 3;
                        block.target = std::string(trim(operands_of(last_text)));
                    } else if (is_conditional_branch(mnemonic)) {
                        block.terminator = 4;
                        block.target = std::string(trim(operands_of(last_text)));
                    }
                    const auto target_block = [&](const std::string& name,
                                                  std::size_t& out) {
                        const auto found = label_blocks.find(name);
                        if (found == label_blocks.end() ||
                            found->second >= blocks.size() ||
                            blocks[found->second].instructions.empty()) {
                            return false;
                        }
                        out = found->second;
                        return true;
                    };
                    if (block.terminator == 3 || block.terminator == 4) {
                        std::size_t target = 0;
                        if (!target_block(block.target, target)) {
                            valid = false;
                            break;
                        }
                        block.successors.push_back(target);
                        if (block.terminator == 4) {
                            if (index + 1 >= blocks.size() ||
                                blocks[index + 1].instructions.empty()) {
                                valid = false;
                                break;
                            }
                            block.successors.push_back(index + 1);
                        }
                    } else if (block.terminator == 0) {
                        if (index + 1 >= blocks.size() ||
                            blocks[index + 1].instructions.empty()) {
                            valid = false;
                            break;
                        }
                        block.successors.push_back(index + 1);
                    }
                    std::sort(block.successors.begin(), block.successors.end());
                    block.successors.erase(
                        std::unique(block.successors.begin(),
                                    block.successors.end()),
                        block.successors.end());
                }
                if (!valid) {
                    return round == 0 ? original : current;
                }
                for (const auto& block : blocks) {
                    if (std::find(block.successors.begin(),
                                  block.successors.end(), 0u) !=
                        block.successors.end()) {
                        // A loop back to the entry block would carry register
                        // facts into the fixed empty entry state; leave it alone.
                        return round == 0 ? original : current;
                    }
                }
                for (std::size_t index = 0; index < blocks.size(); ++index) {
                    for (const auto successor : blocks[index].successors) {
                        blocks[successor].predecessors.push_back(index);
                    }
                }
                std::vector<bool> reachable(blocks.size(), false);
                std::vector<std::size_t> work{0};
                reachable[0] = true;
                for (std::size_t at = 0; at < work.size(); ++at) {
                    for (const auto successor : blocks[work[at]].successors) {
                        if (!reachable[successor]) {
                            reachable[successor] = true;
                            work.push_back(successor);
                        }
                    }
                }
                std::vector<std::vector<std::size_t>> live_preds(blocks.size());
                for (std::size_t index = 0; index < blocks.size(); ++index) {
                    for (const auto predecessor : blocks[index].predecessors) {
                        if (reachable[predecessor]) {
                            live_preds[index].push_back(predecessor);
                        }
                    }
                    if (reachable[index] && index != 0 &&
                        live_preds[index].empty()) {
                        valid = false;
                    }
                }
                if (!valid) {
                    return round == 0 ? original : current;
                }
                const auto slots = collect_slots(current);
                if (slots.empty()) {
                    return current;
                }
                State top;
                for (const auto& slot : slots) {
                    top[slot] = tracked_mask;
                }
                std::vector<State> entries(blocks.size(), top);
                std::vector<State> exits(blocks.size(), top);
                entries[0] = State{};
                bool converged = false;
                for (int iteration = 0; iteration < 128; ++iteration) {
                    bool changed = false;
                    for (std::size_t index = 0; index < blocks.size();
                         ++index) {
                        if (!reachable[index]) {
                            continue;
                        }
                        State entry;
                        if (index == 0) {
                            entry = State{};
                        } else {
                            bool first = true;
                            for (const auto predecessor :
                                 live_preds[index]) {
                                if (first) {
                                    entry = exits[predecessor];
                                    first = false;
                                } else {
                                    entry = meet_states(entry,
                                                        exits[predecessor]);
                                }
                            }
                            if (first) {
                                valid = false;
                                break;
                            }
                        }
                        State exit = entry;
                        for (const auto line_index :
                             blocks[index].instructions) {
                            apply_transfer(
                                text_of(current[line_index]), exit, nullptr,
                                line_index);
                        }
                        if (entry != entries[index] || exit != exits[index]) {
                            entries[index] = entry;
                            exits[index] = exit;
                            changed = true;
                        }
                    }
                    if (!valid) {
                        break;
                    }
                    if (!changed) {
                        converged = true;
                        break;
                    }
                }
                if (!valid || !converged) {
                    return round == 0 ? original : current;
                }
                for (std::size_t index = 0; index < blocks.size(); ++index) {
                    if (reachable[index] &&
                        (entries[index] == top || exits[index] == top)) {
                        return round == 0 ? original : current;
                    }
                }
                std::vector<bool> dead(current.size(), false);
                std::vector<std::vector<std::string>> insertions(
                    current.size() + 1);
                std::unordered_set<std::uint64_t> scheduled;
                bool changed = false;
                for (std::size_t index = 0; index < blocks.size(); ++index) {
                    if (!reachable[index]) {
                        continue;
                    }
                    State state = entries[index];
                    for (const auto line_index :
                         blocks[index].instructions) {
                        const auto text = text_of(current[line_index]);
                        int dest = -1;
                        Slot slot{};
                        if (parse_direct_frame_load(text, dest, slot)) {
                            const auto found = state.find(slot);
                            const bool has =
                                found != state.end() &&
                                (found->second & register_bit(dest));
                            if (!has && live_preds[index].size() >= 2) {
                                std::vector<std::size_t> missing;
                                for (const auto predecessor :
                                     live_preds[index]) {
                                    const auto exit =
                                        exits[predecessor].find(slot);
                                    const bool predecessor_has =
                                        exit != exits[predecessor].end() &&
                                        (exit->second &
                                         register_bit(dest));
                                    if (!predecessor_has) {
                                        missing.push_back(predecessor);
                                    }
                                }
                                if (missing.size() == 1) {
                                    const auto predecessor = missing[0];
                                    bool eligible = false;
                                    std::size_t insert_at = current.size();
                                    if (blocks[predecessor].terminator == 3) {
                                        insert_at = blocks[predecessor]
                                                        .instructions.back();
                                        eligible = true;
                                    } else if (blocks[predecessor].terminator ==
                                               0) {
                                        insert_at = blocks[predecessor].end;
                                        eligible = true;
                                    }
                                    if (eligible &&
                                        blocks[predecessor].successors.size() ==
                                            1 &&
                                        blocks[predecessor].successors[0] ==
                                            index) {
                                        const auto key =
                                            (static_cast<std::uint64_t>(
                                                 predecessor)
                                             << 48) |
                                            (static_cast<std::uint64_t>(
                                                 slot.base & 0xFF)
                                             << 40) |
                                            (static_cast<std::uint64_t>(
                                                 slot.offset & 0xFFFF)
                                             << 16) |
                                            static_cast<std::uint64_t>(dest);
                                        if (scheduled.insert(key).second) {
                                            insertions[insert_at].push_back(
                                                "    LD R" +
                                                std::to_string(dest) + ", " +
                                                format_frame_slot(slot.base,
                                                                  slot.offset));
                                        }
                                        dead[line_index] = true;
                                        changed = true;
                                        invalidate_register(state, dest);
                                        auto& mask = state[slot];
                                        mask = static_cast<std::uint16_t>(
                                            mask | register_bit(dest));
                                        continue;
                                    }
                                }
                            }
                        }
                        const bool was_dead = dead[line_index];
                        apply_transfer(text, state, &dead, line_index);
                        if (dead[line_index] && !was_dead) {
                            changed = true;
                        }
                    }
                }
                if (!changed) {
                    break;
                }
                std::vector<std::string> next;
                next.reserve(current.size() + 1);
                for (std::size_t index = 0; index <= current.size();
                     ++index) {
                    if (index < insertions.size()) {
                        for (const auto& inserted : insertions[index]) {
                            next.push_back(inserted);
                        }
                    }
                    if (index < current.size() && !dead[index]) {
                        next.push_back(current[index]);
                    }
                }
                current = std::move(next);
            }
            return current;
        };

    std::istringstream input{std::string(assembly)};
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto is_text_section = [&](const std::string& value) {
        const auto text = text_of(value);
        return text.rfind(".section ", 0) == 0 &&
               text.find(".text", 0) != std::string_view::npos;
    };
    std::string result;
    std::size_t index = 0;
    while (index < lines.size()) {
        if (!is_text_section(lines[index])) {
            result += lines[index];
            result += '\n';
            ++index;
            continue;
        }
        std::size_t end = index + 1;
        while (end < lines.size()) {
            const auto text = text_of(lines[end]);
            if (text.rfind(".section ", 0) == 0) {
                break;
            }
            ++end;
        }
        std::vector<std::string> region(lines.begin() + index,
                                        lines.begin() + end);
        const auto processed = process_region(region);
        for (const auto& item : processed) {
            result += item;
            result += '\n';
        }
        index = end;
    }
    return result;
}

// Folds a register-indirect SP/FP frame address back into a direct frame operand.
//
// A local's address is materialised in a scratch register and then consumed by
// memory accesses: `MOV Rd, SP; ADD Rd, #off; LD R2, [Rd]` (or the 16-bit
// displacement form `MOV Rd, SP; LD Rs, #off; ADD Rd, Rs`, or a single `LEA`).
// The direct operand `[SP+off]` is smaller and is the spelling the debugger's
// frame-variable resolver recognises, so the fold both removes instructions and
// makes the slot labelable. Only a setup whose readers are all memory accesses
// through the register is folded; a setup the access form cannot spell -- a
// load/store has only a signed-byte displacement, and a float access has no
// 16-bit form -- is collapsed to one LEA, which carries the same address with no
// change to the access.
//
// The setup lines are deleted only when every register they write and the flags
// they set are dead afterwards; the accesses are respelled only in that case,
// because a direct operand is a byte larger than the compact `[Rd]` form, so
// rewriting with the setup kept would grow the code. Flags are not live across
// an instruction expansion or a basic-block boundary in this backend (every flag
// consumer is emitted immediately after the instruction that sets its flags), so
// a setup's ADD/SUB is dead once no conditional branch or carry consumer
// precedes the next flag writer.
std::string fold_frame_addresses(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [&](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++at;
                continue;
            }
            break;
        }
        return at;
    };
    const auto is_label = [&](std::string_view text) {
        return !text.empty() && text.back() == ':';
    };
    // A directive line starts a section or emits data, so the instruction
    // sequence it follows has ended.
    const auto ends_code = [&](std::string_view text) {
        return !text.empty() && text.front() == '.' && text.back() != ':';
    };
    const auto mnemonic_of = [&](std::string_view text) {
        const auto space = text.find_first_of(" \t");
        return space == std::string_view::npos ? text : text.substr(0, space);
    };
    const auto operands_of = [&](std::string_view text) {
        const auto space = text.find_first_of(" \t");
        return space == std::string_view::npos ? std::string_view{}
                                               : trim(text.substr(space));
    };
    const auto split_operands = [&](std::string_view operands, std::string_view& first,
                                   std::string_view& second) {
        const auto comma = operands.find(',');
        if (comma == std::string_view::npos) {
            return false;
        }
        first = trim(operands.substr(0, comma));
        second = trim(operands.substr(comma + 1));
        return true;
    };
    const auto parse_register = [&](std::string_view text, unsigned& reg) {
        text = trim(text);
        if (text.size() < 2 || text[0] != 'R') {
            return false;
        }
        unsigned value = 0;
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
            value = value * 10 + static_cast<unsigned>(text[index] - '0');
            if (value > 15) {
                return false;
            }
        }
        reg = value;
        return true;
    };
    const auto is_scratch_register = [&](unsigned reg) {
        return reg >= 2 && reg <= 10;
    };
    const auto parse_immediate = [&](std::string_view text, long& value) {
        text = trim(text);
        if (text.empty() || text.front() != '#') {
            return false;
        }
        std::string digits(text.substr(1));
        char* stop = nullptr;
        value = std::strtol(digits.c_str(), &stop, 0);
        return stop != nullptr && *stop == '\0';
    };
    // A base register as the assembler spells it: SP/FP name the stack and frame
    // pointers, which the emitter writes as `SP`/`FP` rather than R15/R13.
    const auto parse_base = [&](std::string_view text, unsigned& base) {
        text = trim(text);
        if (text == "SP") {
            base = 15;
            return true;
        }
        if (text == "FP") {
            base = 13;
            return true;
        }
        return parse_register(text, base);
    };
    // `[Rn]`, `[Rn+3]` or `[Rn-3]`. An auto-increment/decrement form or any
    // other base shape is refused rather than reinterpreted.
    const auto parse_address = [&](std::string_view text, unsigned& base, long& extra) {
        text = trim(text);
        if (text.size() < 4 || text.front() != '[' || text.back() != ']') {
            return false;
        }
        const auto inner = trim(text.substr(1, text.size() - 2));
        const auto split = inner.find_first_of("+-");
        if (split == std::string_view::npos) {
            if (!parse_base(inner, base)) {
                return false;
            }
            extra = 0;
            return true;
        }
        if (!parse_base(inner.substr(0, split), base)) {
            return false;
        }
        const auto offset = trim(inner.substr(split));
        if (offset.empty() || (offset.front() != '+' && offset.front() != '-')) {
            return false;
        }
        std::string digits(offset.substr(1));
        char* stop = nullptr;
        const long magnitude = std::strtol(digits.c_str(), &stop, 0);
        if (stop == nullptr || *stop != '\0') {
            return false;
        }
        extra = offset.front() == '-' ? -magnitude : magnitude;
        return true;
    };
    const auto mentions_register = [&](std::string_view text, unsigned reg) {
        std::string needle = "R";
        needle += std::to_string(reg);
        for (auto at = text.find(needle); at != std::string_view::npos;
             at = text.find(needle, at + needle.size())) {
            const auto before = at == 0 ? ' ' : text[at - 1];
            const auto after = at + needle.size();
            const bool before_ok = !((before >= '0' && before <= '9') || before == 'R');
            const bool after_ok =
                after >= text.size() ||
                !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                return true;
            }
        }
        return false;
    };
    struct RegisterEffect {
        bool read = false;
        bool write = false;
    };
    // How one instruction touches `reg`: a plain destination (MOV/LD/LEA/POP and
    // friends) writes only; every other mention reads, and a read-modify-write
    // form such as ADD does both.
    const auto register_effect = [&](std::string_view text, unsigned reg) {
        RegisterEffect effect;
        if (!mentions_register(text, reg)) {
            return effect;
        }
        const auto mnemonic = mnemonic_of(text);
        std::string_view first;
        std::string_view second;
        if (!split_operands(operands_of(text), first, second)) {
            first = trim(operands_of(text));
        }
        unsigned written = 0;
        if (parse_register(first, written) && written == reg) {
            const bool destination_only =
                mnemonic == "MOV" || mnemonic == "LD" || mnemonic == "LDBU" ||
                mnemonic == "LDBS" || mnemonic == "LEA" || mnemonic == "POP" ||
                mnemonic == "RDCYCLE";
            effect.write = true;
            effect.read = !destination_only || mentions_register(second, reg);
            return effect;
        }
        effect.read = true;
        return effect;
    };
    const auto conditional_branch = [&](std::string_view mnemonic) {
        static constexpr std::string_view kBranches[] = {
            "BEQ", "BNE", "BCS", "BCC", "BMI", "BPL",
            "BVS", "BVC", "BHI", "BLS", "BGE", "BLT",
            "BGT", "BLE"};
        return std::find(std::begin(kBranches), std::end(kBranches), mnemonic) !=
               std::end(kBranches);
    };
    const auto writes_flags = [&](std::string_view mnemonic) {
        static constexpr std::string_view kWriters[] = {
            "ADD", "ADDC", "SUB", "SUBB", "CMP",  "INC", "DEC",
            "NEG", "AND",  "OR",  "XOR",  "NOT",  "MUL", "MULH",
            "DIV", "DIVS", "SHL", "SHR",  "SAR",  "SXTB"};
        return std::find(std::begin(kWriters), std::end(kWriters), mnemonic) !=
               std::end(kWriters);
    };
    const auto leaves_code = [&](std::string_view mnemonic) {
        return mnemonic == "RET" || mnemonic == "HLT" || mnemonic == "CALL" ||
               mnemonic == "JMP" || mnemonic == "BRA" || mnemonic == "BAL" ||
               mnemonic == "SYS" || mnemonic == "BRK" || mnemonic == "IRET";
    };
    const auto changes_stack = [&](std::string_view mnemonic) {
        return mnemonic == "PUSH" || mnemonic == "POP" ||
               mnemonic == "FPUSH" || mnemonic == "FPOP" ||
               mnemonic == "ENTER" || mnemonic == "LEAVE";
    };
    // The frame pointer and stack pointer are usually spelled SP/FP rather than
    // R15/R13, so a register token scan misses them; this names the
    // instructions that write the base between a setup and its access.
    const auto writes_named_pointer = [&](std::string_view text,
                                          std::string_view name) {
        if (changes_stack(mnemonic_of(text))) {
            return true;
        }
        std::string_view first;
        std::string_view second;
        if (!split_operands(operands_of(text), first, second) || first != name) {
            return false;
        }
        static constexpr std::string_view kWriters[] = {
            "MOV", "ADD", "SUB", "ADDC", "SUBB", "LEA",  "INC",
            "DEC", "POP", "AND", "OR",   "XOR",  "NOT",  "NEG",
            "SHL", "SHR", "SAR"};
        return std::find(std::begin(kWriters), std::end(kWriters),
                         mnemonic_of(text)) != std::end(kWriters);
    };
    // A `LD Rs, #imm16` carries the byte the 16-bit immediate field holds; an
    // SP displacement wraps modulo 65536 like the ADD that consumes it, while an
    // FP displacement is read as a signed 16-bit offset.
    const auto normalize_displacement = [&](bool fp_base, long value) {
        const auto field = static_cast<std::uint16_t>(value & 0xFFFF);
        return fp_base ? static_cast<long>(static_cast<std::int16_t>(field))
                       : static_cast<long>(field);
    };
    // The register is dead after `from` when its next touch is a plain
    // destination. A branch before that touch leaves the value readable on a
    // path a linear scan cannot follow, so the scan refuses instead of guessing.
    // A call ends a caller-saved value's life (R2-R7 and R10); a callee reads an
    // argument register only when the caller wrote it first, which the scan would
    // have seen. The callee-saved R8/R9 keep the value, so the scan continues.
    const auto register_dead_after = [&](std::size_t from, unsigned reg) {
        for (std::size_t at = next_instruction(from + 1); at < lines.size();
             at = next_instruction(at + 1)) {
            const auto text = trim(lines[at]);
            if (is_label(text)) {
                continue;
            }
            if (ends_code(text)) {
                return true;
            }
            const auto mnemonic = mnemonic_of(text);
            if (mnemonic == "RET" || mnemonic == "HLT") {
                return true;
            }
            if (mnemonic == "CALL") {
                if (reg <= 7 || reg == 10) {
                    return true;
                }
                continue;
            }
            if (leaves_code(mnemonic) || conditional_branch(mnemonic)) {
                return false;
            }
            const auto effect = register_effect(text, reg);
            if (effect.read) {
                return false;
            }
            if (effect.write) {
                return true;
            }
        }
        return true;
    };
    // The flags written by the setup are dead when no flag consumer runs before
    // the next flag writer. Control flow ends the scan as dead: the backend emits
    // a flag consumer before any instruction that rewrites the flags (a wide
    // add/sub can keep a flag-preserving LEA or store between them), so flags
    // never cross a block boundary.
    const auto flags_dead_after = [&](std::size_t from) {
        for (std::size_t at = next_instruction(from + 1); at < lines.size();
             at = next_instruction(at + 1)) {
            const auto text = trim(lines[at]);
            if (is_label(text)) {
                continue;
            }
            if (ends_code(text)) {
                return true;
            }
            const auto mnemonic = mnemonic_of(text);
            if (conditional_branch(mnemonic) || mnemonic == "ADDC" ||
                mnemonic == "SUBB" ||
                (mnemonic.size() > 3 && mnemonic.substr(0, 3) == "SET")) {
                return false;
            }
            if (leaves_code(mnemonic) || changes_stack(mnemonic)) {
                return true;
            }
            if (writes_flags(mnemonic)) {
                return true;
            }
        }
        return true;
    };
    // The displacement forms the fold can emit.
    const auto fits_direct = [&](bool fp_base, long displacement) {
        return fp_base ? displacement >= -128 && displacement <= 127
                       : displacement >= 0 && displacement <= 127;
    };
    const auto frame_address = [&](bool fp_base, long displacement) {
        std::string text = fp_base ? "[FP" : "[SP";
        if (displacement > 0) {
            text += "+" + std::to_string(displacement);
        } else if (displacement < 0) {
            text += "-" + std::to_string(-displacement);
        } else {
            // Keep the displacement spelling: `[SP]` is the two-byte indirect
            // form, which the debugger cannot resolve to a frame slot.
            text += "+0";
        }
        text += "]";
        return text;
    };
    struct FrameSetup {
        unsigned reg = 0;
        bool fp_base = false;
        long delta = 0;
        std::vector<std::size_t> lines;
        bool writes_flags = false;
        std::optional<unsigned> scratch;
    };
    // Recognises a setup that computes SP/FP plus a constant into a scratch
    // register. The constant must stay a frame displacement for the base: a
    // non-negative offset from SP (ENTER subtracts the frame once) or a signed
    // 16-bit offset from FP.
    const auto recognise_setup = [&](std::size_t index) -> std::optional<FrameSetup> {
        const auto text = trim(lines[index]);
        const auto mnemonic = mnemonic_of(text);
        std::string_view first;
        std::string_view second;
        if (!split_operands(operands_of(text), first, second)) {
            return std::nullopt;
        }
        FrameSetup setup;
        unsigned reg = 0;
        if (mnemonic == "MOV" && parse_register(first, reg) &&
            (second == "SP" || second == "FP")) {
            setup.reg = reg;
            setup.fp_base = second == "FP";
            setup.lines.push_back(index);
            // The 16-bit displacement form: `MOV Rd, BASE; LD Rs, #imm; ADD Rd, Rs`.
            const auto load_line = next_instruction(index + 1);
            if (load_line < lines.size()) {
                const auto load_text = trim(lines[load_line]);
                std::string_view load_first;
                std::string_view load_second;
                long immediate = 0;
                unsigned scratch = 0;
                if (mnemonic_of(load_text) == "LD" &&
                    split_operands(operands_of(load_text), load_first, load_second) &&
                    parse_register(load_first, scratch) &&
                    parse_immediate(load_second, immediate)) {
                    const auto add_line = next_instruction(load_line + 1);
                    if (add_line < lines.size()) {
                        const auto add_text = trim(lines[add_line]);
                        std::string_view add_first;
                        std::string_view add_second;
                        unsigned add_destination = 0;
                        unsigned add_source = 0;
                        if (mnemonic_of(add_text) == "ADD" &&
                            split_operands(operands_of(add_text), add_first,
                                           add_second) &&
                            parse_register(add_first, add_destination) &&
                            parse_register(add_second, add_source) &&
                            add_destination == reg && add_source == scratch &&
                            is_scratch_register(scratch)) {
                            setup.delta =
                                normalize_displacement(setup.fp_base, immediate);
                            setup.scratch = scratch;
                            setup.lines = {index, load_line, add_line};
                            setup.writes_flags = true;
                        }
                    }
                }
            }
        } else if (mnemonic == "LEA" && parse_register(first, reg)) {
            unsigned base = 0;
            long extra = 0;
            if (!parse_address(second, base, extra)) {
                return std::nullopt;
            }
            if (base != 15 && base != 13) {
                return std::nullopt;
            }
            setup.reg = reg;
            setup.fp_base = base == 13;
            setup.delta = extra;
            setup.lines.push_back(index);
        } else if (mnemonic == "LD" && parse_register(first, reg)) {
            // The store-side form: `LD Rs, #imm; ADD Rs, SP`.
            long immediate = 0;
            if (!parse_immediate(second, immediate)) {
                return std::nullopt;
            }
            const auto add_line = next_instruction(index + 1);
            if (add_line >= lines.size()) {
                return std::nullopt;
            }
            const auto add_text = trim(lines[add_line]);
            std::string_view add_first;
            std::string_view add_second;
            unsigned add_destination = 0;
            if (mnemonic_of(add_text) != "ADD" ||
                !split_operands(operands_of(add_text), add_first, add_second) ||
                !parse_register(add_first, add_destination) ||
                add_destination != reg || add_second != "SP") {
                return std::nullopt;
            }
            setup.reg = reg;
            setup.delta = normalize_displacement(setup.fp_base, immediate);
            setup.lines = {index, add_line};
            setup.writes_flags = true;
        } else {
            return std::nullopt;
        }
        // A run of constant ADD/SUB extends the displacement; the emitter uses
        // one for a wide value, and an element address chains onto an LEA.
        std::size_t cursor = setup.lines.back();
        while (true) {
            const auto next = next_instruction(cursor + 1);
            if (next >= lines.size()) {
                break;
            }
            const auto next_text = trim(lines[next]);
            const auto next_mnemonic = mnemonic_of(next_text);
            if (next_mnemonic != "ADD" && next_mnemonic != "SUB") {
                break;
            }
            std::string_view next_first;
            std::string_view next_second;
            unsigned destination = 0;
            long immediate = 0;
            if (!split_operands(operands_of(next_text), next_first, next_second) ||
                !parse_register(next_first, destination) ||
                destination != setup.reg ||
                !parse_immediate(next_second, immediate)) {
                break;
            }
            setup.delta += next_mnemonic == "SUB" ? -immediate : immediate;
            setup.lines.push_back(next);
            setup.writes_flags = true;
            cursor = next;
        }
        if (!is_scratch_register(setup.reg)) {
            return std::nullopt;
        }
        if (setup.fp_base) {
            if (setup.delta < -32768 || setup.delta > 32767) {
                return std::nullopt;
            }
        } else if (setup.delta < 0 || setup.delta > 0xFFFE) {
            return std::nullopt;
        }
        return setup;
    };
    struct FrameAccess {
        std::size_t line = 0;
        std::string mnemonic;
        std::string data;
        long extra = 0;
        bool floating = false;
        bool load = false;
    };
    // Parses a memory access whose address is exactly `[reg]`, `[reg+k]` or
    // `[reg-k]`. Anything else is not the single reader this fold understands.
    const auto parse_access = [&](std::string_view text,
                                 unsigned reg) -> std::optional<FrameAccess> {
        const auto mnemonic_sv = mnemonic_of(text);
        const std::string mnemonic(mnemonic_sv);
        const bool load =
            mnemonic == "LD" || mnemonic == "LDBU" || mnemonic == "LDBS";
        const bool store = mnemonic == "ST" || mnemonic == "STB";
        const bool floating = mnemonic == "FLD" || mnemonic == "FLDS" ||
                              mnemonic == "FST" || mnemonic == "FSTS";
        if (!load && !store && !floating) {
            return std::nullopt;
        }
        std::string_view first;
        std::string_view second;
        if (!split_operands(operands_of(text), first, second)) {
            return std::nullopt;
        }
        FrameAccess access;
        access.mnemonic = mnemonic;
        access.floating = floating;
        access.load = !store;
        std::string_view address;
        if (store) {
            address = first;
            access.data = std::string(second);
        } else {
            access.data = std::string(first);
            address = second;
        }
        if (floating) {
            if (access.data.size() < 2 || access.data[0] != 'F') {
                return std::nullopt;
            }
        } else {
            unsigned data_register = 0;
            if (!parse_register(access.data, data_register)) {
                return std::nullopt;
            }
        }
        unsigned base = 0;
        if (!parse_address(address, base, access.extra) || base != reg) {
            return std::nullopt;
        }
        return access;
    };
    // The reads of the setup's register that the fold consumes: the first uses
    // must all be memory accesses through it. The value load between a store's
    // address setup and the store is exactly the kind of instruction allowed in
    // between; a label, a control-flow or base-pointer change, or any other use
    // of the register ends the search.
    const auto find_accesses = [&](const FrameSetup& setup,
                                   std::size_t from) -> std::vector<FrameAccess> {
        std::vector<FrameAccess> accesses;
        const unsigned base_register = setup.fp_base ? 13u : 15u;
        // A label, control flow or base-pointer change ends the region the
        // accesses can live in; the accesses collected so far still count, and
        // the caller's liveness scan decides whether the setup can go.
        std::size_t examined = 0;
        for (std::size_t at = next_instruction(from); at < lines.size();
             at = next_instruction(at + 1)) {
            if (++examined > 32) {
                return accesses;
            }
            const auto text = trim(lines[at]);
            if (is_label(text) || ends_code(text)) {
                return accesses;
            }
            const auto mnemonic = mnemonic_of(text);
            if (leaves_code(mnemonic) || conditional_branch(mnemonic) ||
                changes_stack(mnemonic)) {
                return accesses;
            }
            if (register_effect(text, base_register).write ||
                writes_named_pointer(text, setup.fp_base ? "FP" : "SP")) {
                return accesses;
            }
            const auto effect = register_effect(text, setup.reg);
            if (effect.write && effect.read) {
                // A read-modify-write observes the address value before
                // replacing it; that is not a use this fold can consume.
                return {};
            }
            if (effect.write) {
                break;
            }
            if (!effect.read) {
                continue;
            }
            auto access = parse_access(text, setup.reg);
            if (!access) {
                return {};
            }
            access->line = at;
            accesses.push_back(std::move(*access));
        }
        return accesses;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        const auto text = trim(lines[index]);
        if (text.empty() || text.front() == ';' || is_label(text) ||
            ends_code(text)) {
            continue;
        }
        const auto setup = recognise_setup(index);
        if (!setup) {
            continue;
        }
        index = setup->lines.back();
        const auto accesses = find_accesses(*setup, setup->lines.back() + 1);
        // The direct operand is a signed-byte displacement; a larger offset, or
        // a store that names the address register as its value, is not a
        // candidate at all.
        bool direct = !accesses.empty();
        for (const auto& access : accesses) {
            const long total = setup->delta + access.extra;
            unsigned data_register = 0;
            if (!fits_direct(setup->fp_base, total) ||
                (!access.load && parse_register(access.data, data_register) &&
                 data_register == setup->reg)) {
                direct = false;
                break;
            }
        }
        if (direct) {
            bool remove_setup = true;
            if (setup->writes_flags && !flags_dead_after(setup->lines.back())) {
                remove_setup = false;
            }
            if (setup->scratch &&
                !register_dead_after(setup->lines.back(), *setup->scratch)) {
                remove_setup = false;
            }
            if (remove_setup) {
                // A load whose destination is the address register overwrites
                // it, so the setup's value is dead either way.
                const auto& last = accesses.back();
                unsigned data_register = 0;
                const bool address_overwritten =
                    last.load && parse_register(last.data, data_register) &&
                    data_register == setup->reg;
                if (!address_overwritten &&
                    !register_dead_after(last.line, setup->reg)) {
                    remove_setup = false;
                }
            }
            if (remove_setup) {
                // Only rewrite the accesses when the setup can go: a direct
                // operand is one byte larger than the compact `[Rd]` form, so
                // keeping the setup would grow the code instead of shrinking it.
                for (const auto& access : accesses) {
                    const long total = setup->delta + access.extra;
                    std::string rewritten = "    " + access.mnemonic + " ";
                    if (access.load || access.floating) {
                        rewritten += access.data;
                        rewritten += ", ";
                        rewritten += frame_address(setup->fp_base, total);
                    } else {
                        rewritten += frame_address(setup->fp_base, total);
                        rewritten += ", ";
                        rewritten += access.data;
                    }
                    replacements[access.line] = std::move(rewritten);
                }
                for (const auto setup_line : setup->lines) {
                    dead[setup_line] = true;
                }
                continue;
            }
        }
        // The access form cannot name the displacement, so collapse the
        // arithmetic to the one LEA the ISA provides. The address value is
        // unchanged, so only the flags and the scratch register must be dead.
        if (setup->lines.size() > 1) {
            bool replace = true;
            if (setup->writes_flags && !flags_dead_after(setup->lines.back())) {
                replace = false;
            }
            if (setup->scratch &&
                !register_dead_after(setup->lines.back(), *setup->scratch)) {
                replace = false;
            }
            if (replace) {
                replacements[setup->lines.front()] =
                    "    LEA R" + std::to_string(setup->reg) + ", " +
                    frame_address(setup->fp_base, setup->delta);
                for (std::size_t line_index = 1; line_index < setup->lines.size();
                     ++line_index) {
                    dead[setup->lines[line_index]] = true;
                }
            }
        }
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

std::string fold_sp_arithmetic_to_lea(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        return text;
    };
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                ++at;
                continue;
            }
            break;
        }
        return at;
    };
    const auto parse_register = [&](std::string_view text, unsigned& reg) {
        text = trim(text);
        if (text.size() < 2 || text[0] != 'R') {
            return false;
        }
        unsigned value = 0;
        for (std::size_t index = 1; index < text.size(); ++index) {
            if (text[index] < '0' || text[index] > '9') {
                return false;
            }
            value = value * 10 + static_cast<unsigned>(text[index] - '0');
        }
        if (value > 15) {
            return false;
        }
        reg = value;
        return true;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim(lines[index]);
        if (move.rfind("MOV R", 0) != 0) {
            continue;
        }
        const auto move_comma = move.find(',');
        if (move_comma == std::string_view::npos) {
            continue;
        }
        unsigned destination = 0;
        if (!parse_register(move.substr(4, move_comma - 4), destination) ||
            destination == 0 || destination == 1 || destination >= 13) {
            continue;
        }
        const auto base = trim(move.substr(move_comma + 1));
        if (base != "SP" && base != "FP") {
            continue;
        }
        const auto arithmetic = next_instruction(index + 1);
        if (arithmetic >= lines.size()) {
            continue;
        }
        const auto arithmetic_text = trim(lines[arithmetic]);
        const auto space = arithmetic_text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = arithmetic_text.substr(0, space);
        if (mnemonic != "ADD" && mnemonic != "SUB") {
            continue;
        }
        const auto arithmetic_comma = arithmetic_text.find(',');
        if (arithmetic_comma == std::string_view::npos) {
            continue;
        }
        unsigned arithmetic_destination = 0;
        if (!parse_register(arithmetic_text.substr(
                                space, arithmetic_comma - space),
                            arithmetic_destination) ||
            arithmetic_destination != destination) {
            continue;
        }
        const auto immediate_text = trim(arithmetic_text.substr(arithmetic_comma + 1));
        if (immediate_text.empty() || immediate_text.front() != '#') {
            continue;
        }
        char* stop = nullptr;
        const std::string immediate(immediate_text.substr(1));
        const long value = std::strtol(immediate.c_str(), &stop, 0);
        if (stop == nullptr || *stop != '\0') {
            continue;
        }
        const long offset = mnemonic == "SUB" ? -value : value;
        // SP LEA is four bytes; the pair it replaces is at least five. An FP
        // displacement outside d8 would take the six-byte generic form, which is
        // larger than the MOV+ADD pair.
        if (base == "SP") {
            if (offset < -32768 || offset > 32767) {
                continue;
            }
        } else if (offset < -128 || offset > 127) {
            continue;
        }
        std::string address = "[" + std::string(base);
        if (offset != 0) {
            address += offset > 0 ? "+" : "-";
            address += std::to_string(offset > 0 ? offset : -offset);
        }
        address += "]";
        replacements[arithmetic] =
            "    LEA R" + std::to_string(destination) + ", " + address;
        dead[index] = true;
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (dead[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
            result += '\n';
            continue;
        }
        result += lines[index];
        result += '\n';
    }
    return result;
}

namespace {

std::string_view trim_auto_text(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

struct AutoTextInstruction {
    std::string mnemonic;
    std::vector<std::string> operands;
};

bool parse_auto_text_instruction(std::string_view line,
                                 AutoTextInstruction& out) {
    line = trim_auto_text(line);
    const auto comment = line.find(';');
    if (comment != std::string_view::npos) {
        line = trim_auto_text(line.substr(0, comment));
    }
    if (line.empty() || line.front() == '.' || line.back() == ':') {
        return false;
    }
    const auto space = line.find_first_of(" \t");
    out.mnemonic = space == std::string_view::npos
                       ? std::string(line)
                       : std::string(line.substr(0, space));
    out.operands.clear();
    std::string_view rest =
        space == std::string_view::npos ? std::string_view{}
                                        : line.substr(space + 1);
    while (!rest.empty()) {
        const auto comma = rest.find(',');
        const auto operand = trim_auto_text(
            comma == std::string_view::npos ? rest : rest.substr(0, comma));
        if (!operand.empty()) {
            out.operands.emplace_back(operand);
        }
        if (comma == std::string_view::npos) {
            break;
        }
        rest = rest.substr(comma + 1);
    }
    return !out.mnemonic.empty();
}

bool parse_auto_register(std::string_view text, unsigned& reg) {
    text = trim_auto_text(text);
    if (text.size() < 2 || text.front() != 'R') {
        return false;
    }
    unsigned value = 0;
    for (std::size_t index = 1; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return false;
        }
        value = value * 10 + static_cast<unsigned>(text[index] - '0');
        if (value > 15) {
            return false;
        }
    }
    reg = value;
    return true;
}

bool parse_auto_fp_register(std::string_view text) {
    text = trim_auto_text(text);
    return text.size() == 2 && text[0] == 'F' && text[1] >= '0' &&
           text[1] <= '3';
}

bool parse_auto_bracketed_register(std::string_view text, unsigned& base) {
    text = trim_auto_text(text);
    if (text.size() < 3 || text.front() != '[' || text.back() != ']') {
        return false;
    }
    return parse_auto_register(
        trim_auto_text(text.substr(1, text.size() - 2)), base);
}

bool parse_auto_positive_immediate(std::string_view text, unsigned& value) {
    text = trim_auto_text(text);
    if (text.size() < 2 || text.front() != '#') {
        return false;
    }
    value = 0;
    for (std::size_t index = 1; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return false;
        }
        value = value * 10 + static_cast<unsigned>(text[index] - '0');
        if (value > 4096) {
            return false;
        }
    }
    return value != 0;
}

struct AutoMemoryAccess {
    bool store = false;
    bool fp = false;
    std::string mnemonic;
    std::string data;
    unsigned data_register = 0;
    unsigned base = 0;
    unsigned size = 0;
};

bool parse_auto_memory_access(const AutoTextInstruction& instruction,
                              AutoMemoryAccess& out) {
    if (instruction.operands.size() != 2) {
        return false;
    }
    out.mnemonic = instruction.mnemonic;
    out.fp = false;
    out.store = false;
    out.data.clear();
    if (instruction.mnemonic == "LD" || instruction.mnemonic == "LDBU" ||
        instruction.mnemonic == "LDBS") {
        out.store = false;
        out.size = instruction.mnemonic == "LD" ? 2u : 1u;
        out.data = std::string(trim_auto_text(instruction.operands[0]));
        if (!parse_auto_register(instruction.operands[0],
                                 out.data_register)) {
            return false;
        }
        return parse_auto_bracketed_register(instruction.operands[1],
                                             out.base);
    }
    if (instruction.mnemonic == "ST" || instruction.mnemonic == "STB") {
        out.store = true;
        out.size = instruction.mnemonic == "ST" ? 2u : 1u;
        out.data = std::string(trim_auto_text(instruction.operands[1]));
        if (!parse_auto_register(instruction.operands[1],
                                 out.data_register)) {
            return false;
        }
        return parse_auto_bracketed_register(instruction.operands[0],
                                             out.base);
    }
    if (instruction.mnemonic == "FLD" || instruction.mnemonic == "FLDS" ||
        instruction.mnemonic == "FST" || instruction.mnemonic == "FSTS") {
        out.fp = true;
        out.store = instruction.mnemonic == "FST" ||
                    instruction.mnemonic == "FSTS";
        out.size = (instruction.mnemonic == "FLD" ||
                    instruction.mnemonic == "FST")
                       ? 8u
                       : 4u;
        if (!parse_auto_fp_register(instruction.operands[0])) {
            return false;
        }
        out.data = std::string(trim_auto_text(instruction.operands[0]));
        return parse_auto_bracketed_register(instruction.operands[1],
                                             out.base);
    }
    return false;
}

bool parse_auto_base_update(std::string_view line, bool& subtract,
                            unsigned& base, unsigned& amount) {
    AutoTextInstruction instruction;
    if (!parse_auto_text_instruction(line, instruction) ||
        (instruction.mnemonic != "ADD" && instruction.mnemonic != "SUB") ||
        instruction.operands.size() != 2 ||
        !parse_auto_register(instruction.operands[0], base) ||
        !parse_auto_positive_immediate(instruction.operands[1], amount)) {
        return false;
    }
    subtract = instruction.mnemonic == "SUB";
    return true;
}

bool auto_conditional_branch(std::string_view mnemonic) {
    static constexpr std::string_view kConditions[] = {
        "BEQ", "BNE", "BCS", "BCC", "BMI", "BPL", "BVS",
        "BVC", "BHI", "BLS", "BGE", "BLT", "BGT", "BLE"};
    for (const auto condition : kConditions) {
        if (mnemonic == condition) {
            return true;
        }
    }
    return false;
}

bool auto_reads_flags(std::string_view mnemonic) {
    return auto_conditional_branch(mnemonic) || mnemonic == "ADDC" ||
           mnemonic == "SUBB" ||
           (mnemonic.size() >= 3 && mnemonic.rfind("SET", 0) == 0);
}

bool auto_writes_flags(std::string_view mnemonic) {
    static constexpr std::string_view kWriters[] = {
        "ADD", "ADDC", "SUB", "SUBB", "CMP",  "INC", "DEC",
        "NEG", "AND",  "OR",  "XOR",  "NOT",  "MUL", "MULH",
        "DIV", "DIVS", "SHL", "SHR",  "SAR",  "SXTB"};
    for (const auto writer : kWriters) {
        if (mnemonic == writer) {
            return true;
        }
    }
    return false;
}

bool auto_leaves_code(std::string_view mnemonic) {
    return mnemonic == "JMP" || mnemonic == "BRA" || mnemonic == "BAL" ||
           mnemonic == "CALL" || mnemonic == "RET" || mnemonic == "SYS" ||
           mnemonic == "BRK" || mnemonic == "IRET" || mnemonic == "HLT" ||
           auto_conditional_branch(mnemonic);
}

bool auto_flags_dead_after(const std::vector<std::string>& lines,
                           std::size_t update_line) {
    for (std::size_t index = update_line + 1; index < lines.size(); ++index) {
        auto text = trim_auto_text(lines[index]);
        const auto comment = text.find(';');
        if (comment != std::string_view::npos) {
            text = trim_auto_text(text.substr(0, comment));
        }
        if (text.empty() || text.back() == ':' || text.front() == '.') {
            continue;
        }
        AutoTextInstruction instruction;
        if (!parse_auto_text_instruction(text, instruction)) {
            return false;
        }
        if (instruction.mnemonic == "RET" || instruction.mnemonic == "HLT") {
            return true;
        }
        if (auto_leaves_code(instruction.mnemonic)) {
            return false;
        }
        if (auto_reads_flags(instruction.mnemonic)) {
            return false;
        }
        if (auto_writes_flags(instruction.mnemonic)) {
            return true;
        }
    }
    return true;
}

std::string auto_memory_line(const AutoMemoryAccess& access,
                             bool decrement) {
    const std::string address = (decrement ? "-[R" : "[R") +
                                std::to_string(access.base) + "]" +
                                (decrement ? "" : "+");
    if (!access.store || access.fp) {
        return "    " + access.mnemonic + " " + access.data + ", " + address;
    }
    return "    " + access.mnemonic + " " + address + ", " + access.data;
}

}  // namespace

// Fuses a same-line zero-displacement KR216 load/store with its adjacent base
// update. R7 is allowed because reuse_frame_addresses is the producer of the
// profitable far-frame sequences; R2-R10 are the general registers. Word steps
// are two bytes, byte steps one, FP steps eight/four. Labels (including
// .Ldbg.*), debug directives, same-register base/data, displaced addresses and
// live update flags are barriers.
std::string fold_kr216_auto_increment_addresses(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto next_instruction = [&](std::size_t start) {
        for (std::size_t index = start; index < lines.size(); ++index) {
            auto text = trim_auto_text(lines[index]);
            const auto comment = text.find(';');
            if (comment != std::string_view::npos) {
                text = trim_auto_text(text.substr(0, comment));
            }
            if (!text.empty()) {
                return index;
            }
        }
        return lines.size();
    };
    std::vector<bool> removed(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (removed[index] || !replacements[index].empty()) {
            continue;
        }
        AutoTextInstruction instruction;
        if (!parse_auto_text_instruction(lines[index], instruction)) {
            continue;
        }
        AutoMemoryAccess access;
        const bool memory = parse_auto_memory_access(instruction, access);
        const bool base_allowed = access.base >= 2 && access.base <= 10;
        const bool data_safe = access.fp ||
                               access.data_register != access.base;
        if (memory && base_allowed && data_safe) {
            const std::size_t update = next_instruction(index + 1);
            if (update < lines.size()) {
                bool subtract = false;
                unsigned base = 0;
                unsigned amount = 0;
                if (parse_auto_base_update(lines[update], subtract, base,
                                           amount) &&
                    !subtract && base == access.base &&
                    amount == access.size &&
                    auto_flags_dead_after(lines, update)) {
                    replacements[index] =
                        auto_memory_line(access, false);
                    removed[update] = true;
                    continue;
                }
            }
        }
        if (instruction.mnemonic == "SUB") {
            bool subtract = false;
            unsigned base = 0;
            unsigned amount = 0;
            if (parse_auto_base_update(lines[index], subtract, base, amount) &&
                subtract && base >= 2 && base <= 10) {
                const std::size_t access_line = next_instruction(index + 1);
                if (access_line < lines.size()) {
                    AutoTextInstruction memory_instruction;
                    AutoMemoryAccess memory_access;
                    if (parse_auto_text_instruction(lines[access_line],
                                                    memory_instruction) &&
                        parse_auto_memory_access(memory_instruction,
                                                 memory_access) &&
                        memory_access.base == base &&
                        (memory_access.fp ||
                         memory_access.data_register != base) &&
                        amount == memory_access.size &&
                        auto_flags_dead_after(lines, access_line)) {
                        replacements[access_line] =
                            auto_memory_line(memory_access, true);
                        removed[index] = true;
                    }
                }
            }
        }
    }
    std::string result;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (removed[index]) {
            continue;
        }
        if (!replacements[index].empty()) {
            result += replacements[index];
        } else {
            result += lines[index];
        }
        result += '\n';
    }
    return result;
}

}  // namespace krc::backend
