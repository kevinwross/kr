#include "kr232_backend.h"

#include "backend/register_allocator.h"

#include "kr232_cfg.h"

#include "debug/debug_record_text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace krc::backend {
namespace {

// The ABI's frame is a multiple of the 4-byte stack alignment.
std::uint32_t align_frame(std::uint32_t bytes) { return (bytes + 3u) & ~3u; }

// The alignment a type requires. A packed record aligns to one byte, which is
// what makes a three-char record three bytes rather than twelve -- the ABI's
// size-exact copy depends on it.
std::uint32_t type_bytes(const ir::Type* type);

std::uint32_t type_align(const ir::Type* type) {
    if (type == nullptr) {
        return 1;
    }
    switch (type->kind) {
        case ir::TypeKind::Void:
            return 1;
        case ir::TypeKind::Pointer:
            return 4;
        case ir::TypeKind::Integer:
        case ir::TypeKind::Float: {
            const std::uint32_t bytes = (type->bits + 7u) / 8u;
            // An 8-byte float is 8-aligned on kr232 (docs/abi-kr232.md), the same
            // alignment IRGen gives its fields. Capping every type at 4 here made
            // a record's size 4 bytes smaller than the offsets IRGen writes,
            // so the last field ran past the frame slot reserved for it.
            return bytes == 0u ? 1u : bytes;
        }
        case ir::TypeKind::Array:
            return type_align(type->element);
        case ir::TypeKind::Struct:
        case ir::TypeKind::Union: {
            if (type->kind == ir::TypeKind::Struct &&
                type->has_explicit_layout() &&
                type->explicit_alignment != 0u) {
                return type->explicit_alignment;
            }
            if (type->packed) {
                return 1;
            }
            std::uint32_t alignment = 1;
            for (const ir::Type* field : type->fields) {
                const std::uint32_t field_align = type_align(field);
                if (field_align > alignment) {
                    alignment = field_align;
                }
            }
            return alignment;
        }
        case ir::TypeKind::Function:
            return 1;
    }
    return 1;
}

// kr232 sizes: a pointer is 32 bits, an integer or float is `bits` wide, an array
// is its element times its count, a record is its fields laid out at their natural
// offsets. `type_size` is private to each backend, so this backend owns its own.
std::uint32_t type_bytes(const ir::Type* type) {
    if (type == nullptr) {
        return 0;
    }
    switch (type->kind) {
        case ir::TypeKind::Void:
            return 0;
        case ir::TypeKind::Pointer:
            return 4;
        case ir::TypeKind::Integer:
        case ir::TypeKind::Float:
            return (type->bits + 7u) / 8u;
        case ir::TypeKind::Array:
            return type_bytes(type->element) * static_cast<std::uint32_t>(type->count);
        case ir::TypeKind::Struct:
        case ir::TypeKind::Union: {
            if (type->kind == ir::TypeKind::Struct &&
                type->has_explicit_layout()) {
                return type->explicit_size;
            }
            // Fields take their natural offsets; a packed record pads nothing. A
            // three-char record is three bytes, which the ABI's size-exact copy
            // depends on.
            std::uint32_t bytes = 0;
            for (const ir::Type* field : type->fields) {
                const std::uint32_t field_align = type->packed ? 1u : type_align(field);
                bytes = (bytes + field_align - 1u) & ~(field_align - 1u);
                bytes += type_bytes(field);
            }
            const std::uint32_t record_align = type->packed ? 1u : type_align(type);
            return (bytes + record_align - 1u) & ~(record_align - 1u);
        }
        case ir::TypeKind::Function:
            return 0;
    }
    return 0;
}

// The spelling `.debug_info` uses for a type: no IR sigils and no spaces, so a
// record field can hold it. The same transformation the other backends apply.
std::string debug_type_name(const ir::TypePtr& type) {
    auto name = ir::type_to_string(type);
    name.erase(std::remove(name.begin(), name.end(), '%'), name.end());
    std::replace(name.begin(), name.end(), ' ', '_');
    return name;
}
// The byte offset of a record's field, which is what a member index means.
std::uint32_t field_offset(const ir::Type* record, std::size_t index) {
    if (record->has_explicit_layout() && index < record->field_offsets.size()) {
        return record->field_offsets[index];
    }
    std::uint32_t bytes = 0;
    for (std::size_t i = 0; i < record->fields.size(); ++i) {
        const ir::Type* field = record->fields[i];
        const std::uint32_t field_align = record->packed ? 1u : type_align(field);
        bytes = (bytes + field_align - 1u) & ~(field_align - 1u);
        if (i == index) {
            return bytes;
        }
        bytes += type_bytes(field);
    }
    return bytes;
}

// The signed 32-bit range of an encoded displacement: modes d8 and d16 are a
// subset, and the assembler selects among them.
constexpr std::int64_t kSignedDisplacementLimit = 2147483647LL;

// The byte offset of a constant-index GEP, matching the address the GEP emitter
// builds. A variable index, a scaled index that would overflow, or an offset
// outside the signed 32-bit displacement range refuses the fold; the GEP is
// then emitted normally. Both the address folders and the allocator's home
// conflict pass use this same answer.
std::optional<std::int64_t> constant_gep_offset(const ir::Instruction* gep) {
    if (gep == nullptr || gep->opcode != ir::Opcode::GetElementPtr ||
        gep->operands.empty() || gep->operands[0] == nullptr ||
        gep->operands[0]->type == nullptr) {
        return std::nullopt;
    }
    const ir::Type* base_type = gep->operands[0]->type->element;
    if (base_type == nullptr) {
        return std::nullopt;
    }
    if (base_type->kind == ir::TypeKind::Struct &&
        gep->operands.size() == 3) {
        const auto* member =
            dynamic_cast<const ir::ConstantInt*>(gep->operands[2]);
        if (member == nullptr) {
            return std::nullopt;
        }
        const std::int64_t offset = static_cast<std::int64_t>(
            field_offset(base_type, static_cast<std::size_t>(member->value)));
        if (offset > kSignedDisplacementLimit) {
            return std::nullopt;
        }
        return offset;
    }
    std::uint32_t stride = type_bytes(base_type);
    std::size_t first_index = 1;
    if (base_type->kind == ir::TypeKind::Array &&
        gep->operands.size() == 3) {
        stride = type_bytes(base_type->element);
        first_index = 2;
    }
    std::int64_t offset = 0;
    for (std::size_t i = first_index; i < gep->operands.size(); ++i) {
        const auto* index =
            dynamic_cast<const ir::ConstantInt*>(gep->operands[i]);
        if (index == nullptr) {
            return std::nullopt;
        }
        if (stride == 0) {
            continue;
        }
        const std::int64_t stride64 = static_cast<std::int64_t>(stride);
        if (index->value > kSignedDisplacementLimit / stride64 ||
            index->value < -kSignedDisplacementLimit / stride64) {
            return std::nullopt;
        }
        const std::int64_t term = index->value * stride64;
        if (term > kSignedDisplacementLimit - offset ||
            term < -kSignedDisplacementLimit - offset) {
            return std::nullopt;
        }
        offset += term;
    }
    return offset;
}

// A pointer-to-pointer bitcast of the same width is an identity copy: the two
// values have the same bits, so one home can serve both when the source is live
// at every use of the cast.
bool is_pointer_identity_cast(const ir::Instruction* instruction) {
    if (instruction == nullptr || instruction->opcode != ir::Opcode::BitCast ||
        instruction->operands.size() != 1) {
        return false;
    }
    const ir::Value* source = instruction->operands[0];
    if (source == nullptr || source->type == nullptr ||
        instruction->type == nullptr) {
        return false;
    }
    return source->type->kind == ir::TypeKind::Pointer &&
           instruction->type->kind == ir::TypeKind::Pointer &&
           type_bytes(source->type) == type_bytes(instruction->type);
}

// R6 is the value scratch and R8 the address scratch. They are separate on
// purpose: materialising an address is `ld`, which overwrites its register, and a
// shared pool let that overwrite a value four times.
constexpr unsigned kValueReg = 6;
constexpr unsigned kSecondReg = 3;
constexpr unsigned kAddressReg = 7;

bool takes_two_slots(const ir::Type* type) {
    return type != nullptr && type->kind == ir::TypeKind::Float &&
           (type->bits + 7u) / 8u >= 8u;
}

struct SlotEntity {
    const ir::Instruction* instruction = nullptr;
    std::uint32_t slots = 1;
    bool align_even = false;
};

// A Call lowers as a call plus a fall-through; an Invoke lowers as the same call
// with a recorded EH region and its normal edge as a branch. Everything the
// frame layout and the emitter decide "per call site" must treat them alike, or
// an aggregate-returning Invoke gets no destination and the callee writes to
// whatever R6 happened to hold.
bool is_call_opcode(ir::Opcode opcode) {
    return opcode == ir::Opcode::Call || opcode == ir::Opcode::Invoke;
}

// A function whose IR contains a LandingPad reserves the 8-byte EH scratch the
// pad copies the exception object and its typeinfo into (ADR 0065). The frame
// layout and the emitter both ask this so the reserved frame matches.
bool has_landing_pad(const ir::Function& function) {
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode == ir::Opcode::LandingPad) {
                return true;
            }
        }
    }
    return false;
}

// A record return is copied out through R2/R4/R5; the Ret lowering and the
// caller-clobber model both need the same answer.
bool returns_record_value(const ir::Function& function) {
    return function.type != nullptr && function.type->return_type != nullptr &&
           (function.type->return_type->kind == ir::TypeKind::Struct ||
            function.type->return_type->kind == ir::TypeKind::Union ||
            function.type->return_type->kind == ir::TypeKind::Array);
}

// A parameter that CIRGen lowers to a `<parameter>.addr` alloca can use its ABI
// parameter home instead. Two shapes are accepted:
//
//  - the original store-only shape: the alloca's only use is a store of a
//    parameter. The slot is never rewritten, so every other use of the
//    parameter is safe.
//  - the loaded/mutable shape of the parameter's own `<parameter>.addr` alloca:
//    its first use is an entry-block store of the parameter, every other use is
//    a load or a direct store (no address escape, no volatile access), and when
//    the alloca is rewritten the parameter may only be read in the entry block
//    before the first rewrite. After the first rewrite the ABI home holds the
//    variable, so a later read of the parameter would see the new value.
//
// The alloca word and the initialising copy disappear; the parameter home is
// the variable's home, both for the code and for its `.debug_var` record. Each
// parameter may be claimed by at most one alias, so two mutable allocas never
// end up sharing one ABI home.
struct ParameterAllocaAlias {
    const ir::Value* source = nullptr;
    const ir::Instruction* store = nullptr;
};

std::unordered_map<const ir::Instruction*, ParameterAllocaAlias>
parameter_alloca_aliases(const ir::Function& function) {
    std::unordered_map<const ir::Instruction*, ParameterAllocaAlias> aliases;
    if (function.parameters.empty() ||
        (function.type != nullptr && function.type->variadic) ||
        function.parameters.size() > 4) {
        return aliases;
    }
    std::unordered_set<const ir::Value*> parameters;
    std::unordered_map<std::string, const ir::Value*> parameters_by_name;
    for (const auto& parameter : function.parameters) {
        if (parameter == nullptr || parameter->type == nullptr ||
            type_bytes(parameter->type) != 4u ||
            parameter->type->kind == ir::TypeKind::Float) {
            return aliases;
        }
        parameters.insert(parameter.get());
        parameters_by_name.emplace(parameter->name, parameter.get());
    }
    if (function.blocks.empty()) {
        return aliases;
    }
    const ir::BasicBlock* entry = function.blocks.front().get();
    std::unordered_map<const ir::Instruction*, std::size_t> position;
    std::size_t next_position = 0;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            position.emplace(instruction.get(), next_position++);
        }
    }
    struct AllocaShape {
        std::vector<const ir::Instruction*> stores;
        std::size_t load_count = 0;
        std::size_t first_use = static_cast<std::size_t>(-1);
        bool escaped = false;
        bool volatile_access = false;
    };
    std::unordered_map<const ir::Instruction*, AllocaShape> shapes;
    // Operand uses of each parameter, and whether a PHI incoming names it.
    std::unordered_map<const ir::Value*, std::vector<const ir::Instruction*>>
        parameter_uses;
    std::unordered_set<const ir::Value*> parameter_incoming;
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr) {
                continue;
            }
            for (std::size_t index = 0;
                 index < instruction->operands.size(); ++index) {
                const auto* operand = instruction->operands[index];
                if (operand == nullptr) {
                    continue;
                }
                if (operand->kind == ir::ValueKind::Instruction) {
                    const auto* alloca =
                        dynamic_cast<const ir::Instruction*>(operand);
                    if (alloca != nullptr &&
                        alloca->opcode == ir::Opcode::Alloca) {
                        auto& shape = shapes[alloca];
                        const auto at = position.find(instruction.get());
                        if (at != position.end()) {
                            shape.first_use =
                                std::min(shape.first_use, at->second);
                        }
                        if (instruction->opcode == ir::Opcode::Load &&
                            index == 0) {
                            ++shape.load_count;
                            shape.volatile_access =
                                shape.volatile_access || instruction->is_volatile;
                        } else if (instruction->opcode == ir::Opcode::Store &&
                                   index == 1) {
                            shape.stores.push_back(instruction.get());
                            shape.volatile_access =
                                shape.volatile_access || instruction->is_volatile;
                        } else {
                            shape.escaped = true;
                        }
                    }
                }
                if (parameters.count(operand) != 0) {
                    parameter_uses[operand].push_back(instruction.get());
                }
            }
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first == nullptr) {
                    continue;
                }
                if (incoming.first->kind == ir::ValueKind::Instruction) {
                    const auto* alloca =
                        dynamic_cast<const ir::Instruction*>(incoming.first);
                    if (alloca != nullptr &&
                        alloca->opcode == ir::Opcode::Alloca) {
                        shapes[alloca].escaped = true;
                    }
                }
                if (parameters.count(incoming.first) != 0) {
                    parameter_incoming.insert(incoming.first);
                }
            }
        }
    }
    std::unordered_set<const ir::Value*> claimed;
    const auto is_one_word_scalar = [](const ir::Type* type) {
        return type != nullptr && type_bytes(type) == 4u &&
               type->kind != ir::TypeKind::Float &&
               type->kind != ir::TypeKind::Struct &&
               type->kind != ir::TypeKind::Union &&
               type->kind != ir::TypeKind::Array;
    };
    // Store-only shape: the alloca lives in the entry block and its only use is
    // a store of a parameter. The slot is never rewritten, so other uses of the
    // parameter are safe; this is the original predicate and is kept for the
    // allocas that are not the parameter's own `<parameter>.addr` (and for the
    // store-only `<parameter>.addr` case).
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr ||
                instruction->opcode != ir::Opcode::Alloca ||
                block.get() != entry) {
                continue;
            }
            const auto shape = shapes.find(instruction.get());
            if (shape == shapes.end() || shape->second.escaped ||
                shape->second.volatile_access ||
                shape->second.load_count != 0 ||
                shape->second.stores.size() != 1) {
                continue;
            }
            const ir::Instruction* store = shape->second.stores.front();
            if (store == nullptr || store->operands.size() < 2) {
                continue;
            }
            const ir::Value* source = store->operands[0];
            if (source == nullptr || parameters.count(source) == 0) {
                continue;
            }
            aliases.emplace(instruction.get(),
                            ParameterAllocaAlias{source, store});
            claimed.insert(source);
        }
    }
    // Loaded/mutable shape: only the parameter's own `<parameter>.addr` alloca.
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr ||
                instruction->opcode != ir::Opcode::Alloca ||
                block.get() != entry ||
                !is_one_word_scalar(instruction->allocated_type)) {
                continue;
            }
            const std::string marker = ".addr";
            if (instruction->name.size() <= marker.size() ||
                instruction->name.compare(instruction->name.size() -
                                              marker.size(),
                                          marker.size(), marker) != 0) {
                continue;
            }
            const std::string variable =
                instruction->name.substr(0, instruction->name.size() -
                                                marker.size());
            const auto named = parameters_by_name.find(variable);
            if (named == parameters_by_name.end() ||
                claimed.count(named->second) != 0) {
                continue;
            }
            const ir::Value* parameter = named->second;
            const auto shape = shapes.find(instruction.get());
            if (shape == shapes.end() || shape->second.escaped ||
                shape->second.volatile_access ||
                shape->second.stores.empty()) {
                continue;
            }
            // The initialising store is in the entry block, writes a value of
            // this parameter, and is the alloca's first use.
            const ir::Instruction* init_store = nullptr;
            std::size_t init_position = 0;
            std::size_t rewrite_position = static_cast<std::size_t>(-1);
            for (const auto* store : shape->second.stores) {
                if (store == nullptr || store->operands.size() < 2) {
                    init_store = nullptr;
                    break;
                }
                const auto at = position.find(store);
                if (at == position.end()) {
                    init_store = nullptr;
                    break;
                }
                if (store->operands[0] == parameter) {
                    if (init_store != nullptr) {
                        init_store = nullptr;
                        break;
                    }
                    init_store = store;
                    init_position = at->second;
                } else {
                    rewrite_position =
                        std::min(rewrite_position, at->second);
                }
            }
            if (init_store == nullptr || init_store->parent != entry ||
                shape->second.first_use != init_position) {
                continue;
            }
            if (shape->second.stores.size() == 1u) {
                // Read-only: the slot always holds the parameter value, so any
                // other use of the parameter stays correct.
                aliases.emplace(instruction.get(),
                                ParameterAllocaAlias{parameter, init_store});
                claimed.insert(parameter);
                continue;
            }
            if (rewrite_position == static_cast<std::size_t>(-1) ||
                parameter_incoming.count(parameter) != 0) {
                continue;
            }
            bool safe = true;
            const auto uses = parameter_uses.find(parameter);
            if (uses != parameter_uses.end()) {
                for (const auto* user : uses->second) {
                    if (user == init_store) {
                        continue;
                    }
                    const auto at = position.find(user);
                    if (at == position.end() || user->parent != entry ||
                        at->second <= init_position ||
                        at->second >= rewrite_position) {
                        safe = false;
                        break;
                    }
                }
            }
            if (!safe) {
                continue;
            }
            aliases.emplace(instruction.get(),
                            ParameterAllocaAlias{parameter, init_store});
            claimed.insert(parameter);
        }
    }
    return aliases;
}

// Frame-resident entities in descending order of how often the function reads
// them. The emitter assigns the first slots to the hottest entities, which puts
// them in the signed-byte FP range and lets them use direct addressing instead of
// materialising an address through R8.
std::vector<SlotEntity> slots_by_frequency(const ir::Function& function) {
    std::unordered_map<const ir::Value*, std::size_t> uses;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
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

    std::vector<SlotEntity> entities;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode == ir::Opcode::Alloca) {
                entities.push_back(
                    SlotEntity{instruction.get(),
                               std::max<std::uint32_t>(
                                   1u, align_frame(type_bytes(instruction->allocated_type)) /
                                           4u),
                               false});
                continue;
            }
            if (instruction->type == nullptr ||
                instruction->type->kind == ir::TypeKind::Void) {
                continue;
            }
            const bool two_slots = takes_two_slots(instruction->type);
            entities.push_back(
                SlotEntity{instruction.get(), two_slots ? 2u : 1u, two_slots});
        }
    }
    std::stable_sort(entities.begin(), entities.end(),
                     [&](const SlotEntity& left, const SlotEntity& right) {
                         const auto left_uses = uses.find(left.instruction);
                         const auto right_uses = uses.find(right.instruction);
                         const std::size_t left_count =
                             left_uses == uses.end() ? 0 : left_uses->second;
                         const std::size_t right_count =
                             right_uses == uses.end() ? 0 : right_uses->second;
                         return left_count > right_count;
                     });
    return entities;
}

struct ValueSlotPlan {
    std::unordered_map<const ir::Instruction*, std::uint32_t> slots;
    // The interval that last owned each colour, so the detector can tell a value
    // whose home no later interval can reuse from one whose home they can. The
    // answer depends on the colour index and the interval order, never on the
    // base the plan was computed with.
    std::unordered_map<std::uint32_t, const ir::Instruction*> last_owner;
    std::uint32_t next_slot = 0;
};

// First-fit slot coloring for one-word values. A value's interval starts at the
// earliest position that reads it and ends at the latest; two intervals that do
// not overlap may share a frame slot. Allocas are excluded because their
// addresses can escape, and two-slot floating-point values are placed separately.
ValueSlotPlan plan_one_word_value_slots(const ir::Function& function,
                                        std::uint32_t base) {
    std::unordered_map<const ir::Value*, std::size_t> first;
    std::unordered_map<const ir::Value*, std::size_t> last;
    std::unordered_map<const ir::Value*, std::size_t> earliest_use;
    std::size_t position = 0;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode != ir::Opcode::Alloca &&
                instruction->type != nullptr &&
                instruction->type->kind != ir::TypeKind::Void) {
                first[instruction.get()] = position;
                last[instruction.get()] = position;
            }
            for (const auto* operand : instruction->operands) {
                if (operand == nullptr) {
                    continue;
                }
                const auto inserted = first.emplace(operand, position);
                if (inserted.second) {
                    last[operand] = position;
                } else {
                    last[operand] = std::max(last[operand], position);
                }
                const auto earlier = earliest_use.emplace(operand, position);
                if (!earlier.second) {
                    earlier.first->second =
                        std::min(earlier.first->second, position);
                }
            }
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first == nullptr) {
                    continue;
                }
                const auto inserted = first.emplace(incoming.first, position);
                if (inserted.second) {
                    last[incoming.first] = position;
                } else {
                    last[incoming.first] =
                        std::max(last[incoming.first], position);
                }
                const auto earlier = earliest_use.emplace(incoming.first, position);
                if (!earlier.second) {
                    earlier.first->second =
                        std::min(earlier.first->second, position);
                }
            }
            ++position;
        }
    }

    struct Interval {
        const ir::Instruction* instruction;
        std::size_t block;
        std::size_t first;
        std::size_t last;
        // A use appears at a position before the definition. That is legal SSA
        // when the use is in a block that the definition dominates but that the
        // function lists earlier, and it means the value's live range is not the
        // closed interval `[first, last]`: a later interval in the definition
        // block must not reuse the slot, because the use still reads it at run
        // time. Reserve the slot instead.
        bool use_before_definition;
    };
    std::vector<Interval> intervals;
    for (std::size_t block_index = 0; block_index < function.blocks.size();
         ++block_index) {
        for (const auto& instruction : function.blocks[block_index]->instructions) {
            if (instruction->opcode == ir::Opcode::Alloca ||
                instruction->type == nullptr ||
                instruction->type->kind == ir::TypeKind::Void ||
                takes_two_slots(instruction->type)) {
                continue;
            }
            const auto earlier = earliest_use.find(instruction.get());
            const bool use_before_definition =
                earlier != earliest_use.end() &&
                earlier->second < first[instruction.get()];
            intervals.push_back(
                Interval{instruction.get(), block_index, first[instruction.get()],
                         last[instruction.get()], use_before_definition});
        }
    }
    std::stable_sort(intervals.begin(), intervals.end(),
                     [](const Interval& left, const Interval& right) {
                         return left.first < right.first;
                     });

    ValueSlotPlan plan;
    plan.next_slot = base;
    std::vector<std::size_t> expiry;
    std::vector<std::size_t> slot_block;
    const std::size_t reserved = ~static_cast<std::size_t>(0);
    for (const auto& interval : intervals) {
        const std::size_t interval_expiry =
            interval.use_before_definition ? reserved : interval.last;
        std::uint32_t assigned = plan.next_slot;
        for (std::size_t slot = 0; slot < expiry.size(); ++slot) {
            if (slot_block[slot] == interval.block &&
                expiry[slot] < interval.first) {
                assigned = base + static_cast<std::uint32_t>(slot);
                expiry[slot] = interval_expiry;
                break;
            }
        }
        if (assigned == plan.next_slot) {
            expiry.push_back(interval_expiry);
            slot_block.push_back(interval.block);
            plan.next_slot = base + static_cast<std::uint32_t>(expiry.size());
        }
        plan.slots[interval.instruction] = assigned;
        plan.last_owner[assigned] = interval.instruction;
    }
    return plan;
}

// A source variable whose recorded `<variable>.addr` alloca has exactly one use,
// a store, can use the home of the SSA instruction defined immediately before
// that store instead of a frame word of its own. The alloca's word and the copy
// store then disappear and the variable's debug record names the slot the value
// already writes.
//
// The safety condition is free-pinning: the value must be the last owner of its
// colour in `plan_one_word_value_slots`. The plan reuses a colour only inside
// the block that first took it and only when the current owner's expiry is
// before the next interval's start, so a last owner's home is final for the rest
// of the function and every later read of the value reads the value. A candidate
// that is not the last owner is refused, never pinned.
struct SsaAllocaAlias {
    const ir::Instruction* source = nullptr;
    const ir::Instruction* store = nullptr;
};

using SsaAllocaAliases =
    std::unordered_map<const ir::Instruction*, SsaAllocaAlias>;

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

// True for the opcodes whose emitter case materialises its result into the
// value's frame home (`store_result`). A value from any other case leaves its
// home unwritten, so a coalesced debug record would name a slot the function
// never writes: `Phi` is not lowered on kr232, `Alloca` is an address the
// emitter never stores, and the floating-point cases (FAdd, FPExt, ...) write
// through `fst` and are refused by the one-word type clause anyway.
bool stores_result_in_home(ir::Opcode opcode) {
    switch (opcode) {
        case ir::Opcode::Trunc:
        case ir::Opcode::ZExt:
        case ir::Opcode::SExt:
        case ir::Opcode::BitCast:
        case ir::Opcode::PtrToInt:
        case ir::Opcode::IntToPtr:
        case ir::Opcode::GetElementPtr:
        case ir::Opcode::Load:
        case ir::Opcode::FPToSI:
        case ir::Opcode::FPToUI:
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
        case ir::Opcode::Call:
            return true;
        default:
            return false;
    }
}

// The store-only SSA-alloca candidates of one function. This is the single
// detector both layout paths use: `frame_bytes()` skips the words it returns and
// the emitter skips their storage and copy stores. Every clause is conservative;
// a missed optimisation is preferable to a wrong debug offset.
SsaAllocaAliases ssa_alloca_aliases(const ir::Function& function) {
    SsaAllocaAliases aliases;

    if (function.blocks.empty()) {
        return aliases;
    }
    // A variadic frame passes every argument on the stack and an EH frame
    // reserves an unwind scratch; this backend's one-word plan does not model
    // either reliably, so those functions are refused whole.
    const bool variadic = function.type != nullptr && function.type->variadic;
    const auto parameter_aliases = parameter_alloca_aliases(function);
    std::unordered_set<std::string> parameter_names;
    for (const auto& parameter : function.parameters) {
        parameter_names.insert(parameter->name);
    }
    // The last owner of each colour, from a plan run at any base: the reuse
    // decision compares colour indices, so the answer is base-independent.
    const auto plan = plan_one_word_value_slots(function, 0);

    std::unordered_map<const ir::Instruction*, std::size_t> position;
    std::size_t next_position = 0;
    bool eh_function = false;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            position.emplace(instruction.get(), next_position++);
            eh_function = eh_function ||
                           instruction->opcode == ir::Opcode::LandingPad ||
                           instruction->opcode == ir::Opcode::Invoke;
        }
    }
    if (eh_function) {
        return aliases;
    }

    std::unordered_map<const ir::Instruction*, std::size_t> use_count;
    std::unordered_map<const ir::Instruction*, const ir::Instruction*> store;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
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
                    if (alloca != nullptr && alloca->opcode == ir::Opcode::Alloca) {
                        ++use_count[alloca];
                    }
                }
            }
        }
    }

    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode != ir::Opcode::Alloca ||
                !instruction->allocated_type ||
                !recorded_variable_name(instruction->name)) {
                continue;
            }
            if (parameter_aliases.count(instruction.get()) != 0) {
                continue;
            }
            const std::string variable =
                instruction->name.substr(0, instruction->name.find(".addr"));
            if (parameter_names.count(variable) != 0) {
                continue;
            }
            // Clause: exactly one non-debug use, and it is a store whose address
            // operand is this alloca.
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
            // before the store in the same block.
            const ir::Value* stored = store_instruction->operands[0];
            if (stored == nullptr ||
                stored->kind != ir::ValueKind::Instruction) {
                continue;
            }
            const auto* source = dynamic_cast<const ir::Instruction*>(stored);
            if (source == nullptr || source->opcode == ir::Opcode::Alloca ||
                source->opcode == ir::Opcode::Phi ||
                source->parent != store_instruction->parent ||
                !stores_result_in_home(source->opcode)) {
                continue;
            }
            const auto definition = position.find(source);
            const auto use = position.find(store_instruction);
            if (definition == position.end() || use == position.end() ||
                definition->second + 1 != use->second) {
                continue;
            }
            // Clause: one kr232 word, not floating point or an aggregate, and the
            // stored value has exactly the allocated type.
            if (type_bytes(instruction->allocated_type) != 4u ||
                instruction->allocated_type->kind == ir::TypeKind::Float ||
                instruction->allocated_type->kind == ir::TypeKind::Struct ||
                instruction->allocated_type->kind == ir::TypeKind::Union ||
                instruction->allocated_type->kind == ir::TypeKind::Array ||
                source->type == nullptr ||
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
            if (variadic) {
                continue;
            }
            aliases.emplace(instruction.get(),
                            SsaAllocaAlias{source, store_instruction});
        }
    }
    return aliases;
}

// A real allocation pass for the kr232 callee-saved pool. R10 is unused by the
// current emitter and is the first general home; values may cross blocks and
// calls, which is exactly what a callee-saved home buys. The shared allocator
// supplies the liveness; this filter keeps only definitions the kr232 emitter
// can materialise and store through one word. EH functions are excluded until
// the landing-pad preservation rule is in place.
// Values whose register home would end at an elided store address. The emitter
// folds a store's GEP and reads its base at the store, after the source value
// has been materialised; the allocator would otherwise consider the base dead at
// the elided GEP and reuse its colour for that source. Excluding the base (and
// every GEP result) keeps the fallback frame/R8/R9 path, which materialises the
// base in the right order.
std::unordered_set<const ir::Value*> store_address_bases(
    const ir::Function& function) {
    std::unordered_set<const ir::Value*> protected_values;
    const auto follow_casts = [](const ir::Value* value) {
        const auto* at = dynamic_cast<const ir::Instruction*>(value);
        while (at != nullptr && at->opcode == ir::Opcode::BitCast &&
               at->operands.size() == 1) {
            at = dynamic_cast<const ir::Instruction*>(at->operands[0]);
        }
        return static_cast<const ir::Value*>(at);
    };
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode != ir::Opcode::Store ||
                instruction->operands.size() < 2) {
                continue;
            }
            const auto* address = dynamic_cast<const ir::Instruction*>(
                follow_casts(instruction->operands[1]));
            if (address == nullptr ||
                address->opcode != ir::Opcode::GetElementPtr ||
                address->operands.empty()) {
                continue;
            }
            protected_values.insert(follow_casts(address->operands[0]));
        }
    }
    return protected_values;
}

// The value a folded store reads as its base, together with every pointer cast
// on the way to it. A direct [home+offset] store is available when any value in
// this chain has a register home, so each store credits the whole chain and the
// profitability pass counts only the candidate that actually owns a home.
std::unordered_map<const ir::Value*, std::size_t> store_base_credits(
    const ir::Function& function,
    std::unordered_map<const ir::Value*, std::size_t>& use_count) {
    std::unordered_map<const ir::Value*, std::size_t> credits;
    const auto follow_casts = [](const ir::Value* value) {
        const auto* at = dynamic_cast<const ir::Instruction*>(value);
        while (at != nullptr && at->opcode == ir::Opcode::BitCast &&
               at->operands.size() == 1) {
            at = dynamic_cast<const ir::Instruction*>(at->operands[0]);
        }
        return static_cast<const ir::Value*>(at);
    };
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode != ir::Opcode::Store ||
                instruction->operands.size() < 2) {
                continue;
            }
            const auto* address = dynamic_cast<const ir::Instruction*>(
                follow_casts(instruction->operands[1]));
            if (address == nullptr ||
                address->opcode != ir::Opcode::GetElementPtr ||
                address->operands.size() < 2 ||
                dynamic_cast<const ir::ConstantInt*>(address->operands[1]) ==
                    nullptr) {
                continue;
            }
            const auto* base = address->operands[0];
            while (base != nullptr) {
                const auto* cast = dynamic_cast<const ir::Instruction*>(base);
                // A single-use pointer cast in the folded chain is elided by the
                // emitter and never defines a register; crediting it would keep a
                // value with no home and let a later store read an unset register.
                const bool elided_cast =
                    cast != nullptr && cast->opcode == ir::Opcode::BitCast &&
                    cast->operands.size() == 1 && use_count[base] <= 1;
                if (!elided_cast) {
                    ++credits[base];
                }
                if (cast == nullptr || cast->opcode != ir::Opcode::BitCast ||
                    cast->operands.size() != 1) {
                    break;
                }
                base = cast->operands[0];
            }
        }
    }
    return credits;
}

bool threaded_binary_opcode(ir::Opcode opcode) {
    switch (opcode) {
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
        return true;
    default:
        return false;
    }
}

// The fixed writes the emitter performs on the caller-saved homes, audited
// against its lowering. R3 is the second-operand scratch and R6/R7 are the
// value/address scratch, so none of them is a caller colour.
//  - Call/Invoke fill R2-R5 for integer arguments and the callee clobbers the
//    caller-saved set. The stack-argument form still calls a callee that may.
//  - Resume moves its exception operand to R2 and calls _Unwind_Resume.
//  - Ret materialises an integer result in R2; a record return copies through
//    R2, R4 and R5; a floating-point return uses F0 and leaves R2-R5 alone.
//  - An aggregate Store copies bytes with R5 as its word counter and R3/R6/R7
//    as the pointers; R4 is not written. An aggregate Load only materialises an
//    address in R6/R7.
// Every other instruction writes R2/R4/R5 only as its own allocated home, which
// the interference graph already keeps distinct from another value's live range.
bool instruction_clobbers_caller_register(const ir::Instruction& instruction,
                                          unsigned reg, bool returns_record,
                                          bool returns_float) {
    switch (instruction.opcode) {
        case ir::Opcode::Call:
        case ir::Opcode::Invoke:
        case ir::Opcode::Resume:
            return reg == 2 || reg == 4 || reg == 5;
        case ir::Opcode::Ret:
            if (instruction.operands.empty()) {
                return reg == 2;
            }
            if (returns_float) {
                return false;
            }
            if (returns_record) {
                return reg == 2 || reg == 4 || reg == 5;
            }
            return reg == 2;
        case ir::Opcode::Store: {
            if (instruction.operands.empty() ||
                instruction.operands[0] == nullptr ||
                instruction.operands[0]->type == nullptr) {
                return false;
            }
            const auto kind = instruction.operands[0]->type->kind;
            return (kind == ir::TypeKind::Struct ||
                    kind == ir::TypeKind::Union ||
                    kind == ir::TypeKind::Array) &&
                   reg == 5;
        }
        default:
            return false;
    }
}

// Where one fixed KR232 argument travels per docs/abi-kr232.md: the first four
// integer/pointer words in R2-R5 and the first four floating-point values in
// F0-F3, both allocated independently in parameter order. Every later argument
// is spilled contiguously in parameter order from FP+8: four bytes for an
// integer, pointer or hidden aggregate pointer, and eight bytes for a floating
// argument. A variadic or unprototyped call uses the all-8-byte stack form
// instead and does not consult this table.
struct Kr232FixedArgument {
    bool floating = false;
    bool in_register = false;
    unsigned register_index = 0;
    std::uint32_t stack_offset = 0;
    std::uint32_t bytes = 4;
};

std::vector<Kr232FixedArgument> classify_kr232_fixed_arguments(
    const std::vector<ir::TypePtr>& parameters) {
    std::vector<Kr232FixedArgument> result;
    result.reserve(parameters.size());
    unsigned integer_registers = 0;
    unsigned float_registers = 0;
    std::uint32_t stack_offset = 0;
    for (const auto* parameter : parameters) {
        Kr232FixedArgument argument;
        argument.floating = parameter != nullptr &&
                            parameter->kind == ir::TypeKind::Float;
        argument.bytes = argument.floating ? 8u : 4u;
        if (argument.floating) {
            if (float_registers < 4) {
                argument.in_register = true;
                argument.register_index = float_registers++;
            } else {
                argument.stack_offset = stack_offset;
                stack_offset += argument.bytes;
            }
        } else if (integer_registers < 4) {
            argument.in_register = true;
            argument.register_index = integer_registers++;
        } else {
            argument.stack_offset = stack_offset;
            stack_offset += argument.bytes;
        }
        result.push_back(argument);
    }
    return result;
}

const ir::Type* function_type_of_value(const ir::Value* value) {
    if (value == nullptr || value->type == nullptr) {
        return nullptr;
    }
    const ir::Type* type = value->type;
    if (type->kind == ir::TypeKind::Pointer) {
        type = type->element;
    }
    return type != nullptr && type->kind == ir::TypeKind::Function ? type
                                                                   : nullptr;
}

// True when a call reads `value` from its caller home before the argument setup
// can overwrite that home. Stack arguments are materialised first through
// R6/R7/F0 and write no argument register; the register arguments then fill
// R2-R5/F0-F3 in parameter order. A value read after a different argument has
// filled its register would see the wrong word even though the overwrite is
// "at the use". Variadic/unprototyped calls use the all-stack form and write no
// caller-saved integer register before the call.
bool call_reads_before_clobber(const ir::Instruction& call,
                               const ir::Value* value, unsigned reg) {
    if (call.operands.empty()) {
        return true;
    }
    const auto* callee = dynamic_cast<const ir::Function*>(call.operands[0]);
    const bool indirect = callee == nullptr;
    const ir::Type* callee_type =
        indirect ? function_type_of_value(call.operands[0])
                 : (callee->type != nullptr ? callee->type : nullptr);
    if (callee_type == nullptr || callee_type->variadic ||
        callee_type->unprototyped) {
        return true;
    }
    const auto arguments = classify_kr232_fixed_arguments(callee_type->parameters);
    bool home_overwritten = false;
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        const auto& argument = arguments[index];
        if (!argument.in_register || argument.floating) {
            continue;
        }
        if (index + 1 >= call.operands.size()) {
            break;
        }
        const ir::Value* operand = call.operands[index + 1];
        if (operand == value) {
            if (home_overwritten) {
                return false;
            }
            continue;
        }
        if (2u + argument.register_index == reg) {
            home_overwritten = true;
        }
    }
    // The callee pointer is read after all arguments are materialised.
    if (indirect && call.operands[0] == value && home_overwritten) {
        return false;
    }
    return true;
}

// Values live immediately after each instruction, over the CFG with each
// definition killing its value. This is the same liveness the shared allocator
// builds interference from; the clobber filter uses it to ask whether a value is
// live across a fixed-register write, which is exactly "some path from the
// definition to a use passes that write".
struct CallerLiveness {
    std::unordered_map<const ir::Instruction*,
                       std::unordered_set<const ir::Value*>>
        live_after;
};

CallerLiveness compute_caller_liveness(const ir::Function& function) {
    CallerLiveness liveness;
    if (function.blocks.empty()) {
        return liveness;
    }
    const auto tracked = [](const ir::Value* value) {
        if (value == nullptr || value->type == nullptr ||
            ir::is_void(value->type)) {
            return false;
        }
        return value->kind == ir::ValueKind::Parameter ||
               value->kind == ir::ValueKind::Instruction;
    };
    // The emitter fuses a single-use ICmp into the CondBr that consumes it: the
    // ICmp is not emitted and its operands are read at the branch. Liveness must
    // extend those operands to the branch so a clobber between the two cannot be
    // missed.
    std::unordered_map<const ir::Instruction*, std::vector<const ir::Value*>>
        deferred_uses;
    {
        std::unordered_map<const ir::Value*, std::size_t> use_count;
        for (const auto& block : function.blocks) {
            if (block == nullptr) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (instruction == nullptr) {
                    continue;
                }
                for (const auto* operand : instruction->operands) {
                    if (operand != nullptr) {
                        ++use_count[operand];
                    }
                }
            }
        }
        for (const auto& block : function.blocks) {
            if (block == nullptr) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (instruction == nullptr ||
                    instruction->opcode != ir::Opcode::CondBr ||
                    instruction->operands.empty()) {
                    continue;
                }
                const auto* condition = dynamic_cast<const ir::Instruction*>(
                    instruction->operands[0]);
                if (condition != nullptr &&
                    condition->opcode == ir::Opcode::ICmp &&
                    condition->operands.size() >= 2 &&
                    use_count[condition] == 1) {
                    deferred_uses.emplace(
                        instruction.get(),
                        std::vector<const ir::Value*>(
                            condition->operands.begin(),
                            condition->operands.end()));
                }
            }
        }
    }
    std::unordered_map<const ir::BasicBlock*, std::size_t> block_index;
    for (std::size_t index = 0; index < function.blocks.size(); ++index) {
        if (function.blocks[index] != nullptr) {
            block_index.emplace(function.blocks[index].get(), index);
        }
    }
    const std::size_t block_count = function.blocks.size();
    std::vector<std::unordered_set<const ir::Value*>> uses(block_count);
    std::vector<std::unordered_set<const ir::Value*>> defs(block_count);
    for (std::size_t index = 0; index < block_count; ++index) {
        const auto* block = function.blocks[index].get();
        if (block == nullptr) {
            continue;
        }
        std::unordered_set<const ir::Value*> defined_so_far;
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr) {
                continue;
            }
            for (const auto* operand : instruction->operands) {
                if (tracked(operand) &&
                    defined_so_far.count(operand) == 0) {
                    uses[index].insert(operand);
                }
            }
            const auto deferred = deferred_uses.find(instruction.get());
            if (deferred != deferred_uses.end()) {
                for (const auto* operand : deferred->second) {
                    if (tracked(operand) &&
                        defined_so_far.count(operand) == 0) {
                        uses[index].insert(operand);
                    }
                }
            }
            if (tracked(instruction.get())) {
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
            const auto* block = function.blocks[index].get();
            if (block == nullptr) {
                continue;
            }
            std::unordered_set<const ir::Value*> outgoing;
            if (const auto* terminator = block->terminator()) {
                for (const auto* successor : terminator->successors) {
                    const auto found = block_index.find(successor);
                    if (found != block_index.end()) {
                        outgoing.insert(live_in[found->second].begin(),
                                        live_in[found->second].end());
                    }
                }
            }
            auto incoming = uses[index];
            for (const auto* value : outgoing) {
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
    for (std::size_t index = 0; index < block_count; ++index) {
        const auto* block = function.blocks[index].get();
        if (block == nullptr) {
            continue;
        }
        std::unordered_set<const ir::Value*> live = live_out[index];
        for (auto iterator = block->instructions.rbegin();
             iterator != block->instructions.rend(); ++iterator) {
            const auto& instruction = *iterator;
            if (instruction == nullptr) {
                continue;
            }
            liveness.live_after.emplace(instruction.get(), live);
            if (tracked(instruction.get())) {
                live.erase(instruction.get());
            }
            for (const auto* operand : instruction->operands) {
                if (tracked(operand)) {
                    live.insert(operand);
                }
            }
            const auto deferred = deferred_uses.find(instruction.get());
            if (deferred != deferred_uses.end()) {
                for (const auto* operand : deferred->second) {
                    if (tracked(operand)) {
                        live.insert(operand);
                    }
                }
            }
        }
    }
    return liveness;
}

// What a caller-saved home needs to survive the emitter's fixed writes. An
// empty point list with `unsafe == false` means the home is safe without a
// spill. Each point is a Call whose clobbers would overwrite the home while the
// value is live: the emitter spills the home to the value's frame slot before
// that call and reloads it after. `unsafe` means a clobber that cannot be
// wrapped -- an aggregate Store's R5 copy counter, or an Invoke, Resume or Ret
// with a live value -- or a use whose argument setup overwrites the home before
// the value is read, which a spill before the setup cannot repair. The
// definition is exempt: its own lowering writes the result into the home after
// any argument setup or copy loop it performs.
struct CallerSpillAnalysis {
    std::vector<const ir::Instruction*> points;
    bool unsafe = false;
};

CallerSpillAnalysis caller_spill_analysis(const ir::Function& function,
                                          const ir::Value* value, unsigned reg,
                                          const CallerLiveness& liveness,
                                          bool returns_record,
                                          bool returns_float) {
    CallerSpillAnalysis analysis;
    const auto* definition = dynamic_cast<const ir::Instruction*>(value);
    if (definition == nullptr) {
        analysis.unsafe = true;
        return analysis;
    }
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& member : block->instructions) {
            if (member == nullptr || member.get() == definition) {
                continue;
            }
            if (!instruction_clobbers_caller_register(
                    *member, reg, returns_record, returns_float)) {
                continue;
            }
            const auto live = liveness.live_after.find(member.get());
            const bool live_after = live != liveness.live_after.end() &&
                                    live->second.count(value) != 0;
            const bool used =
                std::find(member->operands.begin(), member->operands.end(),
                          value) != member->operands.end();
            const bool call = member->opcode == ir::Opcode::Call ||
                              member->opcode == ir::Opcode::Invoke;
            if (call && used && !call_reads_before_clobber(*member, value, reg)) {
                analysis.unsafe = true;
                return analysis;
            }
            if (!live_after) {
                continue;
            }
            // Only a call is wrapped here. An aggregate Store's R5 copy counter is
            // not a call site; a value live across it stays callee/frame as before.
            // Ret and Resume have no successors, so a live-after is unexpected;
            // Invoke only occurs in EH functions, which allocate no caller homes.
            if (member->opcode != ir::Opcode::Call) {
                analysis.unsafe = true;
                return analysis;
            }
            analysis.points.push_back(member.get());
        }
    }
    return analysis;
}

std::unordered_map<const ir::Value*, std::uint32_t> allocate_kr232_values(
    const ir::Function& function, OptimizationLevel level,
    const std::unordered_map<const ir::Value*, std::uint32_t>& slots,
    std::unordered_map<const ir::Instruction*, std::vector<const ir::Value*>>&
        spill_plan) {
    std::unordered_map<const ir::Value*, std::uint32_t> kept;
    spill_plan.clear();
    const auto protected_bases = store_address_bases(function);
    // Allocation starts at -O1. Allocated source variables still write their
    // frame home (debug_home_values), so the debugger's frame-based reads stay
    // valid at every optimizing level.
    if (!optimizes(level)) {
        return kept;
    }
    bool has_eh = false;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            has_eh = has_eh || instruction->opcode == ir::Opcode::Invoke ||
                     instruction->opcode == ir::Opcode::LandingPad;
        }
    }
    if (has_eh) {
        return kept;
    }
    // R9 and R10 are the long-range callee-saved colours: the preservation
    // audit proves every generated call, far-call veneer, syscall trampoline,
    // runtime helper and EH path preserves them.
    RegisterAllocation allocation;
    std::string error;
    if (!allocate_registers(function, {8, 9, 10, 12}, allocation, error)) {
        return kept;
    }
    // Caller-saved colours: R2/R4/R5 cost no save/restore pair or frame slot, so
    // a value that can keep one across the blocks and calls on its path should
    // take it instead of a callee-saved colour. A value may cross ordinary blocks
    // and calls when no path from its definition to a use overwrites its home;
    // the clobber model below decides that per value. R3 is the second-operand
    // scratch and is not a caller-saved colour.
    RegisterAllocation caller_allocation;
    if (!allocate_registers(function, {2, 4, 5}, caller_allocation, error)) {
        return kept;
    }
    const ir::Type* return_type =
        function.type != nullptr ? function.type->return_type : nullptr;
    const bool returns_record = returns_record_value(function);
    const bool returns_float =
        return_type != nullptr && return_type->kind == ir::TypeKind::Float;
    const CallerLiveness caller_liveness = compute_caller_liveness(function);
    std::unordered_map<const ir::Value*, std::size_t> use_count;
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            for (const auto* operand_value : instruction->operands) {
                if (operand_value != nullptr) {
                    ++use_count[operand_value];
                }
            }
        }
    }
    const auto debug_sources = [&]() {
        std::unordered_set<const ir::Value*> sources;
        for (const auto& [alloca, alias] : ssa_alloca_aliases(function)) {
            (void)alloca;
            if (alias.source != nullptr) {
                sources.insert(alias.source);
            }
        }
        return sources;
    }();
    auto direct_credits = store_base_credits(function, use_count);
    // Weighted profitability. Raw instruction weights are 2 and a frame word is
    // 1: a callee-saved colour costs 2 instructions + 4 bytes (5 units), a direct
    // folded-base store saves two address instructions (4 units), a threaded
    // non-debug binary result saves one store (2 units), and reuse beyond the
    // first two uses is a small tie-breaker (1 unit). A debug source that is not
    // threaded must still write its frame home, which costs one extra store (2
    // units). A callee colour must beat its whole charge; a caller colour only
    // has to beat its own debug write-through cost, since it costs no save/frame.
    const auto benefit_of = [&](const ir::Value* value) {
        const auto* instruction = dynamic_cast<const ir::Instruction*>(value);
        if (instruction == nullptr) {
            return 0;
        }
        const bool debug = debug_sources.count(value) != 0;
        const bool threaded =
            !debug && threaded_binary_opcode(instruction->opcode);
        int benefit = static_cast<int>(direct_credits[value]) * 4 +
                      (threaded ? 2 : 0) +
                      (use_count[value] >= 3 ? 1 : 0);
        return benefit;
    };
    const auto debug_cost_of = [&](const ir::Value* value) {
        const auto* instruction = dynamic_cast<const ir::Instruction*>(value);
        if (instruction == nullptr || debug_sources.count(value) == 0) {
            return 0;
        }
        // A debug binary result threaded into its home avoids the extra
        // home-then-frame copy; every other debug value pays one store.
        return threaded_binary_opcode(instruction->opcode) ? 0 : 2;
    };
    const auto structurally_eligible = [&](const ir::Value* value) {
        const auto* instruction = dynamic_cast<const ir::Instruction*>(value);
        if (instruction == nullptr || instruction->type == nullptr ||
            instruction->type->kind == ir::TypeKind::Void ||
            instruction->opcode == ir::Opcode::Alloca ||
            instruction->opcode == ir::Opcode::Phi ||
            instruction->opcode == ir::Opcode::GetElementPtr ||
            protected_bases.count(value) != 0) {
            return false;
        }
        if (instruction->type->kind != ir::TypeKind::Integer &&
            instruction->type->kind != ir::TypeKind::Pointer) {
            return false;
        }
        return type_bytes(instruction->type) <= 4u;
    };
    // Caller-saved homes win over callee-saved ones for values that fit them:
    // R2/R4/R5 cost no save/restore pair or frame slot, so a value that would
    // otherwise take R8/R9/R10/R12 should not pay that overhead. A caller home
    // is kept without a spill when the emitter's fixed writes cannot overwrite it
    // while the value is live and every clobbering use reads the value before its
    // write; otherwise each live-across clobber is a spill/reload candidate.
    std::unordered_map<const ir::Value*, CallerSpillAnalysis> caller_analysis;
    for (const auto& [value, reg] : caller_allocation.registers) {
        if (!structurally_eligible(value) ||
            benefit_of(value) <= debug_cost_of(value)) {
            continue;
        }
        caller_analysis.emplace(
            value, caller_spill_analysis(function, value, reg, caller_liveness,
                                         returns_record, returns_float));
    }
    for (const auto& [value, reg] : caller_allocation.registers) {
        const auto analysis = caller_analysis.find(value);
        if (analysis != caller_analysis.end() && !analysis->second.unsafe &&
            analysis->second.points.empty()) {
            kept.emplace(value, reg);
        }
    }
    // Callee-saved colours are charged as a whole: a colour already used by one
    // profitable value can carry a second value cheaply, so group the candidate
    // values by register and keep the colour only when the group's net credit
    // beats its 5-unit save/restore/frame cost.
    std::array<int, 5> callee_net{};
    std::array<std::vector<const ir::Value*>, 5> callee_values;
    for (const auto& [value, reg] : allocation.registers) {
        if (reg < 8 || reg > 12 || reg == 11 || !structurally_eligible(value) ||
            kept.count(value) != 0) {
            continue;
        }
        const auto slot = static_cast<std::size_t>(reg - 8);
        callee_net[slot] += benefit_of(value) - debug_cost_of(value);
        callee_values[slot].push_back(value);
    }
    for (std::size_t slot = 0; slot < 5; ++slot) {
        if (callee_net[slot] <= 5) {
            continue;
        }
        const auto reg = static_cast<std::uint32_t>(8 + slot);
        for (const auto* value : callee_values[slot]) {
            kept.emplace(value, reg);
        }
    }
    // Spill/reload fallback. A callee colour that is the sole home of one value
    // may be replaced by a caller home with a spill/reload pair when the pair
    // costs less than the colour's 5-unit save/restore/frame charge; a colour
    // shared by several values is kept, because moving one value does not free
    // the colour. A value the baseline leaves in its frame slot is not promoted:
    // measured on the allocator corpus, the spill pair costs more instructions
    // and VM steps than the weighted credit repays, so frame-resident values
    // stay in the frame. Every other baseline home stays as the weighted model
    // chose it.
    const auto spill_cost_of = [&](const ir::Value* value,
                                   std::size_t point_count) -> int {
        const auto slot = slots.find(value);
        if (slot == slots.end()) {
            return -1;
        }
        // A non-debug value needs a store and a load at every point: two
        // instructions, 4 units. A debug-homed value already writes its frame
        // slot at the definition and no other value shares that slot over its
        // live range, so only the reload is needed: one instruction, 2 units. A
        // slot beyond the 128-byte displacement reaches each access through R7
        // with two extra instructions: +4 units per access, so a deep store and
        // load pair is 12 units and a deep reload is 6.
        const bool deep = (4u + 4u * slot->second) > 128u;
        const bool debug_home = debug_sources.count(value) != 0;
        const int per_point = debug_home ? (deep ? 6 : 2) : (deep ? 12 : 4);
        return static_cast<int>(point_count) * per_point;
    };
    std::vector<std::pair<const ir::Value*, std::vector<const ir::Instruction*>>>
        spilled;
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr) {
                continue;
            }
            const auto analysis = caller_analysis.find(instruction.get());
            if (analysis == caller_analysis.end() ||
                analysis->second.unsafe ||
                analysis->second.points.empty()) {
                continue;
            }
            const auto caller_reg =
                caller_allocation.registers.find(instruction.get());
            if (caller_reg == caller_allocation.registers.end()) {
                continue;
            }
            const int spill_cost = spill_cost_of(
                instruction.get(), analysis->second.points.size());
            if (spill_cost < 0 ||
                benefit_of(instruction.get()) - debug_cost_of(instruction.get()) <=
                    spill_cost) {
                continue;
            }
            const auto held = kept.find(instruction.get());
            if (held == kept.end()) {
                // A frame-resident value stays in the frame; see the note above.
                continue;
            }
            // The baseline kept it only as a callee home (a caller-safe home has
            // no spill points). Moving it is a win only if it is the colour's
            // sole value and the spill pair undercuts the charge.
            const std::uint32_t reg = held->second;
            if (reg < 8 || reg > 12 || reg == 11) {
                continue;
            }
            const auto slot = static_cast<std::size_t>(reg - 8);
            if (callee_values[slot].size() != 1 || spill_cost >= 5) {
                continue;
            }
            held->second = caller_reg->second;
            spilled.emplace_back(instruction.get(), analysis->second.points);
        }
    }
    for (const auto& [value, points] : spilled) {
        for (const auto* point : points) {
            spill_plan[point].push_back(value);
        }
    }
    // A value that only rides an already-paid callee colour (benefit no greater
    // than its debug cost) can overwrite a store base's home between the GEP and
    // the store. When the address could otherwise fold to `[base+offset]`, drop
    // that hitchhiker's home so the base stays valid; the value then uses its
    // frame slot/scratch and the store keeps the direct address.
    std::unordered_map<const ir::Value*, std::size_t> all_uses = use_count;
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first != nullptr) {
                    ++all_uses[incoming.first];
                }
            }
        }
    }
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (std::size_t index = 1; index < block->instructions.size();
             ++index) {
            const auto& instruction = block->instructions[index];
            if (instruction == nullptr ||
                instruction->opcode != ir::Opcode::Store ||
                instruction->operands.size() < 2) {
                continue;
            }
            const auto* type = instruction->operands[0] != nullptr
                                   ? instruction->operands[0]->type
                                   : nullptr;
            if (!type || type->kind == ir::TypeKind::Float ||
                type->kind == ir::TypeKind::Struct ||
                type->kind == ir::TypeKind::Union ||
                type->kind == ir::TypeKind::Array) {
                continue;
            }
            const auto* gep = dynamic_cast<const ir::Instruction*>(
                instruction->operands[1]);
            if (gep == nullptr || gep->opcode != ir::Opcode::GetElementPtr ||
                all_uses[gep] != 1u || !constant_gep_offset(gep)) {
                continue;
            }
            std::size_t gep_index = block->instructions.size();
            for (std::size_t position = index; position-- > 0;) {
                if (block->instructions[position].get() == gep) {
                    gep_index = position;
                    break;
                }
            }
            if (gep_index == block->instructions.size() ||
                index == gep_index + 1) {
                continue;
            }
            const auto base_home = kept.find(gep->operands[0]);
            if (base_home == kept.end()) {
                continue;
            }
            const unsigned home = base_home->second;
            for (std::size_t position = gep_index + 1; position < index;
                 ++position) {
                const auto& member = block->instructions[position];
                if (member == nullptr) {
                    continue;
                }
                const auto found = kept.find(member.get());
                if (found == kept.end() || found->second != home ||
                    benefit_of(member.get()) > debug_cost_of(member.get())) {
                    continue;
                }
                kept.erase(found);
            }
        }
    }
    return kept;
}

// The frame layout of one function: the slot every parameter, value and alloca
// lives in, the destinations a record-returning call copies into, the coalesced
// stores the body must not repeat, the reserved EH scratch, and the ENTER size.
// The emitter and `frame_bytes()` both read this one computation, so the frame
// reported to the inliner and to `--dump-stats` is exactly the frame the emitted
// `enter` allocates. Two layout paths that were computed separately drifted: the
// reporter omitted the parameter and return-pointer slots, and its `+4` for the
// saved frame appeared on a frame ENTER does not allocate.
struct FunctionFrameLayout {
    std::unordered_map<const ir::Value*, std::uint32_t> slots;
    std::unordered_map<const ir::Value*, std::uint32_t> aggregate_destination;
    std::unordered_set<const ir::Instruction*> coalesced_stores;
    std::uint32_t return_pointer_slot = 0;
    std::uint32_t eh_scratch_slot = 0;
    std::unordered_map<const ir::Value*, std::uint32_t> registers;
    std::unordered_set<const ir::Value*> debug_home_values;
    // Caller-homed values the emitter stores to their frame slot before a
    // clobbering instruction and reloads after it, keyed by that instruction.
    std::unordered_map<const ir::Instruction*, std::vector<const ir::Value*>>
        caller_spills;
    // Call results that already arrive in R2 and are read there by a pointer
    // identity cast; the emitter skips the R6 hop for these calls.
    std::unordered_set<const ir::Instruction*> call_results_in_r2;
    // R8..R12 indexed by register-8 (R11 is flags and never set); only the
    // registers set in this mask are callee-saved homes needing a save slot.
    std::array<std::uint32_t, 5> saved_register_slots{};
    std::uint32_t saved_register_mask = 0;
    std::uint32_t frame = 0;
    bool returns_record = false;
};

// Coalesce pointer identity copies and place a call result directly in R2 when
// its single consumer is a pointer identity cast and the result is not live
// across a call or over another R2 home. `caller_spills` values keep their
// allocated homes: the spill plan names those registers. EH functions keep the
// conservative allocation because landing pads are entered outside the text
// CFG.
void coalesce_pointer_homes(const ir::Function& function,
                            FunctionFrameLayout& layout) {
    std::unordered_map<const ir::Value*, std::vector<const ir::Instruction*>>
        uses;
    std::unordered_set<const ir::Value*> incoming_used;
    bool eh_function = false;
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (instruction == nullptr) {
                continue;
            }
            eh_function =
                eh_function ||
                instruction->opcode == ir::Opcode::Invoke ||
                instruction->opcode == ir::Opcode::LandingPad;
            for (const auto* operand : instruction->operands) {
                if (operand != nullptr) {
                    uses[operand].push_back(instruction.get());
                }
            }
            for (const auto& incoming : instruction->incoming) {
                if (incoming.first != nullptr) {
                    incoming_used.insert(incoming.first);
                }
            }
        }
    }
    if (eh_function) {
        return;
    }
    std::unordered_set<const ir::Value*> spilled_values;
    for (const auto& [point, values] : layout.caller_spills) {
        (void)point;
        for (const auto* value : values) {
            spilled_values.insert(value);
        }
    }
    const CallerLiveness liveness = compute_caller_liveness(function);
    const auto live_after_contains = [&](const ir::Instruction* at,
                                         const ir::Value* value) {
        const auto found = liveness.live_after.find(at);
        return found != liveness.live_after.end() &&
               found->second.count(value) != 0;
    };
    const auto used_by = [&](const ir::Instruction* instruction,
                             const ir::Value* value) {
        if (instruction == nullptr || value == nullptr) {
            return false;
        }
        if (std::find(instruction->operands.begin(),
                      instruction->operands.end(),
                      value) != instruction->operands.end()) {
            return true;
        }
        for (const auto& incoming : instruction->incoming) {
            if (incoming.first == value) {
                return true;
            }
        }
        return false;
    };
    const auto instruction_of = [](const ir::Value* value) {
        return dynamic_cast<const ir::Instruction*>(value);
    };

    // A call result that a pointer identity cast consumes can stay in R2: the
    // ABI already returned it there, so there is no move at all. The cast and
    // every use of it read R2; the checks below reject any point where another
    // R2 home or a call/return would overwrite it.
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            const auto* call = instruction.get();
            if (call == nullptr || call->opcode != ir::Opcode::Call ||
                call->type == nullptr) {
                continue;
            }
            const auto kind = call->type->kind;
            if (kind == ir::TypeKind::Void ||
                kind == ir::TypeKind::Float ||
                kind == ir::TypeKind::Struct ||
                kind == ir::TypeKind::Union ||
                kind == ir::TypeKind::Array) {
                continue;
            }
            if (spilled_values.count(call) != 0) {
                continue;
            }
            const auto call_uses = uses.find(call);
            if (call_uses == uses.end() || call_uses->second.size() != 1) {
                continue;
            }
            const auto* first = call_uses->second.front();
            if (first == nullptr || !is_pointer_identity_cast(first) ||
                incoming_used.count(call) != 0 ||
                incoming_used.count(first) != 0 ||
                spilled_values.count(first) != 0) {
                continue;
            }
            // Every pointer identity cast reachable from the first one reads
            // the same bits. Keeping them all in R2 means the call result never
            // leaves R2 and no chain member needs a copy home; casts with an
            // incoming edge or a spill plan are left alone.
            std::unordered_set<const ir::Value*> group{call, first};
            std::vector<const ir::Value*> pending{first};
            while (!pending.empty()) {
                const auto* current = pending.back();
                pending.pop_back();
                const auto current_uses = uses.find(current);
                if (current_uses == uses.end()) {
                    continue;
                }
                for (const auto* use : current_uses->second) {
                    if (use == nullptr || !is_pointer_identity_cast(use) ||
                        incoming_used.count(use) != 0 ||
                        spilled_values.count(use) != 0) {
                        continue;
                    }
                    if (group.insert(use).second) {
                        pending.push_back(use);
                    }
                }
            }
            bool safe = true;
            for (const auto& check_block : function.blocks) {
                if (!safe) {
                    break;
                }
                if (check_block == nullptr) {
                    continue;
                }
                for (const auto& check : check_block->instructions) {
                    if (check == nullptr) {
                        continue;
                    }
                    const auto* at = check.get();
                    const auto live = liveness.live_after.find(at);
                    bool group_after = false;
                    if (live != liveness.live_after.end()) {
                        for (const auto* value : live->second) {
                            if (group.count(value) != 0) {
                                group_after = true;
                                break;
                            }
                        }
                    }
                    bool group_used = false;
                    for (const auto* value : group) {
                        if (used_by(at, value)) {
                            group_used = true;
                            break;
                        }
                    }
                    const bool group_defined = group.count(at) != 0;
                    if (!group_after && !group_used && !group_defined) {
                        continue;
                    }
                    // R2 is clobbered by a call, resume, or return while the
                    // result still has to survive. A use as a call argument is
                    // allowed when the argument setup reads R2 before the call.
                    if (group_after && at != call &&
                        (at->opcode == ir::Opcode::Call ||
                         at->opcode == ir::Opcode::Invoke ||
                         at->opcode == ir::Opcode::Resume)) {
                        safe = false;
                        break;
                    }
                    if (at->opcode == ir::Opcode::Ret) {
                        bool returned = false;
                        for (const auto* value : group) {
                            if (used_by(at, value)) {
                                returned = true;
                                break;
                            }
                        }
                        if (!returned && group_after) {
                            safe = false;
                            break;
                        }
                    }
                    if (at->opcode == ir::Opcode::Call && at != call &&
                        group_used) {
                        for (const auto* operand : at->operands) {
                            if (group.count(operand) != 0 &&
                                !call_reads_before_clobber(*at, operand, 2)) {
                                safe = false;
                                break;
                            }
                        }
                        if (!safe) {
                            break;
                        }
                    }
                    // Another value homed in R2 must not be live in the same
                    // interval. The defining call may overwrite an R2 argument
                    // that is dead after it: that value is read before the
                    // return overwrites R2.
                    for (const auto& [value, reg] : layout.registers) {
                        if (reg != 2 || group.count(value) != 0) {
                            continue;
                        }
                        bool value_after = false;
                        if (live != liveness.live_after.end()) {
                            for (const auto* live_value : live->second) {
                                if (live_value == value) {
                                    value_after = true;
                                    break;
                                }
                            }
                        }
                        const bool value_used = used_by(at, value);
                        const bool value_defined =
                            instruction_of(value) == at;
                        if (at == call) {
                            if (value_after) {
                                safe = false;
                                break;
                            }
                            continue;
                        }
                        if ((group_after || group_used || group_defined) &&
                            (value_after || value_used || value_defined)) {
                            safe = false;
                            break;
                        }
                    }
                    if (!safe) {
                        break;
                    }
                }
            }
            if (!safe) {
                continue;
            }
            for (const auto* member : group) {
                layout.registers[member] = 2;
            }
            layout.call_results_in_r2.insert(call);
        }
    }

    // A pointer identity cast whose operand already has a home can read that
    // home directly, provided the operand is live after every use of the cast,
    // so no other value can take its colour before the cast's last use. This
    // removes duplicate homes along `bitcast` chains (the member-base and node
    // homes in `push_back`) without moving any use.
    for (const auto& block : function.blocks) {
        if (block == nullptr) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            const auto* cast = instruction.get();
            if (!is_pointer_identity_cast(cast) ||
                incoming_used.count(cast) != 0 ||
                spilled_values.count(cast) != 0) {
                continue;
            }
            const auto cast_uses = uses.find(cast);
            if (cast_uses == uses.end() || cast_uses->second.empty()) {
                continue;
            }
            const ir::Value* source = cast->operands[0];
            const auto source_home = layout.registers.find(source);
            if (source_home == layout.registers.end()) {
                continue;
            }
            bool safe = true;
            for (const auto* use : cast_uses->second) {
                if (!live_after_contains(use, source)) {
                    safe = false;
                    break;
                }
                // Replacing the cast with the source home must not introduce a
                // call-argument read after an earlier argument has overwritten
                // that caller-saved home.
                if (use != nullptr && use->opcode == ir::Opcode::Call &&
                    (source_home->second == 2 || source_home->second == 4 ||
                     source_home->second == 5) &&
                    !call_reads_before_clobber(*use, cast,
                                               source_home->second)) {
                    safe = false;
                    break;
                }
            }
            if (!safe) {
                continue;
            }
            layout.registers[cast] = source_home->second;
        }
    }
}

FunctionFrameLayout layout_function(const ir::Function& function,
                                   OptimizationLevel level) {
    FunctionFrameLayout layout;
    // An f64 takes two slots and starts on an eight-byte boundary, so adjacent
    // doubles cannot overlap.
    const auto slots_for = [](const ir::Type* type) -> std::uint32_t {
        return type != nullptr && type->kind == ir::TypeKind::Float &&
                       (type->bits + 7u) / 8u >= 8u
                   ? 2u
                   : 1u;
    };
    // Slot 0 is left unused when the function holds an eight-byte value: a
    // double stored at FP-4 would cover FP+3 and overwrite the saved frame
    // pointer that ENTER writes at [FP]. Starting at one puts the first slot at
    // FP-8, so such a value spans FP-8..FP-1 and never reaches it. A function
    // with only four-byte values keeps frame 0 for an empty body.
    bool holds_eight_bytes = false;
    for (const auto& parameter : function.parameters) {
        holds_eight_bytes = holds_eight_bytes || type_bytes(parameter->type) > 4u;
    }
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode == ir::Opcode::Alloca &&
                type_bytes(instruction->allocated_type) > 4u) {
                holds_eight_bytes = true;
            }
        }
    }
    std::uint32_t next_slot = holds_eight_bytes ? 1u : 0u;
    // A function that returns a record receives its destination in R6.
    layout.returns_record = returns_record_value(function);
    bool return_pointer_low = false;
    bool first_parameter_low = false;
    if (holds_eight_bytes && layout.returns_record) {
        // Slot 0 is safe for a four-byte value even beside a double: it covers
        // FP-4..FP-1, below the saved frame pointer.
        layout.return_pointer_slot = 0;
        return_pointer_low = true;
        next_slot = 1;
    } else if (holds_eight_bytes && !function.parameters.empty() &&
               slots_for(function.parameters.front()->type) == 1u) {
        layout.slots.emplace(function.parameters.front().get(), 0);
        first_parameter_low = true;
        next_slot = 1;
    }
    if (layout.returns_record && !return_pointer_low) {
        layout.return_pointer_slot = next_slot++;
    }
    // Parameters live below ordinary values so a large function does not need an
    // address pair for every argument access.
    for (std::size_t parameter_index = 0;
         parameter_index < function.parameters.size(); ++parameter_index) {
        const auto& parameter = function.parameters[parameter_index];
        if (first_parameter_low && parameter_index == 0) {
            continue;
        }
        const std::uint32_t slots = slots_for(parameter->type);
        if (slots == 2u && (next_slot % 2u) != 0u) {
            ++next_slot;
        }
        layout.slots.emplace(parameter.get(), next_slot);
        next_slot += slots;
    }
    const auto parameter_aliases = parameter_alloca_aliases(function);
    for (const auto& [alloca, alias] : parameter_aliases) {
        if (alias.store != nullptr) {
            layout.coalesced_stores.insert(alias.store);
        }
        const auto source_slot = layout.slots.find(alias.source);
        if (source_slot != layout.slots.end()) {
            layout.slots[alloca] = source_slot->second;
        }
    }
    const auto plan = plan_one_word_value_slots(function, next_slot);
    for (const auto& [instruction, slot] : plan.slots) {
        layout.slots.emplace(instruction, slot);
    }
    next_slot = plan.next_slot;
    // A store-only SSA alloca owns no storage of its own: it aliases the colour
    // slot of the value its single store initialises. The detector ran the same
    // plan the layout uses, so the removed word and the debug record's new home
    // agree between the frame size, the body and the `.debug_var` offset.
    const auto ssa_aliases = ssa_alloca_aliases(function);
    for (const auto& [alloca, alias] : ssa_aliases) {
        if (alias.source != nullptr) {
            layout.debug_home_values.insert(alias.source);
        }
        if (alias.store != nullptr) {
            layout.coalesced_stores.insert(alias.store);
        }
        const auto source_slot = plan.slots.find(alias.source);
        if (source_slot != plan.slots.end()) {
            layout.slots[alloca] = source_slot->second;
        }
    }
    for (const auto& entity : slots_by_frequency(function)) {
        if (entity.instruction->opcode == ir::Opcode::Alloca ||
            !takes_two_slots(entity.instruction->type)) {
            continue;
        }
        if ((next_slot % 2u) != 0u) {
            ++next_slot;
        }
        layout.slots.emplace(entity.instruction, next_slot);
        next_slot += 2u;
    }
    // A call that returns a record needs somewhere to put it: the callee copies
    // into a destination the caller names. Those destinations get their own frame
    // space, recorded per call.
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (is_call_opcode(instruction->opcode) && instruction->type != nullptr &&
                (instruction->type->kind == ir::TypeKind::Struct ||
                 instruction->type->kind == ir::TypeKind::Union ||
                 instruction->type->kind == ir::TypeKind::Array)) {
                layout.aggregate_destination.emplace(instruction.get(), next_slot);
                next_slot += align_frame(type_bytes(instruction->type)) / 4u;
            }
        }
    }
    // Alloca storage sits above the scalar slots. Arrays and records are less
    // frequently touched than parameters and SSA values, and keeping the scalar
    // slots low avoids an address pair for every scalar access. The assignment
    // overwrites the slot the operand scan gave the alloca's pointer value: with
    // `emplace` that entry made the reservation a no-op, so a large local shared a
    // slot with a scalar local and the two overwrote each other (stng's Game/Ship
    // frame).
    for (const auto& block : function.blocks) {
        for (const auto& instruction : block->instructions) {
            if (instruction->opcode == ir::Opcode::Alloca) {
                if (parameter_aliases.count(instruction.get()) != 0 ||
                    ssa_aliases.count(instruction.get()) != 0) {
                    continue;
                }
                layout.slots[instruction.get()] = next_slot;
                next_slot += std::max<std::uint32_t>(
                    1u, align_frame(type_bytes(instruction->allocated_type)) / 4u);
            }
        }
    }
    // The landing pad copies the exception object and its typeinfo into an
    // 8-byte EH scratch (two words). It is the last thing the frame reserves, and
    // the pad's pointer is the lower of the two words, so a GEP +0 / +4 reads the
    // object and then the typeinfo. A function without a pad keeps its frame
    // unchanged (ADR 0065).
    if (has_landing_pad(function)) {
        layout.eh_scratch_slot = next_slot;
        next_slot += 2u;
    }
    layout.registers = allocate_kr232_values(
        function, level, layout.slots, layout.caller_spills);
    coalesce_pointer_homes(function, layout);
    for (const auto& [value, reg] : layout.registers) {
        (void)value;
        if (reg >= 8 && reg <= 12 && reg != 11) {
            layout.saved_register_mask |= 1u << (reg - 8);
        }
    }
    if (has_landing_pad(function)) {
        // The unwinder uses R8/R9 and jumps to the pad with R10; the function
        // owns the pad and must return its caller's callee-saved values.
        layout.saved_register_mask |= 1u << 0;
        layout.saved_register_mask |= 1u << 1;
        layout.saved_register_mask |= 1u << 2;
        layout.saved_register_mask |= 1u << 4;
    }
    for (std::uint32_t reg = 8; reg <= 12; ++reg) {
        if (reg != 11 && (layout.saved_register_mask & (1u << (reg - 8))) != 0) {
            layout.saved_register_slots[reg - 8] = next_slot++;
        }
    }
    layout.frame = align_frame(next_slot * 4u);
    return layout;
}

}  // namespace

Kr232Backend::Kr232Backend(const ir::Module& module, const target::TargetProfile& profile,
                           OptimizationLevel level)
    : module_(module), level_(level) {
    // The factory passes the target profile to every backend; this one takes its
    // widths from constants, so the parameter is part of the contract and nothing
    // more. Keeping a field for it was dead weight.
    (void)profile;
}

std::uint32_t Kr232Backend::frame_bytes(const ir::Function& function) const {
    // The emitted layout is the authority. `layout_function` is the same
    // computation `emit` uses for its `enter #N`, so a caller here gets the frame
    // the image actually allocates, parameter and return-pointer slots included,
    // and the saved frame pointer word excluded (ENTER allocates from [FP] down,
    // it does not reserve [FP] itself). A declaration has no emitted body and so
    // no frame.
    if (function.declaration) {
        return 0;
    }
    return layout_function(function, level_).frame;
}

std::uint32_t Kr232Backend::inline_slot_bytes(
    const ir::Instruction& instruction) const {
    // A cloned ordinary value takes one four-byte slot of the caller's frame. An
    // eight-byte value takes two slots aligned to an even slot, so a slot of slack
    // is charged on top; an alloca takes its rounded size. The total is an upper
    // bound on the frame the layout can add.
    std::uint32_t size = 0;
    if (instruction.opcode == ir::Opcode::Alloca) {
        size = type_bytes(instruction.allocated_type);
    } else if (instruction.type &&
               instruction.type->kind != ir::TypeKind::Void) {
        size = type_bytes(instruction.type);
    }
    if (size <= 4u) {
        return 4u;
    }
    return align_frame(size) + 4u;
}

namespace {

// A floating-point constant's label is its IEEE-754 bit pattern in hex. It used to
// be std::hash<double>, which is implementation-defined: the same source produced
// different labels under MSVC and libstdc++, so an image was not reproducible
// across hosts.
std::uint64_t fp_bits(double value) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

std::string fp_label(double value) {
    std::ostringstream label;
    label << ".Lfp" << std::hex << fp_bits(value);
    return label.str();
}

}  // namespace

namespace {

std::string_view trim_text(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

bool parse_register(std::string_view text, unsigned& reg) {
    text = trim_text(text);
    if (text.size() < 2 || text.front() != 'r') {
        return false;
    }
    unsigned value = 0;
    for (std::size_t index = 1; index < text.size(); ++index) {
        if (text[index] < '0' || text[index] > '9') {
            return false;
        }
        value = value * 10 + static_cast<unsigned>(text[index] - '0');
    }
    if (value >= 16) {
        return false;
    }
    reg = value;
    return true;
}

bool parse_frame_slot(std::string_view text, int& slot) {
    text = trim_text(text);
    if (text.size() < 6 || text.front() != '[' || text.back() != ']' ||
        text.substr(1, 4) != "r13-") {
        return false;
    }
    int value = 0;
    const auto body = text.substr(5, text.size() - 6);
    if (body.empty()) {
        return false;
    }
    for (const char character : body) {
        if (character < '0' || character > '9') {
            return false;
        }
        value = value * 10 + (character - '0');
    }
    slot = -value;
    return true;
}

bool is_branch(std::string_view mnemonic) {
    return mnemonic == "bra" || mnemonic == "jmp" || mnemonic == "beq" ||
           mnemonic == "bne" || mnemonic == "blt" || mnemonic == "bgt" ||
           mnemonic == "ble" || mnemonic == "bge" || mnemonic == "bcs" ||
           mnemonic == "bcc";
}

bool writes_register(std::string_view mnemonic) {
    return mnemonic == "mov" || mnemonic == "ld" || mnemonic == "ldbu" ||
           mnemonic == "ldbs" || mnemonic == "ldhu" || mnemonic == "ldhs" ||
           mnemonic == "add" || mnemonic == "sub" || mnemonic == "mul" ||
           mnemonic == "div" || mnemonic == "mod" || mnemonic == "and" ||
           mnemonic == "or" || mnemonic == "xor" || mnemonic == "shl" ||
           mnemonic == "shr" || mnemonic == "sar" || mnemonic == "neg" ||
           mnemonic == "not" || mnemonic == "pop";
}

struct TextInstruction {
    std::string mnemonic;
    std::vector<std::string> operands;
};

bool parse_text_instruction(std::string_view line, TextInstruction& out) {
    line = trim_text(line);
    const auto comment = line.find(';');
    if (comment != std::string_view::npos) {
        line = trim_text(line.substr(0, comment));
    }
    if (line.empty() || line.front() == '.' || line.front() == '#' ||
        line.back() == ':') {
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
        const auto operand = trim_text(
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

bool parse_positive_immediate(std::string_view text, unsigned& value) {
    text = trim_text(text);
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

bool parse_base_indirect(std::string_view operand, unsigned& base) {
    operand = trim_text(operand);
    if (operand.size() < 3 || operand.front() != '[' ||
        operand.back() != ']') {
        return false;
    }
    return parse_register(operand.substr(1, operand.size() - 2), base);
}

struct TextMemoryAccess {
    bool load = false;
    std::string mnemonic;
    unsigned data = 0;
    unsigned base = 0;
    unsigned size = 0;
};

bool parse_text_memory_access(const TextInstruction& instruction,
                              TextMemoryAccess& out) {
    if (instruction.operands.size() != 2) {
        return false;
    }
    out.mnemonic = instruction.mnemonic;
    if (instruction.mnemonic == "ld" || instruction.mnemonic == "ldbu" ||
        instruction.mnemonic == "ldbs") {
        out.load = true;
        out.size = instruction.mnemonic == "ld" ? 4u : 1u;
        return parse_register(instruction.operands[0], out.data) &&
               parse_base_indirect(instruction.operands[1], out.base);
    }
    if (instruction.mnemonic == "st" || instruction.mnemonic == "stb") {
        out.load = false;
        out.size = instruction.mnemonic == "st" ? 4u : 1u;
        return parse_base_indirect(instruction.operands[0], out.base) &&
               parse_register(instruction.operands[1], out.data);
    }
    return false;
}

bool parse_base_update(std::string_view line, bool& subtract,
                       unsigned& base, unsigned& amount) {
    TextInstruction instruction;
    if (!parse_text_instruction(line, instruction) ||
        (instruction.mnemonic != "add" && instruction.mnemonic != "sub") ||
        instruction.operands.size() != 2 ||
        !parse_register(instruction.operands[0], base) ||
        !parse_positive_immediate(instruction.operands[1], amount)) {
        return false;
    }
    subtract = instruction.mnemonic == "sub";
    return true;
}

bool is_conditional_branch_name(std::string_view mnemonic) {
    if (mnemonic.size() != 3 || mnemonic.front() != 'b') {
        return false;
    }
    static constexpr std::string_view kConditions[] = {
        "eq", "ne", "cs", "cc", "mi", "pl", "vs",
        "vc", "hi", "ls", "ge", "lt", "gt", "le"};
    for (const auto condition : kConditions) {
        if (mnemonic.substr(1) == condition) {
            return true;
        }
    }
    return false;
}

bool is_setcc_name(std::string_view mnemonic) {
    if (mnemonic.size() != 5 || mnemonic.rfind("set", 0) != 0) {
        return false;
    }
    static constexpr std::string_view kConditions[] = {
        "eq", "ne", "cs", "cc", "mi", "pl", "vs",
        "vc", "hi", "ls", "ge", "lt", "gt", "le"};
    for (const auto condition : kConditions) {
        if (mnemonic.substr(3) == condition) {
            return true;
        }
    }
    return false;
}

bool reads_flags(std::string_view mnemonic) {
    return is_conditional_branch_name(mnemonic) || is_setcc_name(mnemonic) ||
           mnemonic == "addc" || mnemonic == "subb";
}

bool writes_flags(std::string_view mnemonic) {
    return mnemonic == "sxtb" || mnemonic == "sxth" || mnemonic == "add" ||
           mnemonic == "addc" || mnemonic == "sub" || mnemonic == "subb" ||
           mnemonic == "cmp" || mnemonic == "inc" || mnemonic == "dec" ||
           mnemonic == "neg" || mnemonic == "and" || mnemonic == "or" ||
           mnemonic == "xor" || mnemonic == "not" || mnemonic == "mul" ||
           mnemonic == "mulh" || mnemonic == "div" || mnemonic == "divs" ||
           mnemonic == "shl" || mnemonic == "shr" || mnemonic == "sar";
}

bool flags_are_dead_after(const std::vector<std::string>& lines,
                          std::size_t update_line) {
    for (std::size_t index = update_line + 1; index < lines.size(); ++index) {
        auto text = trim_text(lines[index]);
        const auto comment = text.find(';');
        if (comment != std::string_view::npos) {
            text = trim_text(text.substr(0, comment));
        }
        if (text.empty() || text.back() == ':' || text.front() == '.') {
            continue;
        }
        TextInstruction instruction;
        if (!parse_text_instruction(text, instruction)) {
            return false;
        }
        if (instruction.mnemonic == "call" || is_branch(instruction.mnemonic)) {
            return false;
        }
        if (instruction.mnemonic == "ret" || instruction.mnemonic == "halt") {
            return true;
        }
        if (reads_flags(instruction.mnemonic)) {
            return false;
        }
        if (writes_flags(instruction.mnemonic)) {
            return true;
        }
    }
    return true;
}

std::string auto_increment_memory_line(const TextMemoryAccess& access,
                                       bool decrement) {
    const std::string base = "r" + std::to_string(access.base);
    const std::string data = "r" + std::to_string(access.data);
    if (access.load) {
        return "  " + access.mnemonic + " " + data + ", " +
               (decrement ? "-[" : "[") + base + "]" +
               (decrement ? "" : "+");
    }
    return "  " + access.mnemonic + " " + (decrement ? "-[" : "[") + base +
           "]" + (decrement ? "" : "+") + ", " + data;
}

// Fuse a same-line base update with a zero-displacement load/store. The
// explicit add/sub and its flags are removed, so the pass refuses patterns
// crossing labels/debug directives, reading the update's flags, or using a
// register that the compact auto-increment forms cannot encode. Only
// ld/ldbu/ldbs/st/stb have those forms; halfword accesses are left alone.
std::string fold_auto_increment_addresses_impl(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto next_instruction = [&](std::size_t start) {
        for (std::size_t index = start; index < lines.size(); ++index) {
            auto text = trim_text(lines[index]);
            const auto comment = text.find(';');
            if (comment != std::string_view::npos) {
                text = trim_text(text.substr(0, comment));
            }
            if (text.empty()) {
                continue;
            }
            return index;
        }
        return lines.size();
    };
    std::vector<bool> removed(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        if (removed[index] || !replacements[index].empty()) {
            continue;
        }
        TextInstruction instruction;
        if (!parse_text_instruction(lines[index], instruction)) {
            continue;
        }
        TextMemoryAccess access;
        const bool memory = parse_text_memory_access(instruction, access);
        if (memory && access.base != 7 && access.base != 13 &&
            access.base != access.data) {
            const std::size_t update = next_instruction(index + 1);
            if (update < lines.size()) {
                bool subtract = false;
                unsigned base = 0;
                unsigned amount = 0;
                if (parse_base_update(lines[update], subtract, base, amount) &&
                    !subtract && base == access.base &&
                    amount == access.size &&
                    flags_are_dead_after(lines, update)) {
                    replacements[index] = auto_increment_memory_line(access, false);
                    removed[update] = true;
                    continue;
                }
            }
        }
        if (instruction.mnemonic == "sub") {
            bool subtract = false;
            unsigned base = 0;
            unsigned amount = 0;
            if (parse_base_update(lines[index], subtract, base, amount) &&
                subtract && base != 7 && base != 13) {
                const std::size_t access_line = next_instruction(index + 1);
                if (access_line < lines.size()) {
                    TextInstruction memory_instruction;
                    TextMemoryAccess memory_access;
                    if (parse_text_instruction(lines[access_line],
                                               memory_instruction) &&
                        parse_text_memory_access(memory_instruction,
                                                 memory_access) &&
                        memory_access.base == base &&
                        memory_access.data != base &&
                        amount == memory_access.size &&
                        flags_are_dead_after(lines, access_line)) {
                        replacements[access_line] =
                            auto_increment_memory_line(memory_access, true);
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

// Replaces a frame load with the register that last stored the slot. The pass
// is conservative: labels, branches, calls and any store through an unknown
// pointer forget every fact. A register is valid only until something writes it.
std::string forward_frame_loads(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::string result;
    std::unordered_map<int, int> slot_register;
    bool register_valid[16] = {};
    int value_ids[16] = {};
    int next_value = 1;
    const auto forget_all = [&]() {
        slot_register.clear();
        for (std::size_t index = 0; index < 16; ++index) {
            register_valid[index] = false;
            value_ids[index] = next_value++;
        }
    };
    const auto forget_register = [&](unsigned reg) {
        register_valid[reg] = false;
        value_ids[reg] = next_value++;
        for (auto entry = slot_register.begin(); entry != slot_register.end();) {
            if (entry->second == static_cast<int>(reg)) {
                entry = slot_register.erase(entry);
            } else {
                ++entry;
            }
        }
    };
    forget_all();
    while (std::getline(input, line)) {
        const auto text = trim_text(line);
        if (text.empty() || text.front() == ';') {
            result += line;
            result += '\n';
            continue;
        }
        if (text.back() == ':') {
            // `.Ldbg` only names a source line; a real label can be a target.
            if (text.rfind(".Ldbg.", 0) != 0) {
                forget_all();
            }
            result += line;
            result += '\n';
            continue;
        }
        const auto space = text.find_first_of(" \t");
        const auto mnemonic =
            space == std::string_view::npos ? text : text.substr(0, space);
        if (mnemonic == "st" || mnemonic == "stb" || mnemonic == "stw") {
            const auto open = text.find('[');
            const auto close = text.find(']');
            const auto comma = text.find(',', close == std::string_view::npos ? 0 : close);
            if (open != std::string_view::npos && close != std::string_view::npos &&
                comma != std::string_view::npos) {
                int slot = 0;
                unsigned source = 0;
                if (parse_frame_slot(text.substr(open, close - open + 1), slot) &&
                    parse_register(text.substr(comma + 1), source)) {
                    slot_register[-slot] = static_cast<int>(source);
                    register_valid[source] = true;
                } else {
                    forget_all();
                }
            } else {
                forget_all();
            }
            result += line;
            result += '\n';
            continue;
        }
        if (mnemonic == "ld" || mnemonic == "ldbu" || mnemonic == "ldbs" ||
            mnemonic == "ldhu" || mnemonic == "ldhs") {
            const auto comma = text.find(',');
            unsigned destination = 0;
            int slot = 0;
            if (comma != std::string_view::npos &&
                parse_register(text.substr(mnemonic.size(), comma - mnemonic.size()),
                               destination) &&
                parse_frame_slot(text.substr(comma + 1), slot)) {
                const auto found_slot = slot_register.find(-slot);
                const int source =
                    found_slot == slot_register.end() ? -1 : found_slot->second;
                if (source >= 0 && register_valid[static_cast<unsigned>(source)] &&
                    destination != 13 && destination != 15) {
                    if (static_cast<unsigned>(source) == destination) {
                        continue;
                    }
                    forget_register(destination);
                    register_valid[destination] = true;
                    value_ids[destination] = value_ids[source];
                    slot_register[-slot] = static_cast<int>(destination);
                    result += "  mov r";
                    result += std::to_string(destination);
                    result += ", r";
                    result += std::to_string(source);
                    result += '\n';
                    continue;
                }
            }
            if (comma != std::string_view::npos &&
                parse_register(text.substr(mnemonic.size(), comma - mnemonic.size()),
                               destination)) {
                forget_register(destination);
                int loaded_slot = 0;
                if (parse_frame_slot(text.substr(comma + 1), loaded_slot) &&
                    destination != 13 && destination != 15) {
                    slot_register[-loaded_slot] = static_cast<int>(destination);
                    register_valid[destination] = true;
                }
            } else {
                forget_all();
            }
            result += line;
            result += '\n';
            continue;
        }
        if (mnemonic == "mov") {
            const auto comma = text.find(',');
            unsigned destination = 0;
            unsigned source = 0;
            if (comma != std::string_view::npos &&
                parse_register(text.substr(mnemonic.size(), comma - mnemonic.size()),
                               destination) &&
                parse_register(text.substr(comma + 1), source)) {
                if (value_ids[destination] == value_ids[source]) {
                    continue;
                }
                forget_register(destination);
                register_valid[destination] = register_valid[source];
                value_ids[destination] = value_ids[source];
            } else {
                forget_all();
            }
            result += line;
            result += '\n';
            continue;
        }
        if (mnemonic == "call" || mnemonic == "enter" || mnemonic == "leave" ||
            mnemonic == "ret" || is_branch(mnemonic)) {
            forget_all();
            result += line;
            result += '\n';
            continue;
        }
        if (mnemonic == "cmp" || mnemonic == "push") {
            result += line;
            result += '\n';
            continue;
        }
        if (mnemonic.size() > 1 && mnemonic.front() == 'f') {
            // Normally an F-register operation, but `f2i r6, f0` writes an
            // integer destination.
            const auto comma = text.find(',');
            unsigned destination = 0;
            if (comma != std::string_view::npos &&
                parse_register(text.substr(mnemonic.size(), comma - mnemonic.size()),
                               destination)) {
                forget_register(destination);
            }
            result += line;
            result += '\n';
            continue;
        }
        if (writes_register(mnemonic)) {
            const auto comma = text.find(',');
            unsigned destination = 0;
            if (comma != std::string_view::npos &&
                parse_register(text.substr(mnemonic.size(), comma - mnemonic.size()),
                               destination)) {
                forget_register(destination);
            } else {
                forget_all();
            }
            result += line;
            result += '\n';
            continue;
        }
        forget_all();
        result += line;
        result += '\n';
    }
    return result;
}

std::string coalesce_argument_moves_impl(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    const auto mentions_register = [](std::string_view text, unsigned reg) {
        std::string needle = "r";
        needle += std::to_string(reg);
        for (auto at = text.find(needle); at != std::string_view::npos;
             at = text.find(needle, at + 1)) {
            const bool before_ok =
                at == 0 ||
                (!std::isalnum(static_cast<unsigned char>(text[at - 1])) &&
                 text[at - 1] != '_');
            const auto after = at + needle.size();
            const bool after_ok =
                after >= text.size() ||
                !std::isdigit(static_cast<unsigned char>(text[after]));
            if (before_ok && after_ok) {
                return true;
            }
        }
        return false;
    };
    const auto split_operands = [](std::string_view text) {
        std::vector<std::string_view> operands;
        const auto space = text.find_first_of(" \t");
        if (space == std::string_view::npos) {
            return operands;
        }
        auto rest = text.substr(space + 1);
        while (true) {
            const auto comma = rest.find(',');
            operands.push_back(
                trim_text(comma == std::string_view::npos ? rest
                                                          : rest.substr(0, comma)));
            if (comma == std::string_view::npos) {
                break;
            }
            rest = rest.substr(comma + 1);
        }
        return operands;
    };
    // The rewrite below moves the producer into `target` and drops the move, so
    // it is only sound while the producer's result is dead in R6 after the move.
    // It is not always dead: a later store can still name R6, and a value copied
    // R5 -> R6 -> R5 by a previous peephole leaves the later store reading R6.
    // Walk forward until R6 is read, redefined or control leaves the block; any
    // path that could still observe the old R6 refuses the coalesce.
    const auto r6_dead_after = [&](std::size_t move_index) {
        for (std::size_t at = move_index + 1; at < lines.size(); ++at) {
            const auto text = trim_text(lines[at]);
            if (text.empty() || text.front() == ';') {
                continue;
            }
            if (text.front() == '.') {
                if (text.back() == ':' && text.rfind(".Ldbg.", 0) == 0) {
                    continue;
                }
                if (text.back() == ':') {
                    // Another block can reach the merge and read R6.
                    return false;
                }
                continue;
            }
            if (text.back() == ':') {
                return false;
            }
            const auto space = text.find_first_of(" \t");
            const auto mnemonic =
                space == std::string_view::npos ? text : text.substr(0, space);
            const auto operands = split_operands(text);
            if (mnemonic == "call") {
                // The callee may clobber R6; an indirect target naming R6
                // reads it first.
                for (const auto operand : operands) {
                    if (mentions_register(operand, 6)) {
                        return false;
                    }
                }
                return true;
            }
            if (mnemonic == "enter" || mnemonic == "leave" ||
                mnemonic == "ret" || mnemonic == "halt" ||
                mnemonic == "nop") {
                return true;
            }
            if (mnemonic == "jmp" || is_branch(mnemonic)) {
                return false;
            }
            const bool writes_only_first =
                mnemonic == "mov" || mnemonic == "lea" || mnemonic == "pop" ||
                mnemonic == "ld" || mnemonic == "ldbu" ||
                mnemonic == "ldbs" || mnemonic == "ldhu" ||
                mnemonic == "ldhs" || mnemonic == "f2i" ||
                mnemonic == "f2u";
            const bool two_address =
                mnemonic == "add" || mnemonic == "sub" || mnemonic == "mul" ||
                mnemonic == "and" || mnemonic == "or" || mnemonic == "xor" ||
                mnemonic == "shl" || mnemonic == "shr" || mnemonic == "sar" ||
                mnemonic == "neg" || mnemonic == "not" || mnemonic == "div" ||
                mnemonic == "divs" || mnemonic == "mod" ||
                mnemonic == "mods";
            bool reads_r6 = false;
            bool writes_r6 = false;
            std::size_t first_source = 0;
            if (writes_only_first) {
                if (!operands.empty() && mentions_register(operands[0], 6)) {
                    writes_r6 = true;
                }
                first_source = 1;
            } else if (two_address) {
                if (!operands.empty() && mentions_register(operands[0], 6)) {
                    reads_r6 = true;
                    writes_r6 = true;
                }
                first_source = 1;
            }
            for (std::size_t i = first_source; i < operands.size(); ++i) {
                if (mentions_register(operands[i], 6)) {
                    reads_r6 = true;
                }
            }
            if (reads_r6) {
                return false;
            }
            if (writes_r6) {
                return true;
            }
        }
        // Running into the end of the function without a terminator is not
        // something the emitter produces; be conservative.
        return false;
    };
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim_text(lines[index]);
        if (move.rfind("mov r", 0) != 0) {
            continue;
        }
        const auto move_comma = move.find(',');
        if (move_comma == std::string_view::npos) {
            continue;
        }
        const auto target = std::string(trim_text(
            move.substr(4, move_comma - 4)));
        if (trim_text(move.substr(move_comma + 1)) != "r6" ||
            (target != "r2" && target != "r3" && target != "r4" &&
             target != "r5")) {
            continue;
        }
        if (!r6_dead_after(index)) {
            continue;
        }
        std::vector<std::size_t> stores;
        std::size_t at = index;
        while (at > 0) {
            --at;
            const auto candidate = trim_text(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                (candidate.back() == ':' &&
                 candidate.rfind(".Ldbg.", 0) == 0)) {
                continue;
            }
            const auto space = candidate.find_first_of(" \t");
            const auto mnemonic =
                space == std::string_view::npos ? candidate
                                                : candidate.substr(0, space);
            if (mnemonic != "st" && mnemonic != "stb" && mnemonic != "stw") {
                break;
            }
            const auto comma = candidate.find(',');
            if (comma == std::string_view::npos ||
                trim_text(candidate.substr(comma + 1)) != "r6") {
                stores.clear();
                break;
            }
            const auto address = trim_text(candidate.substr(
                mnemonic.size(), comma - mnemonic.size()));
            // The address must not name the target (it is about to change) or
            // R6 (the producer is about to move away from R6).
            if (address.find(target) != std::string_view::npos ||
                mentions_register(address, 6)) {
                stores.clear();
                break;
            }
            stores.push_back(at);
        }
        if (stores.empty() || at == 0) {
            continue;
        }
        const auto producer = trim_text(lines[at]);
        const auto producer_space = producer.find_first_of(" \t");
        if (producer_space == std::string_view::npos) {
            continue;
        }
        const auto producer_mnemonic = producer.substr(0, producer_space);
        const auto producer_comma = producer.find(',');
        if (producer_comma == std::string_view::npos ||
            trim_text(producer.substr(producer_space,
                                      producer_comma - producer_space)) != "r6") {
            continue;
        }
        const auto producer_rest =
            std::string(trim_text(producer.substr(producer_comma + 1)));
        const bool is_load = producer_mnemonic == "ld" ||
                             producer_mnemonic == "ldbu" ||
                             producer_mnemonic == "ldbs" ||
                             producer_mnemonic == "ldhu" ||
                             producer_mnemonic == "ldhs";
        const bool is_two_address =
            producer_mnemonic == "add" || producer_mnemonic == "sub" ||
            producer_mnemonic == "and" || producer_mnemonic == "or" ||
            producer_mnemonic == "xor" || producer_mnemonic == "shl" ||
            producer_mnemonic == "shr" || producer_mnemonic == "sar" ||
            producer_mnemonic == "neg" || producer_mnemonic == "not";
        std::size_t base_index = at;
        std::string base_mnemonic;
        std::string base_rest;
        if (is_two_address) {
            if (producer_rest.find("r6") != std::string::npos) {
                continue;
            }
            std::size_t base = at;
            while (base > 0) {
                --base;
                const auto candidate = trim_text(lines[base]);
                if (candidate.empty() || candidate.front() == ';' ||
                    (candidate.back() == ':' &&
                     candidate.rfind(".Ldbg.", 0) == 0)) {
                    continue;
                }
                break;
            }
            if (base == at || base >= lines.size()) {
                continue;
            }
            const auto base_text = trim_text(lines[base]);
            const auto base_space = base_text.find_first_of(" \t");
            if (base_space == std::string_view::npos) {
                continue;
            }
            base_mnemonic = std::string(base_text.substr(0, base_space));
            const auto base_load = base_mnemonic == "ld" ||
                                   base_mnemonic == "ldbu" ||
                                   base_mnemonic == "ldbs" ||
                                   base_mnemonic == "ldhu" ||
                                   base_mnemonic == "ldhs";
            if (!base_load && base_mnemonic != "mov") {
                continue;
            }
            const auto base_comma = base_text.find(',');
            if (base_comma == std::string_view::npos ||
                trim_text(base_text.substr(
                    base_space, base_comma - base_space)) != "r6") {
                continue;
            }
            base_rest = std::string(trim_text(base_text.substr(base_comma + 1)));
            base_index = base;
        } else if (!is_load && producer_mnemonic != "mov") {
            continue;
        }
        if (base_index != at) {
            replacements[base_index] = "  " + base_mnemonic + " " + target +
                                       ", " + base_rest;
            replacements[at] = "  " + std::string(producer_mnemonic) + " " +
                               target + ", " + producer_rest;
        } else {
            replacements[at] = "  " + std::string(producer_mnemonic) + " " +
                               target + ", " + producer_rest;
        }
        for (const auto store : stores) {
            const auto store_text = trim_text(lines[store]);
            const auto store_space = store_text.find_first_of(" \t");
            const auto store_mnemonic = store_text.substr(0, store_space);
            const auto store_comma = store_text.find(',');
            const auto address = trim_text(store_text.substr(
                store_mnemonic.size(), store_comma - store_mnemonic.size()));
            replacements[store] = "  " + std::string(store_mnemonic) + " " +
                                  std::string(address) + ", " + target;
        }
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

std::string reuse_frame_addresses(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim_text(lines[at]);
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
    const auto writes_r7 = [](std::string_view candidate) {
        const auto space = candidate.find_first_of(" \t");
        if (space == std::string_view::npos) {
            return false;
        }
        const auto mnemonic = candidate.substr(0, space);
        if (mnemonic != "mov" && mnemonic != "lea" && mnemonic != "ld" &&
            mnemonic != "ldbu" && mnemonic != "ldbs" &&
            mnemonic != "ldhu" && mnemonic != "ldhs" &&
            mnemonic != "add" && mnemonic != "sub" && mnemonic != "and" &&
            mnemonic != "or" && mnemonic != "xor" && mnemonic != "shl" &&
            mnemonic != "shr" && mnemonic != "sar" && mnemonic != "neg" &&
            mnemonic != "not" && mnemonic != "pop") {
            return false;
        }
        const auto comma = candidate.find(',');
        const auto first = trim_text(candidate.substr(
            mnemonic.size(), comma == std::string_view::npos
                                  ? std::string_view::npos
                                  : comma - mnemonic.size()));
        return first == "r7";
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    std::size_t expected_arithmetic = lines.size();
    bool valid = false;
    long current_offset = 0;
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto text = trim_text(lines[index]);
        if (text.empty() || text.front() == ';' ||
            (text.back() == ':' && text.rfind(".Ldbg.", 0) == 0)) {
            continue;
        }
        if (text.back() == ':') {
            valid = false;
            continue;
        }
        const auto space = text.find_first_of(" \t");
        const auto mnemonic =
            space == std::string_view::npos ? text : text.substr(0, space);
        if (mnemonic == "call" || is_branch(mnemonic)) {
            valid = false;
            continue;
        }
        if (index == expected_arithmetic) {
            expected_arithmetic = lines.size();
            continue;
        }
        if (text == "mov r7, r13") {
            const auto arithmetic = next_instruction(index + 1);
            if (arithmetic >= lines.size()) {
                valid = false;
                continue;
            }
            const auto arithmetic_text = trim_text(lines[arithmetic]);
            const auto arithmetic_space =
                arithmetic_text.find_first_of(" \t");
            if (arithmetic_space == std::string_view::npos) {
                valid = false;
                continue;
            }
            const auto arithmetic_mnemonic =
                arithmetic_text.substr(0, arithmetic_space);
            const auto comma = arithmetic_text.find(',');
            if ((arithmetic_mnemonic != "sub" && arithmetic_mnemonic != "add") ||
                comma == std::string_view::npos) {
                valid = false;
                continue;
            }
            const auto immediate =
                trim_text(arithmetic_text.substr(comma + 1));
            if (immediate.empty() || immediate.front() != '#') {
                valid = false;
                continue;
            }
            char* stop = nullptr;
            const std::string immediate_value(immediate.substr(1));
            const long value = std::strtol(immediate_value.c_str(), &stop, 0);
            if (stop == nullptr || *stop != '\0') {
                valid = false;
                continue;
            }
            const long offset =
                arithmetic_mnemonic == "sub" ? -value : value;
            if (valid && offset == current_offset) {
                dead[index] = true;
                dead[arithmetic] = true;
            } else if (valid && offset - current_offset >= -127 &&
                       offset - current_offset <= 127) {
                const long delta = offset - current_offset;
                dead[index] = true;
                replacements[arithmetic] =
                    delta > 0 ? "  add r7, #" + std::to_string(delta)
                              : "  sub r7, #" + std::to_string(-delta);
                current_offset = offset;
                valid = true;
                expected_arithmetic = arithmetic;
            } else {
                current_offset = offset;
                valid = true;
                expected_arithmetic = arithmetic;
            }
            continue;
        }
        if (writes_r7(text)) {
            valid = false;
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

std::string fold_frame_addresses(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_text = [](unsigned reg) {
        std::string text = "r";
        text += std::to_string(reg);
        return text;
    };
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim_text(lines[at]);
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
    const auto mentions = [](std::string_view text, std::string_view reg) {
        std::size_t count = 0;
        for (auto at = text.find(reg); at != std::string_view::npos;
             at = text.find(reg, at + reg.size())) {
            const bool before_ok =
                at == 0 || (!(text[at - 1] >= '0' && text[at - 1] <= '9') &&
                            text[at - 1] != 'r');
            const auto after = at + reg.size();
            const bool after_ok =
                after >= text.size() || !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                ++count;
            }
        }
        return count;
    };
    const auto dead_after = [&](std::size_t start, std::string_view reg) {
        for (std::size_t at = next_instruction(start + 1); at < lines.size();
             at = next_instruction(at + 1)) {
            const auto candidate = trim_text(lines[at]);
            if (candidate.back() == ':') {
                return false;
            }
            const auto space = candidate.find_first_of(" \t");
            const auto mnemonic =
                space == std::string_view::npos ? candidate
                                                : candidate.substr(0, space);
            if (mnemonic == "ret" || mnemonic == "halt") {
                return true;
            }
            if (mnemonic == "call" || is_branch(mnemonic)) {
                return false;
            }
            const auto count = mentions(candidate, reg);
            if (count == 0) {
                continue;
            }
            if (count != 1) {
                return false;
            }
            const bool writes =
                mnemonic == "mov" || mnemonic == "ld" || mnemonic == "ldbu" ||
                mnemonic == "ldbs" || mnemonic == "ldhu" ||
                mnemonic == "ldhs" || mnemonic == "add" || mnemonic == "sub" ||
                mnemonic == "and" || mnemonic == "or" || mnemonic == "xor" ||
                mnemonic == "shl" || mnemonic == "shr" || mnemonic == "sar" ||
                mnemonic == "neg" || mnemonic == "not" || mnemonic == "pop";
            if (!writes) {
                return false;
            }
            const auto comma = candidate.find(',');
            const auto first = trim_text(candidate.substr(
                mnemonic.size(), comma == std::string_view::npos
                                      ? std::string_view::npos
                                      : comma - mnemonic.size()));
            unsigned written = 0;
            return parse_register(first, written) && written != 0 &&
                   mnemonic.size() != 0 &&
                   ("r" + std::to_string(written)) == reg;
        }
        return true;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim_text(lines[index]);
        if (move.rfind("mov ", 0) != 0) {
            continue;
        }
        const auto move_comma = move.find(',');
        if (move_comma == std::string_view::npos) {
            continue;
        }
        unsigned destination = 0;
        unsigned source = 0;
        if (!parse_register(move.substr(4, move_comma - 4), destination) ||
            !parse_register(move.substr(move_comma + 1), source) ||
            source != 13 || destination == 13) {
            continue;
        }
        const auto destination_name = register_text(destination);
        const auto arithmetic = next_instruction(index + 1);
        if (arithmetic >= lines.size()) {
            continue;
        }
        const auto arithmetic_text = trim_text(lines[arithmetic]);
        const auto arithmetic_space = arithmetic_text.find_first_of(" \t");
        if (arithmetic_space == std::string_view::npos) {
            continue;
        }
        const auto arithmetic_mnemonic =
            arithmetic_text.substr(0, arithmetic_space);
        if (arithmetic_mnemonic != "add" && arithmetic_mnemonic != "sub") {
            continue;
        }
        const auto arithmetic_comma = arithmetic_text.find(',');
        if (arithmetic_comma == std::string_view::npos) {
            continue;
        }
        unsigned arithmetic_destination = 0;
        if (!parse_register(arithmetic_text.substr(
                                arithmetic_space,
                                arithmetic_comma - arithmetic_space),
                            arithmetic_destination) ||
            arithmetic_destination != destination) {
            continue;
        }
        const auto immediate_text = trim_text(
            arithmetic_text.substr(arithmetic_comma + 1));
        if (immediate_text.empty() || immediate_text.front() != '#') {
            continue;
        }
        char* stop = nullptr;
        const std::string immediate_value(immediate_text.substr(1));
        const long value = std::strtol(immediate_value.c_str(), &stop, 0);
        if (stop == nullptr || *stop != '\0') {
            continue;
        }
        const long delta = arithmetic_mnemonic == "sub" ? -value : value;
        const auto access = next_instruction(arithmetic + 1);
        if (access >= lines.size()) {
            continue;
        }
        const auto access_text = trim_text(lines[access]);
        const auto access_space = access_text.find_first_of(" \t");
        if (access_space == std::string_view::npos) {
            continue;
        }
        const auto access_mnemonic = access_text.substr(0, access_space);
        const bool is_load = access_mnemonic == "ld" ||
                             access_mnemonic == "ldbu" ||
                             access_mnemonic == "ldbs" ||
                             access_mnemonic == "ldhu" ||
                             access_mnemonic == "ldhs";
        const bool is_store = access_mnemonic == "st" ||
                              access_mnemonic == "stb" ||
                              access_mnemonic == "stw";
        if (!is_load && !is_store) {
            continue;
        }
        const auto access_comma = access_text.find(',');
        if (access_comma == std::string_view::npos) {
            continue;
        }
        std::string load_destination;
        std::string store_value;
        auto address = trim_text(access_text.substr(access_comma + 1));
        if (is_load) {
            load_destination = std::string(trim_text(access_text.substr(
                access_mnemonic.size(),
                access_comma - access_mnemonic.size())));
        } else {
            address = trim_text(access_text.substr(
                access_mnemonic.size(),
                access_comma - access_mnemonic.size()));
            store_value = std::string(trim_text(access_text.substr(access_comma + 1)));
        }
        if (address.size() < 3 || address.front() != '[') {
            continue;
        }
        const auto body = address.substr(1, address.size() - 2);
        if (body.rfind(destination_name, 0) != 0) {
            continue;
        }
        const auto rest = body.substr(destination_name.size());
        long displacement = 0;
        if (!rest.empty()) {
            if (rest.front() != '+' && rest.front() != '-') {
                continue;
            }
            char* rest_stop = nullptr;
            const std::string rest_value(rest);
            displacement = std::strtol(rest_value.c_str(), &rest_stop, 0);
            if (rest_stop == nullptr || *rest_stop != '\0') {
                continue;
            }
        }
        const long total = delta + displacement;
        if (total < -128 || total > 127) {
            continue;
        }
        std::string frame_address = "[r13";
        if (total >= 0) {
            frame_address += "+";
        }
        frame_address += std::to_string(total);
        frame_address += "]";
        replacements[access] =
            is_load
                ? "  " + std::string(access_mnemonic) + " " + load_destination +
                      ", " + frame_address
                : "  " + std::string(access_mnemonic) + " " + frame_address +
                      ", " + store_value;
        if (dead_after(access, destination_name)) {
            dead[index] = true;
            dead[arithmetic] = true;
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

std::string fold_frame_arithmetic_to_lea(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto next_instruction = [&](std::size_t start) {
        std::size_t at = start;
        while (at < lines.size()) {
            const auto candidate = trim_text(lines[at]);
            if (candidate.empty() || candidate.front() == ';' ||
                candidate.rfind(".debug_", 0) == 0 ||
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
        const auto move = trim_text(lines[index]);
        const auto move_comma = move.find(',');
        if (move.rfind("mov ", 0) != 0 || move_comma == std::string::npos) {
            continue;
        }
        unsigned destination = 0;
        unsigned source = 0;
        if (!parse_register(move.substr(4, move_comma - 4), destination) ||
            !parse_register(move.substr(move_comma + 1), source) || source != 13 ||
            destination == 0 || destination == 13 || destination == 14 ||
            destination == 15) {
            continue;
        }
        const auto arithmetic_index = next_instruction(index + 1);
        if (arithmetic_index >= lines.size()) {
            continue;
        }
        const auto arithmetic = trim_text(lines[arithmetic_index]);
        const auto space = arithmetic.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = arithmetic.substr(0, space);
        if (mnemonic != "add" && mnemonic != "sub") {
            continue;
        }
        const auto comma = arithmetic.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        unsigned arithmetic_destination = 0;
        if (!parse_register(arithmetic.substr(space, comma - space),
                            arithmetic_destination) ||
            arithmetic_destination != destination) {
            continue;
        }
        const auto immediate_text = trim_text(arithmetic.substr(comma + 1));
        if (immediate_text.empty() || immediate_text.front() != '#') {
            continue;
        }
        char* stop = nullptr;
        const std::string immediate_value(immediate_text.substr(1));
        const long value = std::strtol(immediate_value.c_str(), &stop, 0);
        if (stop == nullptr || *stop != '\0') {
            continue;
        }
        const long offset = mnemonic == "sub" ? -value : value;
        std::string address = "[r13";
        if (offset != 0) {
            address += offset > 0 ? "+" : "-";
            address += std::to_string(offset > 0 ? offset : -offset);
        }
        address += "]";
        replacements[arithmetic_index] =
            "  lea r" + std::to_string(destination) + ", " + address;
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

std::string coalesce_address_moves(std::string_view assembly) {
    std::istringstream input{std::string(assembly)};
    std::string line;
    std::vector<std::string> lines;
    while (std::getline(input, line)) {
        lines.push_back(line);
    }
    const auto register_text = [](unsigned reg) {
        return "r" + std::to_string(reg);
    };
    const auto count_register = [](std::string_view text, std::string_view reg) {
        std::size_t count = 0;
        for (auto at = text.find(reg); at != std::string_view::npos;
             at = text.find(reg, at + reg.size())) {
            const bool before_ok =
                at == 0 || (!(text[at - 1] >= '0' && text[at - 1] <= '9') &&
                            text[at - 1] != 'r');
            const auto after = at + reg.size();
            const bool after_ok =
                after >= text.size() || !(text[after] >= '0' && text[after] <= '9');
            if (before_ok && after_ok) {
                ++count;
            }
        }
        return count;
    };
    std::vector<bool> dead(lines.size(), false);
    std::vector<std::string> replacements(lines.size());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto move = trim_text(lines[index]);
        if (move.rfind("mov ", 0) != 0) {
            continue;
        }
        const auto move_comma = move.find(',');
        if (move_comma == std::string_view::npos) {
            continue;
        }
        unsigned destination = 0;
        unsigned source = 0;
        if (!parse_register(move.substr(4, move_comma - 4), destination) ||
            !parse_register(move.substr(move_comma + 1), source) ||
            destination == source || destination == 0 || destination == 1 ||
            destination == 13 || destination == 14 || destination == 15) {
            continue;
        }
        const auto destination_name = register_text(destination);
        const auto source_name = register_text(source);
        std::size_t next = index + 1;
        while (next < lines.size()) {
            const auto candidate = trim_text(lines[next]);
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
        const auto operation = trim_text(lines[next]);
        const auto space = operation.find_first_of(" \t");
        if (space == std::string_view::npos) {
            continue;
        }
        const auto mnemonic = operation.substr(0, space);
        const bool is_load = mnemonic == "ld" || mnemonic == "ldbu" ||
                             mnemonic == "ldbs" || mnemonic == "ldhu" ||
                             mnemonic == "ldhs";
        const bool is_store = mnemonic == "st" || mnemonic == "stb" ||
                              mnemonic == "stw";
        if (!is_load && !is_store) {
            continue;
        }
        const auto comma = operation.find(',');
        if (comma == std::string_view::npos) {
            continue;
        }
        std::string text_operand;
        std::string value_operand;
        auto address = trim_text(operation.substr(comma + 1));
        if (is_load) {
            text_operand = std::string(trim_text(operation.substr(
                mnemonic.size(), comma - mnemonic.size())));
        } else {
            address = trim_text(operation.substr(
                mnemonic.size(), comma - mnemonic.size()));
            value_operand = std::string(trim_text(operation.substr(comma + 1)));
        }
        if (address.size() < 3 || address.front() != '[') {
            continue;
        }
        std::string rewritten(address);
        bool changed = false;
        for (auto at = rewritten.find(destination_name);
             at != std::string::npos;
             at = rewritten.find(destination_name, at + source_name.size())) {
            const bool before_ok = at == 0 || rewritten[at - 1] != 'r';
            const auto after = at + destination_name.size();
            const bool after_ok =
                after >= rewritten.size() ||
                !(rewritten[after] >= '0' && rewritten[after] <= '9');
            if (before_ok && after_ok) {
                rewritten.replace(at, destination_name.size(), source_name);
                changed = true;
            }
        }
        if (!changed) {
            continue;
        }
        if (is_store && value_operand == destination_name) {
            value_operand = source_name;
        }
        bool safe = is_load && text_operand == destination_name;
        if (!safe) {
            for (std::size_t after = next + 1; after < lines.size(); ++after) {
                const auto candidate = trim_text(lines[after]);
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
                if (candidate_mnemonic == "ret" || candidate_mnemonic == "halt") {
                    safe = destination_name != "r2";
                    break;
                }
                if (candidate_mnemonic == "call" ||
                    is_branch(candidate_mnemonic)) {
                    break;
                }
                const auto count = count_register(candidate, destination_name);
                if (count == 0) {
                    continue;
                }
                if (count != 1) {
                    break;
                }
                const bool writes =
                    candidate_mnemonic == "mov" ||
                    candidate_mnemonic == "ld" ||
                    candidate_mnemonic == "ldbu" ||
                    candidate_mnemonic == "ldbs" ||
                    candidate_mnemonic == "ldhu" ||
                    candidate_mnemonic == "ldhs" ||
                    candidate_mnemonic == "add" ||
                    candidate_mnemonic == "sub" ||
                    candidate_mnemonic == "mul" ||
                    candidate_mnemonic == "div" ||
                    candidate_mnemonic == "mod" ||
                    candidate_mnemonic == "and" ||
                    candidate_mnemonic == "or" ||
                    candidate_mnemonic == "xor" ||
                    candidate_mnemonic == "shl" ||
                    candidate_mnemonic == "shr" ||
                    candidate_mnemonic == "sar" ||
                    candidate_mnemonic == "neg" ||
                    candidate_mnemonic == "not" ||
                    candidate_mnemonic == "pop";
                if (!writes) {
                    break;
                }
                const auto candidate_comma = candidate.find(',');
                const auto first_operand = trim_text(candidate.substr(
                    candidate_mnemonic.size(),
                    candidate_comma == std::string_view::npos
                        ? std::string_view::npos
                        : candidate_comma - candidate_mnemonic.size()));
                unsigned written = 0;
                safe = parse_register(first_operand, written) &&
                       written == destination;
                break;
            }
        }
        if (safe) {
            dead[index] = true;
        }
        replacements[next] =
            is_load
                ? "  " + std::string(mnemonic) + " " + text_operand + ", " +
                      rewritten
                : "  " + std::string(mnemonic) + " " + rewritten + ", " +
                      value_operand;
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

}  // namespace

std::string coalesce_argument_moves(std::string_view assembly) {
    return coalesce_argument_moves_impl(assembly);
}

// The base-update peephole is exposed beside the other KR232 text passes so its
// flag, register and debug-line guards can be tested directly.
std::string fold_auto_increment_addresses(std::string_view assembly) {
    return fold_auto_increment_addresses_impl(assembly);
}

void Kr232Backend::add_debug_type(ir::TypePtr type) const {
    if (!type || ir::is_void(type)) {
        return;
    }
    const auto name = debug_type_name(type);
    if (!debug_types_.insert(name).second) {
        return;
    }
    const auto size = type_bytes(type);
    debug_directives_ += ".debug_type T " + name + " " + std::to_string(size) + "\n";
    if (type->kind == ir::TypeKind::Struct || type->kind == ir::TypeKind::Union) {
        const bool is_union = type->kind == ir::TypeKind::Union;
        if (type->base_type) {
            add_debug_type(type->base_type);
        }
        debug_directives_ += ".debug_type C " + name + " " + std::to_string(size) +
                             " " + (type->base.empty() ? "-" : type->base) + "\n";
        for (std::size_t index = 0; index < type->fields.size(); ++index) {
            const auto& field = type->fields[index];
            const auto field_size = type_bytes(field);
            const auto field_name = index < type->field_names.size()
                                        ? type->field_names[index]
                                        : std::to_string(index);
            const auto offset = is_union ? 0 : field_offset(type, index);
            debug_directives_ += ".debug_type M " + name + " " + field_name + " " +
                                 std::to_string(offset) + " " +
                                 debug_type_name(field) + " " +
                                 std::to_string(field_size) + "\n";
            add_debug_type(field);
        }
    } else if (type->kind == ir::TypeKind::Array) {
        add_debug_type(type->element);
        debug_directives_ += ".debug_type A " + name + " " +
                             debug_type_name(type->element) + " " +
                             std::to_string(type->count) + "\n";
    } else if (type->kind == ir::TypeKind::Pointer) {
        add_debug_type(type->element);
        debug_directives_ += ".debug_type R " + name + " " +
                             debug_type_name(type->element) + "\n";
    }
}

std::optional<std::string> Kr232Backend::emit(std::string& error) const {
    debug_info_.clear();
    debug_types_.clear();
    debug_directives_.clear();
    // The type records go before the code: the assembler appends them to the
    // `.debug_info` bridge, and the linker turns that into KDBG types.
    for (const auto& function : module_.functions()) {
        if (function->declaration) {
            continue;
        }
        if (function->type) {
            add_debug_type(function->type->return_type);
        }
        for (const auto& parameter : function->parameters) {
            add_debug_type(parameter->type);
        }
        for (const auto& block : function->blocks) {
            for (const auto& instruction : block->instructions) {
                if (instruction->opcode == ir::Opcode::Alloca) {
                    add_debug_type(instruction->allocated_type);
                }
            }
        }
    }
    for (const auto& global : module_.globals()) {
        if (global->external) {
            continue;
        }
        if (global->element_type) {
            add_debug_type(global->element_type);
        } else if (global->type) {
            add_debug_type(global->type);
        }
    }
    std::ostringstream out;
    out << "; kr232 backend, optimization level " << static_cast<int>(level_) << "\n";
    out << debug_directives_;
    // The floating-point constants this module uses, each one an eight-byte entry
    // in `.data`; a constant is loaded with `fld` from its address.
    std::vector<double> fp_constants;
    for (const auto& function : module_.functions()) {
        for (const auto& block : function->blocks) {
            for (const auto& instruction : block->instructions) {
                for (const ir::Value* operand : instruction->operands) {
                    const auto* constant = dynamic_cast<const ir::ConstantFloat*>(operand);
                    if (constant == nullptr) {
                        continue;
                    }
                    // Compare bit patterns, not values: +0.0 == -0.0 and NaNs
                    // compare unequal, but each distinct encoding needs its own
                    // label because fp_label is derived from the bits.
                    const auto bits = fp_bits(constant->value);
                    if (std::none_of(fp_constants.begin(), fp_constants.end(),
                                     [bits](double existing) {
                                         return fp_bits(existing) == bits;
                                     })) {
                        fp_constants.push_back(constant->value);
                    }
                }
            }
        }
    }
    if (!fp_constants.empty()) {
        out << ".data\n";
        // Each entry is an eight-byte IEEE double loaded by address; the section
        // base and the entries must be eight-aligned or `fld` reads one word off.
        out << "  .align 8\n";
        for (const double value : fp_constants) {
            std::ostringstream label;
            label << fp_label(value);
            out << label.str() << ":\n";
            const std::uint64_t bits = fp_bits(value);
            out << "  .word " << (bits & 0xFFFFFFFFu) << "\n";
            out << "  .word " << ((bits >> 32) & 0xFFFFFFFFu) << "\n";
        }
    }
    if (!module_.globals().empty()) {
        for (const auto& global : module_.globals()) {
            if (global->external) {
                continue;
            }
            const char* section_directive = ".data";
            if (global->section == ir::GlobalSection::InitArray) {
                section_directive = ".init_array";
            } else if (global->section == ir::GlobalSection::FiniArray) {
                section_directive = ".fini_array";
            }
            out << section_directive << "\n";
            const ir::TypePtr global_type =
                global->element_type ? global->element_type : global->type;
            if (global->section == ir::GlobalSection::Default &&
                !global->name.empty() && global->name.front() != '.') {
                if (global->weak) {
                    out << ".weak " << global->name << "\n";
                } else if (!global->internal) {
                    out << ".globl " << global->name << "\n";
                }
                // The assembler turns this into a KDBG G record with a real
                // size and type, so globals stop looking like functions.
                out << ".debug_global " << global->name << " "
                    << debug_type_name(global_type) << " "
                    << type_bytes(global_type) << "\n";
            }
            // The IR global carries the declaration's alignment (its natural type
            // alignment, raised by `alignas`). The assembler raises the section's
            // own alignment to match, so the linker places `.data` on the same
            // boundary and a `double` global after a `char` is eight-aligned.
            const auto natural = std::min<std::uint32_t>(type_align(global_type), 8);
            const auto alignment = std::max<std::uint32_t>(global->alignment, natural);
            out << "  .align " << alignment << "\n";
            out << global->name << ":\n";
            // A table of addresses is what a vtable is: one relocated word per
            // element, naming the function or object it points at.
            if (const auto* addresses =
                    dynamic_cast<const ir::ConstantAddressArray*>(global->initializer)) {
                const bool vtable = global->name.rfind("_ZTV", 0) == 0;
                for (std::size_t index = 0; index < addresses->elements.size(); ++index) {
                    const ir::Value* element = addresses->elements[index];
                    // kr232 reserves the word below the vptr for type information
                    // and requires it to be zero, unlike the Itanium ABI's pointer
                    // to a typeinfo object. That slot is word 0 of a vtable (the
                    // vptr points at word 1). It is not a rule about `_ZTI`
                    // references in general: word 3 of a `_ZTI` names the base
                    // class's typeinfo, which EH catch matching and dynamic_cast
                    // walk, so that address must be emitted.
                    if (vtable && index == 0) {
                        out << "  .word 0\n";
                        continue;
                    }
                    if (const auto* function = dynamic_cast<const ir::Function*>(element)) {
                        out << "  .word " << function->name << "\n";
                    } else if (const auto* target =
                                   dynamic_cast<const ir::GlobalVariable*>(element)) {
                        out << "  .word " << target->name << "\n";
                    } else {
                        out << "  .word 0\n";
                    }
                }
                continue;
            }
            const auto* bytes = dynamic_cast<const ir::ConstantDataArray*>(global->initializer);
            if (bytes != nullptr && !bytes->bytes.empty()) {
                for (const std::uint8_t byte : bytes->bytes) {
                    out << "  .byte " << static_cast<unsigned>(byte) << "\n";
                }
            } else if (const auto* integer =
                           dynamic_cast<const ir::ConstantInt*>(global->initializer)) {
                const auto bits = static_cast<std::uint64_t>(integer->value);
                // Emit exactly the declared width: a word per full four-byte
                // chunk and one byte per remainder byte. An initialized i8/i16
                // global used to consume a whole word and shift every following
                // object away from the layout its size and alignment describe.
                const std::uint32_t size =
                    global->element_type ? type_bytes(global->element_type) : 4u;
                std::uint32_t offset = 0;
                for (; offset + 4u <= size; offset += 4u) {
                    out << "  .word "
                        << ((bits >> (offset * 8u)) & 0xFFFFFFFFu) << "\n";
                }
                for (; offset < size; ++offset) {
                    out << "  .byte "
                        << ((bits >> (offset * 8u)) & 0xFFu) << "\n";
                }
            } else {
                // A global with no initialiser still occupies its whole type. One
                // word was emitted for every such object, so the linker packed the
                // next global four bytes in: `block[6]` and two counters overlapped,
                // and a write to block[2] silently changed a counter.
                const ir::Type* allocated = global_type;
                std::uint32_t remaining = type_bytes(allocated);
                if (remaining == 0) {
                    remaining = 4;
                }
                for (; remaining >= 4; remaining -= 4) {
                    out << "  .word 0\n";
                }
                // Every remaining byte needs its own directive: one `.byte`
                // reserved only one byte of a 2- or 3-byte object, so the next
                // global overlapped the tail (a _Bool array or a char buffer
                // whose initialiser is written at run time).
                while (remaining > 0) {
                    out << "  .byte 0\n";
                    --remaining;
                }
            }
        }
    }

    std::size_t next_function_label = 0;
    // One protected call site of the function being emitted: the two labels that
    // bracket the call (the second is the return address the call pushes) and the
    // landing pad the unwinder enters for it.
    struct EhRegion {
        std::string start;
        std::string end;
        std::string pad;
    };
    for (const auto& function : module_.functions()) {
        if (function->declaration) {
            continue;
        }
        const std::string name = function->name;
        // Block, compare and indirect-call labels belong to one function. Two
        // functions both emitting `.Lbb0` left the assembler binding every branch
        // to whichever it saw first, so a branch could leave its own function --
        // which is how cons_puts lost its loop while its code was byte-identical
        // to a working one.
        const std::string label_tag = ".Lf" + std::to_string(next_function_label++) + "_";
        // The EH scratch is reserved only for a function that has a pad; the
        // descriptor is emitted only for a function that has an invoke. Both
        // decisions are made once, from the IR, before any slot is assigned.
        bool function_has_landing_pad = false;
        bool function_has_invoke = false;
        for (const auto& block : function->blocks) {
            for (const auto& instruction : block->instructions) {
                function_has_landing_pad =
                    function_has_landing_pad ||
                    instruction->opcode == ir::Opcode::LandingPad;
                function_has_invoke =
                    function_has_invoke || instruction->opcode == ir::Opcode::Invoke;
            }
        }
        std::vector<EhRegion> eh_regions;
        if (function->linkage == ir::Linkage::Weak) {
            out << ".weak " << name << "\n";
        } else if (function->linkage != ir::Linkage::Internal) {
            out << ".globl " << name << "\n";
        }
        out << ".text." << name << "\n";
        out << name << ":\n";
        // The entry label precedes the prologue so a disassembly has one stable
        // marker at the definition, and the definition's source line is set before
        // the first prologue instruction so every prologue byte maps to the
        // function's own line rather than to a generated-assembly line.
        out << ".L" << name << ".begin:\n";
        std::string current_debug_file;
        std::uint32_t current_debug_line = 0;
        bool current_debug_breakable = true;
        if (function->definition.valid()) {
            current_debug_file = function->definition.file;
            current_debug_line = function->definition.line;
            current_debug_breakable = function->definition.breakable;
            out << ".debug_line " << current_debug_file << " "
                << current_debug_line;
            if (!current_debug_breakable) {
                out << " 0";
            }
            out << "\n";
        } else {
            // A synthesized function may have no definition location. Its prologue
            // has no source line, so say so explicitly instead of letting the
            // assembler fall back to a generated-assembly line; the first statement
            // with a location sets one below.
            out << ".debug_line 0\n";
        }

        // The frame layout is computed once by the same function `frame_bytes()`
        // uses, so the ENTER operand and the frame reported to the inliner and to
        // `--dump-stats` cannot disagree. The slot map drives every body access,
        // every debug record and the coalesced stores below.
        const FunctionFrameLayout layout = layout_function(*function, level_);
        const auto& slot_of = layout.slots;
        const bool returns_record = layout.returns_record;
        const std::uint32_t return_pointer_slot = layout.return_pointer_slot;
        const std::uint32_t eh_scratch_slot = layout.eh_scratch_slot;
        const auto& coalesced_stores = layout.coalesced_stores;
        const auto& aggregate_destination = layout.aggregate_destination;
        const auto& caller_spills = layout.caller_spills;
        // An object of more than one word occupies a run of slots, and a slot's
        // address falls as its index rises, so the object's lowest byte sits at the
        // LAST slot of its run. Using the first slot put a twelve-byte local array
        // above FP, where it overwrote the saved frame pointer and every return
        // through that frame jumped into nothing.
        const auto alloca_offset = [&](const ir::Instruction& alloca) -> std::uint32_t {
            const auto slot = slot_of.find(&alloca);
            if (slot == slot_of.end()) {
                return 4u;
            }
            const std::uint32_t words = std::max<std::uint32_t>(
                1u, align_frame(type_bytes(alloca.allocated_type)) / 4u);
            return 4u + 4u * (slot->second + words - 1u);
        };

        // A frame access that names its operand after any prologue it needs, so a
        // deep slot is reached through R8 instead of an unencodable displacement.
        const auto frame_load = [&](const char* opcode, std::uint32_t slot,
                                    const std::string& target) {
            const std::uint32_t offset = 4u + 4u * slot;
            if (offset > 128u) {
                out << "  mov r7, r13\n";
                out << "  sub r7, #" << offset << "\n";
                out << "  " << opcode << " " << target << ", [r7]\n";
                return;
            }
            out << "  " << opcode << " " << target << ", [r13-" << offset << "]\n";
        };
        // `fst` names its register first, so it needs its own helper: passing "fst"
        // through frame_store emitted `fst [r13-52], f0`, which the assembler rejects.
        const auto frame_store_float = [&](const std::string& source, std::uint32_t slot) {
            const std::uint32_t offset = 4u + 4u * slot;
            if (offset > 128u) {
                out << "  mov r7, r13\n";
                out << "  sub r7, #" << offset << "\n";
                out << "  fst " << source << ", [r7]\n";
                return;
            }
            out << "  fst " << source << ", [r13-" << offset << "]\n";
        };
        const auto frame_store = [&](const char* opcode, std::uint32_t slot,
                                     const std::string& source) {
            const std::uint32_t offset = 4u + 4u * slot;
            if (offset > 128u) {
                out << "  mov r7, r13\n";
                out << "  sub r7, #" << offset << "\n";
                out << "  " << opcode << " [r7], " << source << "\n";
                return;
            }
            out << "  " << opcode << " [r13-" << offset << "], " << source << "\n";
        };
        // Save or restore every caller-homed value a clobbering instruction would
        // overwrite. The frame slot is the value's existing slot -- and its debug
        // home when it has one -- so a spill changes no frame offset or debug
        // record. The definition is never a point: its own lowering writes the
        // result into the home after any argument setup or copy loop. The emitter
        // only records points for calls; the allocator refuses any other wrapped
        // clobber.
        const auto emit_caller_spill = [&](const ir::Instruction* instruction,
                                           bool reload) -> bool {
            const auto found = caller_spills.find(instruction);
            if (found == caller_spills.end()) {
                return true;
            }
            for (const auto* value : found->second) {
                const auto home = layout.registers.find(value);
                const auto slot = slot_of.find(value);
                if (home == layout.registers.end() || slot == slot_of.end()) {
                    error = "kr232 backend: caller spill has no home or slot";
                    return false;
                }
                std::string reg = "r";
                reg += std::to_string(home->second);
                if (reload) {
                    frame_load("ld", slot->second, reg);
                } else if (layout.debug_home_values.count(value) == 0) {
                    // A debug home already holds the value from its definition
                    // and is not reused before the value's last use.
                    frame_store("st", slot->second, reg);
                }
            }
            return true;
        };
        const std::uint32_t frame = layout.frame;
        // The debugger-facing description of this function. The display name is
        // what a caller shows (ADR 0030); the symbol is what V/K/W name the
        // function by. The assembler makes the bridge's begin/end labels itself,
        // per object, so two translation units that both define an internal
        // `helper` cannot resolve to one another's range.
        const std::string display_name =
            function->debug_name.empty() ? name : function->debug_name;
        const std::string result_type =
            function->type != nullptr && function->type->return_type != nullptr
                ? debug_type_name(function->type->return_type)
                : std::string("void");
        // A display name such as `S::operator bool` contains a space; quote it
        // so the assembler reads one display field and the value survives into
        // the F record and KDBG.
        out << ".debug_function " << krc::debug::encode_debug_name(display_name)
            << " " << name << " " << frame << " " << result_type << "\n";
        out << "  enter #" << frame << ", #0\n";
        for (std::uint32_t reg = 8; reg <= 12; ++reg) {
            if (reg == 11 ||
                (layout.saved_register_mask & (1u << (reg - 8))) == 0) {
                continue;
            }
            const std::uint32_t saved_offset =
                4u + 4u * layout.saved_register_slots[reg - 8];
            out << "  st [r13-" << saved_offset << "], r" << reg << "\n";
        }
        // Local variables for the debug bridge: a frame offset the debugger adds to
        // the frame base it unwound. Only a source variable is recorded -- the IR
        // names one `<variable>.addr` (or `<variable>.addr.<n>` when a shadowed
        // name needed a unique alloca) -- so a compiler temporary such as
        // `argument.copy` never becomes a row in a Variables window, and a later
        // pass may promote one without leaving a record on a dead slot
        // (docs/symbols.md:195-199). A parameter's home is the copy IRGen makes in
        // its `<parameter>.addr` alloca, so parameters are recorded the same way;
        // the name set here is what makes each record unique and what gives W its
        // `param`/`local` kind.
        std::unordered_set<std::string> parameter_names;
        for (const auto& parameter : function->parameters) {
            parameter_names.insert(parameter->name);
        }
        std::unordered_set<std::string> debug_variable_names;
        // A by-value record parameter travels as a hidden pointer (ADR 0066) and
        // IRGen spills that pointer to a compiler-private `<parameter>.indirect`
        // slot; an indirect variable record (v1.2, ADR 0067) lets the debugger
        // dereference the slot and show the live object. The marker, not the
        // pointer type, is what tells this parameter from an ordinary pointer such
        // as `this`.
        for (const auto& parameter : function->parameters) {
            const auto* type = parameter->type;
            if (!type || type->kind != ir::TypeKind::Pointer || !type->element) {
                continue;
            }
            const ir::Instruction* indirect_home = nullptr;
            for (const auto& block : function->blocks) {
                for (const auto& member : block->instructions) {
                    if (member && member->opcode == ir::Opcode::Alloca &&
                        member->allocated_type == type &&
                        member->name == parameter->name + ".indirect") {
                        indirect_home = member.get();
                    }
                }
            }
            if (indirect_home == nullptr) {
                continue;
            }
            const auto slot = slot_of.find(indirect_home);
            if (slot == slot_of.end()) {
                continue;
            }
            if (!debug_variable_names.insert(function->name + "." + parameter->name)
                     .second) {
                continue;
            }
            add_debug_type(type->element);
            // The home is one pointer word: the same `4 + 4 * slot` displacement
            // a one-word object uses, with the object's lowest byte in the last
            // slot of its run (a pointer is one slot).
            const auto displacement =
                4u + 4u * static_cast<std::uint32_t>(slot->second);
            out << ".debug_var_indirect " << name << " " << parameter->name << " "
                << static_cast<long>(0) - static_cast<long>(displacement) << " "
                << debug_type_name(type->element) << " " << type_bytes(type->element)
                << "\n";
            out << ".debug_varinfo " << name << " " << parameter->name << " param "
                << name << " 0x0\n";
        }
        for (const auto& block : function->blocks) {
            for (const auto& instruction : block->instructions) {
                if (instruction->opcode != ir::Opcode::Alloca ||
                    !instruction->allocated_type) {
                    continue;
                }
                const auto slot = slot_of.find(instruction.get());
                if (slot == slot_of.end()) {
                    continue;
                }
                // `x.addr` is the source variable `x`. A shadowed declaration's
                // alloca carries a numeric suffix after the marker (`x.addr.4`),
                // which stays in the name so the second record is distinguishable;
                // the marker itself is removed either way. The detector reads the
                // same name, so a coalesced alloca always has this record.
                const auto recorded_name = recorded_variable_name(instruction->name);
                if (!recorded_name) {
                    continue;
                }
                const std::string& variable = *recorded_name;
                if (!debug_variable_names.insert(variable).second) {
                    continue;
                }
                out << ".debug_var " << name << " " << variable << " "
                    << static_cast<long>(0) - static_cast<long>(alloca_offset(*instruction))
                    << " " << debug_type_name(instruction->allocated_type) << " "
                    << type_bytes(instruction->allocated_type) << "\n";
                out << ".debug_varinfo " << name << " " << variable << " "
                    << (parameter_names.count(variable) != 0 ? "param" : "local")
                    << " " << name << " 0x0\n";
            }
        }
        if (returns_record) {
            frame_store("st", return_pointer_slot, "r6");
        }
        // Fixed arguments arrive in R2-R5, except floating-point ones, which
        // arrive in F0-F3 and are spilled to their slots with `fst`. Arguments
        // past the first four of either file are read from the contiguous stack
        // area at [FP+8], four bytes for an integer and eight for a floating
        // value (docs/abi-kr232.md; ADR 0057's variadic exception is below).
        // A variadic function remains the exception: every argument arrives in
        // an eight-byte stack slot from [FP+8].
        const bool variadic_function = function->type != nullptr && function->type->variadic;
        const auto fixed_arguments =
            variadic_function || function->type == nullptr
                ? std::vector<Kr232FixedArgument>{}
                : classify_kr232_fixed_arguments(function->type->parameters);
        for (std::size_t i = 0; i < function->parameters.size(); ++i) {
            const auto slot = slot_of.at(function->parameters[i].get());
            const ir::Type* type = function->parameters[i]->type;
            const bool is_float = type != nullptr && type->kind == ir::TypeKind::Float;
            if (variadic_function) {
                const std::uint32_t incoming = 8u + 8u * static_cast<std::uint32_t>(i);
                if (is_float) {
                    out << "  fld f0, [r13+" << incoming << "]\n";
                    frame_store_float("f0", slot);
                } else {
                    out << "  ld r5, [r13+" << incoming << "]\n";
                    frame_store("st", slot, "r5");
                }
                continue;
            }
            if (i < fixed_arguments.size() && fixed_arguments[i].in_register) {
                if (is_float) {
                    frame_store_float(
                        "f" + std::to_string(fixed_arguments[i].register_index),
                        slot);
                } else {
                    frame_store(
                        "st", slot,
                        "r" + std::to_string(2u + fixed_arguments[i].register_index));
                }
                continue;
            }
            const std::uint32_t incoming =
                8u + (i < fixed_arguments.size()
                          ? fixed_arguments[i].stack_offset
                          : static_cast<std::uint32_t>(4 * i));
            if (is_float) {
                out << "  fld f0, [r13+" << incoming << "]\n";
                frame_store_float("f0", slot);
            } else {
                out << "  ld r5, [r13+" << incoming << "]\n";
                frame_store("st", slot, "r5");
            }
        }

        std::uint32_t next_compare = 0;
        std::uint32_t next_copy = 0;
        std::unordered_map<const ir::BasicBlock*, std::size_t> block_index;
        for (std::size_t i = 0; i < function->blocks.size(); ++i) {
            block_index.emplace(function->blocks[i].get(), i);
        }
        // A block whose only instruction is `br` is a trampoline. Redirect every
        // branch through it and omit it, so a condition can branch straight to the
        // real successor instead of `bne trampoline; bra next; trampoline: bra real`.
        std::unordered_map<const ir::BasicBlock*, const ir::BasicBlock*> block_alias;
        for (const auto& block : function->blocks) {
            if (!block || block->instructions.size() != 1 ||
                block->instructions.front() == nullptr ||
                block->instructions.front()->opcode != ir::Opcode::Br ||
                block->instructions.front()->successors.size() != 1) {
                continue;
            }
            const ir::BasicBlock* target =
                block->instructions.front()->successors.front();
            if (target != nullptr && target != block.get()) {
                block_alias.emplace(block.get(), target);
            }
        }
        std::unordered_set<const ir::BasicBlock*> block_alias_cycle;
        for (const auto& [source, target] : block_alias) {
            std::unordered_set<const ir::BasicBlock*> seen;
            const ir::BasicBlock* at = target;
            bool cycle = false;
            while (at != nullptr) {
                if (at == source || !seen.insert(at).second) {
                    cycle = true;
                    break;
                }
                const auto next = block_alias.find(at);
                if (next == block_alias.end()) {
                    break;
                }
                at = next->second;
            }
            if (cycle) {
                block_alias_cycle.insert(source);
            }
        }
        for (const auto* cycle : block_alias_cycle) {
            block_alias.erase(cycle);
        }
        const auto resolved_block = [&](const ir::BasicBlock* block) {
            const ir::BasicBlock* at = block;
            while (at != nullptr) {
                const auto alias = block_alias.find(at);
                if (alias == block_alias.end()) {
                    break;
                }
                at = alias->second;
            }
            return at;
        };
        const auto block_label = [&](const ir::BasicBlock* block) {
            return label_tag + "bb" +
                   std::to_string(block_index[resolved_block(block)]);
        };
        std::unordered_set<const ir::BasicBlock*> skipped_blocks;
        for (const auto& [source, target] : block_alias) {
            skipped_blocks.insert(source);
        }
        // A block whose last instruction is a branch can fall into the next
        // emitted block. Choose an order that makes one successor of each
        // conditional branch -- and the target of each unconditional branch --
        // the following block, so the emitter drops the extra `bra`. The IR
        // order is the baseline and is kept whenever the trace saves no branch.
        // EH functions keep the IR order: landing pads are entered by the
        // unwinder, not by a CFG edge, and the descriptor labels stay valid in
        // either order. Instructions inside a block are never reordered, so each
        // instruction keeps its debug line; only block addresses move.
        std::vector<const ir::BasicBlock*> emission_order;
        {
            std::unordered_set<const ir::BasicBlock*> printed;
            for (const auto& block : function->blocks) {
                if (block && skipped_blocks.count(block.get()) == 0) {
                    printed.insert(block.get());
                }
            }
            std::vector<const ir::BasicBlock*> ir_order;
            ir_order.reserve(printed.size());
            for (const auto& block : function->blocks) {
                if (block && printed.count(block.get()) != 0) {
                    ir_order.push_back(block.get());
                }
            }
            emission_order = ir_order;
            const bool eh_function =
                function_has_landing_pad || function_has_invoke;
            if (!eh_function && ir_order.size() > 1) {
                std::unordered_map<const ir::BasicBlock*, std::size_t> index;
                for (std::size_t position = 0;
                     position < function->blocks.size(); ++position) {
                    if (function->blocks[position]) {
                        index.emplace(function->blocks[position].get(),
                                      position);
                    }
                }
                std::unordered_map<const ir::BasicBlock*,
                                   std::vector<const ir::BasicBlock*>>
                    successors;
                for (const auto* block : printed) {
                    std::vector<const ir::BasicBlock*> reachable;
                    if (block != nullptr && !block->instructions.empty()) {
                        const auto* terminator =
                            block->instructions.back().get();
                        if (terminator != nullptr &&
                            terminator->opcode == ir::Opcode::Br) {
                            if (!terminator->successors.empty()) {
                                const auto* target = resolved_block(
                                    terminator->successors[0]);
                                if (target != nullptr &&
                                    printed.count(target) != 0) {
                                    reachable.push_back(target);
                                }
                            }
                        } else if (terminator != nullptr &&
                                   terminator->opcode ==
                                       ir::Opcode::CondBr) {
                            for (std::size_t branch = 0;
                                 branch < terminator->successors.size() &&
                                 branch < 2;
                                 ++branch) {
                                const auto* target =
                                    resolved_block(terminator->successors[branch]);
                                if (target != nullptr &&
                                    printed.count(target) != 0 &&
                                    std::find(reachable.begin(),
                                              reachable.end(),
                                              target) == reachable.end()) {
                                    reachable.push_back(target);
                                }
                            }
                        }
                    }
                    successors.emplace(block, std::move(reachable));
                }
                // Branch instructions the emitter would produce for an order:
                // a conditional branch costs one when either successor follows
                // and two otherwise; an unconditional one costs one when its
                // target does not follow.
                const auto layout_cost =
                    [&](const std::vector<const ir::BasicBlock*>& order) {
                        std::size_t cost = 0;
                        for (std::size_t position = 0;
                             position < order.size(); ++position) {
                            const auto* block = order[position];
                            if (block == nullptr ||
                                block->instructions.empty()) {
                                continue;
                            }
                            const auto* terminator =
                                block->instructions.back().get();
                            if (terminator == nullptr) {
                                continue;
                            }
                            const auto* following =
                                position + 1 < order.size()
                                    ? order[position + 1]
                                    : nullptr;
                            if (terminator->opcode == ir::Opcode::CondBr) {
                                if (terminator->successors.size() < 2) {
                                    continue;
                                }
                                const auto* true_target = resolved_block(
                                    terminator->successors[0]);
                                const auto* false_target = resolved_block(
                                    terminator->successors[1]);
                                if (true_target == false_target) {
                                    cost += following == true_target ? 0u : 1u;
                                } else {
                                    cost += (following == true_target ||
                                             following == false_target)
                                                ? 1u
                                                : 2u;
                                }
                            } else if (terminator->opcode ==
                                       ir::Opcode::Br) {
                                if (terminator->successors.empty()) {
                                    continue;
                                }
                                if (following != resolved_block(
                                                    terminator->successors[0])) {
                                    ++cost;
                                }
                            }
                        }
                        return cost;
                    };
                // Prefer the successor whose single-successor chain is longest:
                // that keeps the most fall-through edges in one trace. Ties go
                // to the earlier IR block, keeping the order deterministic and
                // close to the source order.
                const auto chain_length =
                    [&](const ir::BasicBlock* start,
                        const std::unordered_set<const ir::BasicBlock*>&
                            placed) {
                        std::size_t length = 0;
                        std::unordered_set<const ir::BasicBlock*> seen;
                        const ir::BasicBlock* node = start;
                        while (node != nullptr && length < 64 &&
                               seen.insert(node).second &&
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
                const auto append_trace =
                    [&](const ir::BasicBlock* start) {
                        const ir::BasicBlock* node = start;
                        while (node != nullptr &&
                               printed.count(node) != 0 &&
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
                                    [&](const ir::BasicBlock* left,
                                        const ir::BasicBlock* right) {
                                        const auto left_length =
                                            chain_length(left, placed);
                                        const auto right_length =
                                            chain_length(right, placed);
                                        if (left_length != right_length) {
                                            return left_length > right_length;
                                        }
                                        return index[left] < index[right];
                                    });
                            }
                            node = candidates.front();
                        }
                    };
                // The function's entry label and prologue fall into the entry
                // block, so it stays first.
                const auto* entry =
                    !function->blocks.empty()
                        ? resolved_block(function->blocks.front().get())
                        : nullptr;
                if (entry != nullptr && printed.count(entry) != 0) {
                    append_trace(entry);
                }
                for (const auto* block : ir_order) {
                    if (placed.count(block) == 0) {
                        append_trace(block);
                    }
                }
                // Keep the IR order unless the trace removes at least one
                // branch instruction; a tie leaves debug layout untouched.
                if (layout_cost(trace) < layout_cost(ir_order)) {
                    emission_order = std::move(trace);
                }
            }
        }
        // A comparison whose only reader is a conditional branch does not need a
        // materialized boolean. Emit the compare and branch in the CondBr itself
        // and skip the dead ICmp; this removes the false/true move pairs and the
        // short jump around them.
        std::unordered_map<const ir::Value*, std::size_t> use_count;
        for (const auto& block : function->blocks) {
            if (!block) continue;
            for (const auto& instruction : block->instructions) {
                if (!instruction) continue;
                for (const ir::Value* operand_value : instruction->operands) {
                    if (operand_value != nullptr) ++use_count[operand_value];
                }
            }
        }
        std::unordered_set<const ir::Instruction*> direct_icmp;
        for (const auto& block : function->blocks) {
            if (!block) continue;
            for (const auto& instruction : block->instructions) {
                if (!instruction || instruction->opcode != ir::Opcode::CondBr ||
                    instruction->operands.empty()) {
                    continue;
                }
                const auto* condition =
                    dynamic_cast<const ir::Instruction*>(instruction->operands[0]);
                if (condition != nullptr && condition->opcode == ir::Opcode::ICmp &&
                    condition->operands.size() >= 2 && use_count[condition] == 1) {
                    direct_icmp.insert(condition);
                }
            }
        }
        // R0 and R1 read as the constants 0 and 1 and need no materialisation.
        // A consumer that can name them directly (a store source, an ALU
        // operand, one side of a compare) skips the `mov` into a scratch.
        const auto constant_register = [](const ir::Value* value) -> const char* {
            if (value == nullptr) {
                return nullptr;
            }
            if (value->kind == ir::ValueKind::ConstantNull) {
                return "r0";
            }
            if (const auto* constant =
                    dynamic_cast<const ir::ConstantInt*>(value);
                constant != nullptr &&
                (constant->value == 0 || constant->value == 1)) {
                return constant->value == 0 ? "r0" : "r1";
            }
            return nullptr;
        };
        // The constant names are exactly "r0" and "r1". Build the string from
        // its two characters; assigning a const char* to std::string at -O3
        // trips GCC 12's spurious -Wrestrict in the inlined assign path.
        const auto constant_source = [](const char* constant) {
            std::string text;
            text.reserve(2);
            text.push_back(constant[0]);
            text.push_back(constant[1]);
            return text;
        };
        // The register home the allocator gave a value, if any. Only R2/R4/R5
        // and R8/R9/R10/R12 are allocation colours, so a home is never one of
        // the fixed scratches R6/R7 or a constant register.
        const auto allocated_home = [&](const ir::Value* value)
            -> std::optional<unsigned> {
            if (value == nullptr) {
                return std::nullopt;
            }
            const auto found = layout.registers.find(value);
            if (found == layout.registers.end()) {
                return std::nullopt;
            }
            return found->second;
        };
        const auto zero_into = [&](unsigned reg) {
            if (reg != 0) {
                out << "  mov r" << reg << ", r0\n";
            }
        };
        const auto one_into = [&](unsigned reg) {
            if (reg != 0) {
                out << "  mov r" << reg << ", r1\n";
            }
        };
        const auto materialize = [&](const ir::Value* value, unsigned reg) {
            if (value == nullptr) {
                zero_into(reg);
                return;
            }
            if (const auto* constant = dynamic_cast<const ir::ConstantInt*>(value)) {
                if (constant->value == 0) {
                    zero_into(reg);
                } else if (constant->value == 1) {
                    one_into(reg);
                } else {
                    out << "  ld r" << reg << ", #" << constant->value << "\n";
                }
                return;
            }
            if (const auto* global = dynamic_cast<const ir::GlobalVariable*>(value)) {
                out << "  ld r" << reg << ", #" << global->name << "\n";
                return;
            }
            // A function is an address too: a lambda converted to a function
            // pointer, or any address-taken function, reaches here through the
            // `bitcast` that types the pointer. Without this branch the value
            // fell through to the slot lookup, found none, and materialised a
            // literal zero, so the indirect call jumped to address 0.
            if (value->kind == ir::ValueKind::Function) {
                out << "  ld r" << reg << ", #" << value->name << "\n";
                return;
            }
            // An alloca's value is its address, which is FP-relative. A cast or a
            // member GEP built on an alloca reaches here, and reading a slot would
            // hand the caller the alloca's contents instead of its address.
            if (const auto* instruction = dynamic_cast<const ir::Instruction*>(value)) {
                if (instruction->opcode == ir::Opcode::Alloca) {
                    const auto alloca_slot = slot_of.find(value);
                    if (alloca_slot != slot_of.end()) {
                        out << "  mov r" << reg << ", r13\n";
                        out << "  sub r" << reg << ", #" << alloca_offset(*instruction)
                            << "\n";
                        return;
                    }
                }
            }
            const auto allocated = layout.registers.find(value);
            if (allocated != layout.registers.end()) {
                if (allocated->second != reg) {
                    out << "  mov r" << reg << ", r" << allocated->second << "\n";
                }
                return;
            }
            const auto slot = slot_of.find(value);
            if (slot == slot_of.end()) {
                zero_into(reg);
                return;
            }
            frame_load("ld", slot->second, "r" + std::to_string(reg));
        };
        // CMP can name a constant register directly. Without this, `x != 0`
        // materialized R0 into R7 and compared against R7, paying a move for the
        // most common comparison in the generated code.
        const auto compare_second_register = [&](const ir::Value* value) -> unsigned {
            if (const char* constant = constant_register(value)) {
                return constant[1] == '0' ? 0u : 1u;
            }
            if (const auto home = allocated_home(value)) {
                return *home;
            }
            materialize(value, kSecondReg);
            return kSecondReg;
        };
        // The left side of a compare: a constant register when the value is 0
        // or 1, its allocated home when it has one, otherwise the value scratch
        // loaded by `materialize`.
        const auto compare_first_register = [&](const ir::Value* value) -> unsigned {
            if (const char* constant = constant_register(value)) {
                return constant[1] == '0' ? 0u : 1u;
            }
            if (const auto home = allocated_home(value)) {
                return *home;
            }
            materialize(value, kValueReg);
            return kValueReg;
        };
        const auto displacement_suffix = [](std::int64_t value) -> std::string {
            // Build the sign+digits text without operator+ on a temporary:
            // GCC 12 at -O3 reports a spurious -Wrestrict in the inlined
            // std::string code for the literal + std::to_string form.
            std::string suffix;
            if (value > 0) {
                suffix = "+";
                suffix += std::to_string(value);
                return suffix;
            }
            if (value < 0) {
                suffix = "-";
                suffix += std::to_string(-value);
                return suffix;
            }
            return {};
        };
        // A load or store address: FP-relative for an alloca, R8 for a computed
        // pointer. Naming R8 keeps the address out of the value register.
        const auto address_of = [&](const ir::Value* value) -> std::string {
            if (const auto* instruction = dynamic_cast<const ir::Instruction*>(value)) {
                if (instruction->opcode == ir::Opcode::Alloca) {
                    const auto slot = slot_of.find(value);
                    if (slot != slot_of.end()) {
                        const std::uint32_t offset = alloca_offset(*instruction);
                        if (offset > 128u) {
                            // A d8 displacement cannot reach a slot this deep: form the
                            // address in R8, the register the backend keeps as its
                            // address scratch.
                            out << "  mov r7, r13\n";
                            out << "  sub r7, #" << offset << "\n";
                            return "[r7]";
                        }
                        return "[r13-" + std::to_string(offset) + "]";
                    }
                }
            }
            materialize(value, kAddressReg);
            return "[r7]";
        };
        // A floating-point value is two words in a slot; a constant is loaded from
        // its own .data entry, emitted in `fp_constants`.
        const auto materialize_float = [&](const ir::Value* value, unsigned fregister) {
            if (const auto* constant = dynamic_cast<const ir::ConstantFloat*>(value)) {
                std::ostringstream label;
                label << fp_label(constant->value);
                out << "  ld r" << kAddressReg << ", #" << label.str() << "\n";
                out << "  fld f" << fregister << ", [r" << kAddressReg << "]\n";
                return;
            }
            const auto slot = slot_of.find(value);
            if (slot == slot_of.end()) {
                zero_into(kAddressReg);
                out << "  fld f" << fregister << ", [r" << kAddressReg << "]\n";
                return;
            }
            out << "  mov r" << kAddressReg << ", r13\n";
            out << "  sub r" << kAddressReg << ", #" << (4u + 4u * slot->second) << "\n";
            out << "  fld f" << fregister << ", [r" << kAddressReg << "]\n";
        };        const auto store_result = [&](const ir::Instruction* instruction, unsigned reg) {
            if (instruction->type != nullptr && instruction->type->kind != ir::TypeKind::Void) {
                const auto allocated = layout.registers.find(instruction);
                if (allocated != layout.registers.end()) {
                    if (allocated->second != reg) {
                        out << "  mov r" << allocated->second << ", r" << reg << "\n";
                    }
                    if (layout.debug_home_values.count(instruction) != 0) {
                        const auto slot = slot_of.find(instruction);
                        if (slot != slot_of.end()) {
                            frame_store("st", slot->second,
                                        "r" + std::to_string(allocated->second));
                        }
                    }
                    return;
                }
                const auto slot = slot_of.find(instruction);
                if (slot != slot_of.end()) {
                    frame_store("st", slot->second, "r" + std::to_string(reg));
                }
            }
        };

        std::unordered_map<const ir::Value*, std::size_t> address_uses;
        for (const auto& block : function->blocks) {
            for (const auto& instruction : block->instructions) {
                for (const auto* operand : instruction->operands) {
                    if (operand) {
                        ++address_uses[operand];
                    }
                }
            }
        }
        // All uses, including PHI incoming edges, which are not in `operands`.
        // A folded load requires its GEP (and any cast it elides) to have no
        // other use anywhere.
        std::unordered_map<const ir::Value*, std::size_t> value_uses = address_uses;
        for (const auto& block : function->blocks) {
            for (const auto& instruction : block->instructions) {
                for (const auto& incoming : instruction->incoming) {
                    if (incoming.first != nullptr) {
                        ++value_uses[incoming.first];
                    }
                }
            }
        }
        std::unordered_map<const ir::Instruction*, const ir::Instruction*>
            instruction_previous;
        for (const auto& block : function->blocks) {
            const ir::Instruction* prior = nullptr;
            for (const auto& instruction : block->instructions) {
                if (prior != nullptr) {
                    instruction_previous.emplace(instruction.get(), prior);
                }
                prior = instruction.get();
            }
            prior = nullptr;
        }
        // An alloca whose address escapes (passed to a call, stored, compared,
        // returned, or taken through a non-identity conversion) or is formed
        // indirectly by a multi-use cast/GEP must keep its memory accesses
        // indirect. The text frame-alias analysis knows the object base
        // escapes, but a direct `[r13-N]` access to an interior word would look
        // like an unrelated slot and dead-store elimination could remove a copy
        // that the escaping pointer reads. An alloca whose only accesses are
        // direct slots or single-use constant GEPs the folders will name is safe
        // to access directly.
        std::unordered_set<const ir::Value*> escaped_allocas;
        {
            std::unordered_map<const ir::Value*, const ir::Value*> alloca_root;
            for (const auto& block : function->blocks) {
                if (block == nullptr) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (instruction != nullptr &&
                        instruction->opcode == ir::Opcode::Alloca) {
                        alloca_root.emplace(instruction.get(), instruction.get());
                    }
                }
            }
            bool changed = true;
            while (changed) {
                changed = false;
                for (const auto& block : function->blocks) {
                    if (block == nullptr) {
                        continue;
                    }
                    for (const auto& instruction : block->instructions) {
                        if (instruction == nullptr ||
                            instruction->operands.empty() ||
                            instruction->operands[0] == nullptr) {
                            continue;
                        }
                        const bool derived =
                            (instruction->opcode == ir::Opcode::GetElementPtr &&
                             !instruction->operands.empty()) ||
                            is_pointer_identity_cast(instruction.get());
                        if (!derived) {
                            continue;
                        }
                        const auto root =
                            alloca_root.find(instruction->operands[0]);
                        if (root != alloca_root.end() &&
                            alloca_root.emplace(instruction.get(),
                                                root->second).second) {
                            changed = true;
                        }
                    }
                }
            }
            const auto escape_use = [&](const ir::Value* value) {
                const auto root = alloca_root.find(value);
                if (root != alloca_root.end()) {
                    escaped_allocas.insert(root->second);
                }
            };
            for (const auto& block : function->blocks) {
                if (block == nullptr) {
                    continue;
                }
                for (const auto& instruction : block->instructions) {
                    if (instruction == nullptr) {
                        continue;
                    }
                    for (std::size_t index = 0;
                         index < instruction->operands.size(); ++index) {
                        const ir::Value* operand = instruction->operands[index];
                        if (operand == nullptr ||
                            alloca_root.count(operand) == 0) {
                            continue;
                        }
                        const bool address_use =
                            (instruction->opcode == ir::Opcode::Load &&
                             index == 0) ||
                            (instruction->opcode == ir::Opcode::Store &&
                             index == 1) ||
                            (instruction->opcode ==
                                 ir::Opcode::GetElementPtr &&
                             index == 0) ||
                            (instruction->opcode == ir::Opcode::BitCast &&
                             index == 0 &&
                             is_pointer_identity_cast(instruction.get()));
                        if (!address_use) {
                            escape_use(operand);
                            continue;
                        }
                        const auto* derived =
                            dynamic_cast<const ir::Instruction*>(operand);
                        if (derived == nullptr) {
                            continue;
                        }
                        if (instruction->opcode == ir::Opcode::Load ||
                            instruction->opcode == ir::Opcode::Store) {
                            // A direct frame access is only safe when the
                            // address names the alloca or a single-use
                            // constant GEP in the same block that the address
                            // folders will handle. Anything else forms the
                            // object address at run time, and a direct interior
                            // access would be invisible to its alias.
                            const auto* memory_type =
                                instruction->opcode == ir::Opcode::Load
                                    ? instruction->type
                                    : instruction->operands[0]->type;
                            const bool unsupported_type =
                                memory_type != nullptr &&
                                (memory_type->kind == ir::TypeKind::Float ||
                                 memory_type->kind == ir::TypeKind::Struct ||
                                 memory_type->kind == ir::TypeKind::Union ||
                                 memory_type->kind == ir::TypeKind::Array);
                            if (derived->opcode == ir::Opcode::BitCast) {
                                escape_use(operand);
                            } else if (derived->opcode ==
                                       ir::Opcode::GetElementPtr) {
                                const bool other_block =
                                    derived->parent != instruction->parent;
                                const bool coalesced_store =
                                    instruction->opcode ==
                                        ir::Opcode::Store &&
                                    coalesced_stores.count(instruction.get()) !=
                                        0;
                                const ir::Value* gep_base =
                                    derived->operands.empty()
                                        ? nullptr
                                        : derived->operands[0];
                                const ir::Instruction* base_cast =
                                    dynamic_cast<
                                        const ir::Instruction*>(gep_base);
                                while (is_pointer_identity_cast(base_cast)) {
                                    gep_base = base_cast->operands[0];
                                    base_cast = dynamic_cast<
                                        const ir::Instruction*>(gep_base);
                                }
                                const auto* gep_base_instruction =
                                    dynamic_cast<const ir::Instruction*>(
                                        gep_base);
                                const bool chained_store =
                                    instruction->opcode ==
                                        ir::Opcode::Store &&
                                    gep_base_instruction != nullptr &&
                                    gep_base_instruction->opcode ==
                                        ir::Opcode::GetElementPtr;
                                if (other_block || unsupported_type ||
                                    coalesced_store || chained_store) {
                                    escape_use(operand);
                                }
                            }
                        }
                    }
                    for (const auto& incoming : instruction->incoming) {
                        if (incoming.first != nullptr &&
                            alloca_root.count(incoming.first) != 0) {
                            escape_use(incoming.first);
                        }
                    }
                }
            }
            // A derived GEP that is not a single-use constant offset, or a
            // pointer identity cast that is used more than once, cannot be
            // folded away; its address is formed at run time.
            for (const auto& [value, root] : alloca_root) {
                const auto* derived =
                    dynamic_cast<const ir::Instruction*>(value);
                if (derived == nullptr || derived == root) {
                    continue;
                }
                if (is_pointer_identity_cast(derived)) {
                    if (value_uses[derived] != 1u) {
                        escaped_allocas.insert(root);
                    }
                } else if (derived->opcode == ir::Opcode::GetElementPtr) {
                    if (!constant_gep_offset(derived) ||
                        value_uses[derived] != 1u) {
                        escaped_allocas.insert(root);
                    }
                }
            }
        }
        const bool returns_float =
            function->type != nullptr && function->type->return_type != nullptr &&
            function->type->return_type->kind == ir::TypeKind::Float;
        // True when an instruction strictly between `begin` and `end` in the
        // block overwrites a register home. The allocator keeps the base's home
        // distinct from every value live at the GEP, but the GEP is the base's
        // last IR use; a later value may share the colour, so a deferred fold
        // must check for an intervening write. Calls and aggregate copies write
        // caller registers outside their own result home and are included.
        const auto home_clobbered_between =
            [&](const ir::BasicBlock* block, std::size_t begin,
                std::size_t end, unsigned home) -> bool {
            if (block == nullptr) {
                return false;
            }
            for (std::size_t position = begin + 1; position < end; ++position) {
                const auto& member = block->instructions[position];
                if (member == nullptr) {
                    continue;
                }
                const auto found = layout.registers.find(member.get());
                if (found != layout.registers.end() && found->second == home) {
                    return true;
                }
                if (instruction_clobbers_caller_register(
                        *member, home, returns_record, returns_float)) {
                    return true;
                }
            }
            return false;
        };
        // A scalar instruction whose no-home lowering leaves its result in R6
        // (the value scratch). A base folded into a store address through R6
        // must be defined by one of these and must not be an aggregate or a
        // floating-point value, whose result lives elsewhere.
        const auto scratch_result_opcode = [](const ir::Instruction* instr) {
            if (instr == nullptr || instr->type == nullptr) {
                return false;
            }
            const auto kind = instr->type->kind;
            if (kind == ir::TypeKind::Float ||
                kind == ir::TypeKind::Struct ||
                kind == ir::TypeKind::Union ||
                kind == ir::TypeKind::Array ||
                type_bytes(instr->type) > 4u) {
                return false;
            }
            switch (instr->opcode) {
                case ir::Opcode::Load:
                case ir::Opcode::GetElementPtr:
                case ir::Opcode::Trunc:
                case ir::Opcode::ZExt:
                case ir::Opcode::SExt:
                case ir::Opcode::BitCast:
                case ir::Opcode::PtrToInt:
                case ir::Opcode::IntToPtr:
                case ir::Opcode::FPToSI:
                case ir::Opcode::FPToUI:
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
                case ir::Opcode::ICmp:
                case ir::Opcode::FCmp:
                case ir::Opcode::Call:
                    return true;
                default:
                    return false;
            }
        };
        // A folded store reads its GEP base directly. A pointer-to-pointer
        // bitcast that exists only to type that base needs no value of its own:
        // follow it to its operand and skip its spill/reload.
        std::unordered_map<const ir::Instruction*, const ir::Value*> folded_geps;
        std::unordered_set<const ir::Instruction*> folded_casts;
        for (const auto& block : function->blocks) {
            for (std::size_t index = 1; index < block->instructions.size(); ++index) {
                const auto& instruction = block->instructions[index];
                if (instruction->opcode != ir::Opcode::Store) {
                    continue;
                }
                const auto* type = instruction->operands[0]->type;
                if (!type || type->kind == ir::TypeKind::Float ||
                    type->kind == ir::TypeKind::Struct ||
                    type->kind == ir::TypeKind::Union ||
                    type->kind == ir::TypeKind::Array) {
                    continue;
                }
                const auto* gep = dynamic_cast<const ir::Instruction*>(
                    instruction->operands[1]);
                if (!gep || gep->opcode != ir::Opcode::GetElementPtr ||
                    gep->operands.size() != 2 || !gep->source_type ||
                    address_uses[gep] != 1 ||
                    type_bytes(gep->source_type) != 1) {
                    continue;
                }
                std::size_t previous = index;
                bool adjacent = false;
                while (previous > 0) {
                    --previous;
                    if (block->instructions[previous].get() == gep) {
                        adjacent = true;
                        break;
                    }
                    const auto opcode = block->instructions[previous]->opcode;
                    if (opcode != ir::Opcode::Trunc &&
                        opcode != ir::Opcode::ZExt &&
                        opcode != ir::Opcode::SExt &&
                        opcode != ir::Opcode::BitCast) {
                        break;
                    }
                }
                if (!adjacent) {
                    continue;
                }
                const auto* offset =
                    dynamic_cast<const ir::ConstantInt*>(gep->operands[1]);
                if (!offset) {
                    continue;
                }
                const ir::Value* base = gep->operands[0];
                const ir::Instruction* expected_next = gep;
                while (optimizes(level_)) {
                    const auto* cast =
                        dynamic_cast<const ir::Instruction*>(base);
                    if (cast == nullptr || instruction_previous[expected_next] != cast ||
                        cast->opcode != ir::Opcode::BitCast ||
                        cast->operands.size() != 1 ||
                        cast->operands[0] == nullptr ||
                        cast->operands[0]->type == nullptr ||
                        cast->type == nullptr ||
                        address_uses[cast] != 1 ||
                        cast->operands[0]->type->kind != ir::TypeKind::Pointer ||
                        cast->type->kind != ir::TypeKind::Pointer ||
                        type_bytes(cast->operands[0]->type) !=
                            type_bytes(cast->type)) {
                        break;
                    }
                    folded_casts.insert(cast);
                    expected_next = cast;
                    base = cast->operands[0];
                }
                folded_geps.emplace(gep, base);
            }
        }
        // Longer-range folded stores. The folded-store path above requires the
        // GEP next to the store and only names a base home; a GEP separated from
        // its store by safe work, an alloca base, or a base left in R6 by the
        // immediately preceding definition can name the address at the store too.
        enum class DirectStoreMode { Home, Frame, Scratch, Stable };
        struct DirectStoreAddress {
            const ir::Value* base = nullptr;
            std::int64_t offset = 0;
            DirectStoreMode mode = DirectStoreMode::Home;
        };
        std::unordered_map<const ir::Instruction*, DirectStoreAddress>
            direct_stores;
        for (const auto& block : function->blocks) {
            if (block == nullptr) {
                continue;
            }
            for (std::size_t index = 1; index < block->instructions.size();
                 ++index) {
                const auto& instruction = block->instructions[index];
                if (instruction == nullptr ||
                    instruction->opcode != ir::Opcode::Store ||
                    instruction->operands.size() < 2 ||
                    coalesced_stores.count(instruction.get()) != 0) {
                    continue;
                }
                const auto* type = instruction->operands[0] != nullptr
                                       ? instruction->operands[0]->type
                                       : nullptr;
                if (!type || type->kind == ir::TypeKind::Float ||
                    type->kind == ir::TypeKind::Struct ||
                    type->kind == ir::TypeKind::Union ||
                    type->kind == ir::TypeKind::Array) {
                    continue;
                }
                const auto* gep = dynamic_cast<const ir::Instruction*>(
                    instruction->operands[1]);
                if (gep == nullptr ||
                    gep->opcode != ir::Opcode::GetElementPtr ||
                    value_uses[gep] != 1u) {
                    continue;
                }
                std::size_t gep_index = block->instructions.size();
                for (std::size_t position = index; position-- > 0;) {
                    if (block->instructions[position].get() == gep) {
                        gep_index = position;
                        break;
                    }
                }
                if (gep_index == block->instructions.size()) {
                    continue;
                }
                const auto offset = constant_gep_offset(gep);
                if (!offset) {
                    continue;
                }
                const ir::Value* base = gep->operands[0];
                const ir::Instruction* expected_next = gep;
                std::vector<const ir::Instruction*> followed_casts;
                while (optimizes(level_)) {
                    const auto* cast =
                        dynamic_cast<const ir::Instruction*>(base);
                    if (cast == nullptr ||
                        instruction_previous[expected_next] != cast ||
                        cast->opcode != ir::Opcode::BitCast ||
                        cast->operands.size() != 1 ||
                        cast->operands[0] == nullptr ||
                        cast->operands[0]->type == nullptr ||
                        cast->type == nullptr || value_uses[cast] != 1u ||
                        cast->operands[0]->type->kind !=
                            ir::TypeKind::Pointer ||
                        cast->type->kind != ir::TypeKind::Pointer ||
                        type_bytes(cast->operands[0]->type) !=
                            type_bytes(cast->type)) {
                        break;
                    }
                    followed_casts.push_back(cast);
                    expected_next = cast;
                    base = cast->operands[0];
                }
                const ir::Instruction* chain_front =
                    followed_casts.empty() ? gep : followed_casts.back();
                const auto* base_instr =
                    dynamic_cast<const ir::Instruction*>(base);
                DirectStoreMode mode = DirectStoreMode::Home;
                bool foldable = false;
                const auto home = layout.registers.find(base);
                if (home != layout.registers.end()) {
                    if (!home_clobbered_between(block.get(), gep_index, index,
                                                home->second)) {
                        mode = DirectStoreMode::Home;
                        foldable = true;
                    }
                } else if (base_instr != nullptr &&
                           base_instr->opcode == ir::Opcode::Alloca) {
                    // An escaping object keeps an indirect address so the text
                    // alias analysis still sees the access through the object's
                    // formed base; a private object can use the direct slot.
                    mode = escaped_allocas.count(base) == 0
                               ? DirectStoreMode::Frame
                               : DirectStoreMode::Stable;
                    foldable = true;
                } else if (base_instr == nullptr) {
                    // A parameter slot, global, function or constant address is
                    // stable wherever the memory instruction runs.
                    mode = DirectStoreMode::Stable;
                    foldable = true;
                } else if (index == gep_index + 1 &&
                           scratch_result_opcode(base_instr) &&
                           instruction_previous[chain_front] == base_instr) {
                    // The base is the instruction immediately before the
                    // chain, so its no-home result still sits in R6 when the
                    // store runs. The source must not overwrite R6: it is a
                    // constant, has its own home outside R6, or is the base
                    // itself.
                    const ir::Value* value = instruction->operands[0];
                    const auto value_home = allocated_home(value);
                    if (constant_register(value) != nullptr || value == base ||
                        (value_home.has_value() &&
                         *value_home != kValueReg)) {
                        mode = DirectStoreMode::Scratch;
                        foldable = true;
                    }
                }
                if (!foldable) {
                    continue;
                }
                direct_stores.emplace(
                    gep, DirectStoreAddress{base, *offset, mode});
                for (const auto* cast : followed_casts) {
                    folded_casts.insert(cast);
                }
            }
        }
        // A constant-offset GEP chain that feeds a scalar Load folds its offsets
        // into the load's addressing: `ld r6,[slot]; add r6,#4; ld r6,[r6]`
        // becomes a base load and `ld r6,[r6+4]` (or `[Rb+4]` when the base has
        // a register home, or a direct `[r13-N]` when it is an alloca). A chain
        // such as GEP(base, 10) -> GEP(one, 1) -> load folds both offsets. The
        // GEPs in a chain stay adjacent to each other, and the top GEP may be
        // separated from the load when the base's home survives the intervening
        // instructions; an alloca/parameter/global base is stable wherever the
        // load runs. A base in a frame/scratch slot without a home is only
        // materialised when the top GEP is next to the load, before a slot can
        // be reused.
        struct FoldedLoadAddress {
            const ir::Value* base = nullptr;
            std::int64_t offset = 0;
        };
        std::unordered_map<const ir::Instruction*, FoldedLoadAddress>
            folded_load_geps;
        // Every folded GEP in a chain, including inner links a load does not
        // name directly; the GEP case skips all of them.
        std::unordered_set<const ir::Instruction*> folded_load_chain_geps;
        for (const auto& block : function->blocks) {
            if (block == nullptr) {
                continue;
            }
            for (std::size_t index = 1; index < block->instructions.size();
                 ++index) {
                const auto& instruction = block->instructions[index];
                if (instruction == nullptr ||
                    instruction->opcode != ir::Opcode::Load ||
                    instruction->type == nullptr ||
                    instruction->operands.empty()) {
                    continue;
                }
                const auto kind = instruction->type->kind;
                if (kind == ir::TypeKind::Float ||
                    kind == ir::TypeKind::Struct ||
                    kind == ir::TypeKind::Union ||
                    kind == ir::TypeKind::Array) {
                    continue;
                }
                const auto bytes = type_bytes(instruction->type);
                if (bytes != 1u && bytes != 2u && bytes != 4u) {
                    continue;
                }
                const auto* top = dynamic_cast<const ir::Instruction*>(
                    instruction->operands[0]);
                if (top == nullptr ||
                    top->opcode != ir::Opcode::GetElementPtr ||
                    value_uses[top] != 1u) {
                    continue;
                }
                std::size_t top_index = block->instructions.size();
                for (std::size_t position = index; position-- > 0;) {
                    if (block->instructions[position].get() == top) {
                        top_index = position;
                        break;
                    }
                }
                if (top_index == block->instructions.size()) {
                    continue;
                }
                const auto top_offset = constant_gep_offset(top);
                if (!top_offset) {
                    continue;
                }
                std::int64_t total = *top_offset;
                const ir::Value* base = top->operands[0];
                const ir::Instruction* expected_next = top;
                std::size_t chain_index = top_index;
                std::size_t base_use_index = top_index;
                std::vector<const ir::Instruction*> chain{top};
                std::vector<const ir::Instruction*> followed_casts;
                while (true) {
                    // A pointer cast that only types the base is elided too.
                    while (optimizes(level_)) {
                        const auto* cast =
                            dynamic_cast<const ir::Instruction*>(base);
                        if (cast == nullptr ||
                            instruction_previous[expected_next] != cast ||
                            cast->opcode != ir::Opcode::BitCast ||
                            cast->operands.size() != 1 ||
                            cast->operands[0] == nullptr ||
                            cast->operands[0]->type == nullptr ||
                            cast->type == nullptr || value_uses[cast] != 1u ||
                            cast->operands[0]->type->kind !=
                                ir::TypeKind::Pointer ||
                            cast->type->kind != ir::TypeKind::Pointer ||
                            type_bytes(cast->operands[0]->type) !=
                                type_bytes(cast->type)) {
                            break;
                        }
                        followed_casts.push_back(cast);
                        expected_next = cast;
                        base = cast->operands[0];
                        if (chain_index == 0) {
                            break;
                        }
                        --chain_index;
                        base_use_index = chain_index;
                    }
                    const auto* inner =
                        dynamic_cast<const ir::Instruction*>(base);
                    if (inner == nullptr ||
                        inner->opcode != ir::Opcode::GetElementPtr ||
                        value_uses[inner] != 1u ||
                        instruction_previous[expected_next] != inner) {
                        break;
                    }
                    const auto inner_offset = constant_gep_offset(inner);
                    if (!inner_offset) {
                        break;
                    }
                    if (*inner_offset >
                            kSignedDisplacementLimit - total ||
                        *inner_offset <
                            -kSignedDisplacementLimit - total) {
                        break;
                    }
                    total += *inner_offset;
                    chain.push_back(inner);
                    expected_next = inner;
                    base = inner->operands[0];
                    if (chain_index == 0) {
                        break;
                    }
                    --chain_index;
                    base_use_index = chain_index;
                }
                const auto* base_instr =
                    dynamic_cast<const ir::Instruction*>(base);
                bool foldable = true;
                const auto home = layout.registers.find(base);
                if (home != layout.registers.end()) {
                    foldable = !home_clobbered_between(
                        block.get(), base_use_index, index, home->second);
                } else if (base_instr != nullptr &&
                           base_instr->opcode != ir::Opcode::Alloca) {
                    // Without a home or a stable alloca address, deferring the
                    // base materialisation is only safe immediately before the
                    // load: the GEP and any casts between it and the load must
                    // be the only instructions before the slot can be reused.
                    foldable = index == top_index + 1;
                }
                if (!foldable) {
                    continue;
                }
                folded_load_geps.emplace(top,
                                         FoldedLoadAddress{base, total});
                for (const ir::Instruction* folded : chain) {
                    folded_load_chain_geps.insert(folded);
                }
                for (const ir::Instruction* cast : followed_casts) {
                    folded_casts.insert(cast);
                }
            }
        }
        for (std::size_t position = 0; position < emission_order.size();
             ++position) {
            const ir::BasicBlock* block = emission_order[position];
            const ir::BasicBlock* following_block =
                position + 1 < emission_order.size()
                    ? emission_order[position + 1]
                    : nullptr;
            out << label_tag << "bb" << block_index[block] << ":\n";
            for (const auto& instruction : block->instructions) {
                // A directive per change of source file or line. The file matters
                // for code generated from an include: its lines belong to the
                // header, not to the translation unit the assembly is named for.
                if (instruction->debug.valid() &&
                    (instruction->debug.line != current_debug_line ||
                     instruction->debug.file != current_debug_file ||
                     instruction->debug.breakable != current_debug_breakable)) {
                    current_debug_file = instruction->debug.file;
                    current_debug_line = instruction->debug.line;
                    current_debug_breakable = instruction->debug.breakable;
                    out << ".debug_line " << current_debug_file << " "
                        << current_debug_line;
                    if (!current_debug_breakable) {
                        out << " 0";
                    }
                    out << "\n";
                }
                const auto operand = [&](std::size_t index, unsigned reg) {
                    materialize(index < instruction->operands.size()
                                    ? instruction->operands[index]
                                    : nullptr,
                                reg);
                };
                switch (instruction->opcode) {
                    case ir::Opcode::Alloca:
                        break;
                    case ir::Opcode::Trunc:
                    case ir::Opcode::ZExt:
                    case ir::Opcode::SExt: {
                        if (folded_casts.count(instruction.get()) != 0 ||
                            instruction->operands.empty() ||
                            instruction->operands[0] == nullptr ||
                            instruction->operands[0]->type == nullptr ||
                            instruction->type == nullptr) {
                            break;
                        }
                        // A sub-word value occupies the low bits of the 32-bit
                        // word. A conversion normalizes the bits above its
                        // width: truncation clears them, zero extension clears
                        // them above the source width, and sign extension copies
                        // the source sign bit through them. Shifts avoid an
                        // immediate AND wider than the inline eight-bit form and
                        // ignore whatever the source's higher bits held.
                        const auto source_bits = static_cast<unsigned>(
                            instruction->operands[0]->type->bits);
                        const auto target_bits =
                            static_cast<unsigned>(instruction->type->bits);
                        const unsigned destination =
                            allocated_home(instruction.get()).value_or(kValueReg);
                        materialize(instruction->operands[0], destination);
                        const auto shift_to_width = [&](unsigned width,
                                                        bool arithmetic) {
                            if (width == 0 || width >= 32u) return;
                            const auto amount = 32u - width;
                            out << "  shl r" << destination << ", #" << amount
                                << "\n";
                            out << (arithmetic ? "  sar r" : "  shr r") << destination
                                << ", #" << amount << "\n";
                        };
                        if (instruction->opcode == ir::Opcode::Trunc) {
                            shift_to_width(target_bits, false);
                        } else if (instruction->opcode == ir::Opcode::ZExt) {
                            shift_to_width(source_bits, false);
                        } else {
                            shift_to_width(source_bits, true);
                        }
                        store_result(instruction.get(), destination);
                        break;
                    }
                    case ir::Opcode::BitCast:
                        if (folded_casts.count(instruction.get()) != 0) {
                            break;
                        }
                        [[fallthrough]];
                    case ir::Opcode::PtrToInt:
                    case ir::Opcode::IntToPtr: {
                        if (!instruction->operands.empty()) {
                            // A copy-like conversion writes its allocated home
                            // directly: `mov home, src` (or a direct frame load)
                            // instead of `mov r6, src; mov home, r6`.
                            const unsigned destination =
                                allocated_home(instruction.get())
                                    .value_or(kValueReg);
                            materialize(instruction->operands[0], destination);
                            store_result(instruction.get(), destination);
                        }
                        break;
                    }
                    case ir::Opcode::GetElementPtr: {
                        if (folded_load_chain_geps.count(instruction.get()) != 0) {
                            // The load names the constant offset directly; an
                            // inner link of the chain exists only for that load.
                            break;
                        }
                        if (direct_stores.count(instruction.get()) != 0) {
                            // The store names the constant offset directly.
                            break;
                        }
                        const auto folded = folded_geps.find(instruction.get());
                        const bool is_folded = folded != folded_geps.end();
                        // A folded store computes its full address into R3. R3 is
                        // not a value-home colour, constant register, or frame
                        // scratch, so the intervening value formation and its
                        // far-frame scratch accesses cannot clobber the address.
                        const unsigned destination =
                            is_folded ? kSecondReg : kValueReg;
                        if (instruction->operands.empty()) {
                            error = "kr232 backend: getelementptr without a base";
                            return std::nullopt;
                        }
                        const ir::Value* base_value =
                            is_folded ? folded->second : instruction->operands[0];
                        const auto* base_type = instruction->operands[0]->type != nullptr
                                                    ? instruction->operands[0]->type->element
                                                    : nullptr;
                        const std::uint32_t element = type_bytes(base_type);
                        const auto* base_instruction =
                            dynamic_cast<const ir::Instruction*>(base_value);
                        if (is_folded &&
                            layout.registers.count(base_value) != 0) {
                            // The base has a register home; the following store
                            // names the constant offset directly.
                            break;
                        } else if (base_instruction != nullptr &&
                                   base_instruction->opcode == ir::Opcode::Alloca) {
                            // The element offset below is added to the object's lowest
                            // byte, which is its last slot, not its first.
                            out << "  mov r" << destination << ", r13\n";
                            out << "  sub r" << destination << ", #"
                                << alloca_offset(*base_instruction) << "\n";
                        } else {
                            materialize(base_value, destination);
                        }
                        // A record member index selects a field: its byte offset is
                        // the sum of the preceding fields' sizes, not the index
                        // times the whole record.
                        if (base_type != nullptr && base_type->kind == ir::TypeKind::Struct &&
                            instruction->operands.size() == 3) {
                            const auto* member =
                                dynamic_cast<const ir::ConstantInt*>(instruction->operands[2]);
                            if (member == nullptr) {
                                error = "kr232 backend: a variable member index is not implemented";
                                return std::nullopt;
                            }
                            const std::uint32_t offset_bytes =
                                field_offset(base_type, static_cast<std::size_t>(member->value));
                            if (offset_bytes != 0) {
                                out << "  add r" << destination << ", #" << offset_bytes << "\n";
                            }
                            store_result(instruction.get(), destination);
                            break;
                        }
                        // `gep [N x T], base, 0, i` is the shape the front end emits
                        // for an array element: the leading zero steps over the array
                        // itself and the second index selects elements. Scaling every
                        // index by the pointee size made the stride the whole array,
                        // so element 1 landed at base + N * sizeof(T) and every
                        // initialiser past the first wrote outside the object.
                        std::uint32_t stride = element;
                        std::size_t first_index = 1;
                        if (base_type != nullptr &&
                            base_type->kind == ir::TypeKind::Array &&
                            instruction->operands.size() == 3) {
                            stride = type_bytes(base_type->element);
                            first_index = 2;
                        }
                        for (std::size_t i = first_index; i < instruction->operands.size(); ++i) {
                            const auto* index =
                                dynamic_cast<const ir::ConstantInt*>(instruction->operands[i]);
                            if (index != nullptr) {
                                const std::int64_t constant =
                                    index->value * static_cast<std::int64_t>(stride);

                                if (constant != 0) {
                                    out << "  add r" << destination << ", #" << constant << "\n";
                                }
                                continue;
                            }
                            // A unit-stride index can be added straight from its
                            // allocated home; the destination is R6/R7, never an
                            // allocation colour. A scaled index still needs R3 to
                            // shift without clobbering the index's live value.
                            if (const auto index_home =
                                    allocated_home(instruction->operands[i]);
                                index_home && stride == 1) {
                                out << "  add r" << destination << ", r"
                                    << *index_home << "\n";
                                continue;
                            }
                            operand(i, kSecondReg);
                            if (stride > 1) {
                                // Any power-of-two stride is a shift, not only
                                // 2, 4, and 8: a three-dimensional array steps by
                                // the whole inner array, which is 64 here.
                                std::uint32_t shift = 0;
                                std::uint32_t remaining = stride;
                                while ((remaining & 1u) == 0 && remaining > 1) {
                                    remaining >>= 1;
                                    ++shift;
                                }
                                if (remaining != 1) {
                                    error = "kr232 backend: element size " +
                                            std::to_string(stride) +
                                            " is not a power of two in " + name;
                                    return std::nullopt;
                                }
                                out << "  shl r" << kSecondReg << ", #" << shift << "\n";
                            }
                            out << "  add r" << destination << ", r" << kSecondReg << "\n";
                        }
                        if (!is_folded) {
                            store_result(instruction.get(), destination);
                        }
                        break;
                    }
                    case ir::Opcode::Load: {
                        if (instruction->operands.empty()) {
                            error = "kr232 backend: load without an address";
                            return std::nullopt;
                        }
                        // A floating-point value is two words: frame traffic uses
                        // `fld`/`fst` through a computed address, because the FP
                        // forms take a base register rather than a frame offset.
                        if (instruction->type != nullptr &&
                            instruction->type->kind == ir::TypeKind::Float) {
                            materialize(instruction->operands[0], kAddressReg);
                            out << "  fld f0, [r7]\n";
                            const auto slot = slot_of.find(instruction.get());
                            if (slot != slot_of.end()) {
                                out << "  mov r7, r13\n";
                                out << "  sub r7, #" << (4u + 4u * slot->second) << "\n";
                                out << "  fst f0, [r7]\n";
                            }
                            break;
                        }
                        // A record value is its address: loading one names where it
                        // lives rather than copying its bytes.
                        if (instruction->type != nullptr &&
                            (instruction->type->kind == ir::TypeKind::Struct ||
                             instruction->type->kind == ir::TypeKind::Union ||
                             instruction->type->kind == ir::TypeKind::Array)) {
                            materialize(instruction->operands[0], kValueReg);
                            store_result(instruction.get(), kValueReg);
                            break;
                        }
                        const auto bytes = type_bytes(instruction->type);
                        const bool is_signed =
                            instruction->type != nullptr && instruction->type->is_signed;
                        // Load straight into the allocated home: no R6 hop and
                        // no `mov home, r6`. The address materialisation writes
                        // only R7 (or nothing for a direct frame form), so it
                        // cannot clobber the destination home.
                        const unsigned destination =
                            allocated_home(instruction.get()).value_or(kValueReg);
                        std::string address;
                        const auto* address_instruction =
                            dynamic_cast<const ir::Instruction*>(
                                instruction->operands[0]);
                        const auto folded_load =
                            address_instruction != nullptr
                                ? folded_load_geps.find(address_instruction)
                                : folded_load_geps.end();
                        if (folded_load != folded_load_geps.end()) {
                            // The GEP and any single-use pointer bitcasts on its
                            // base were skipped; name the constant offset in the
                            // load itself.
                            const ir::Value* base = folded_load->second.base;
                            const std::int64_t offset = folded_load->second.offset;
                            const auto* base_instruction =
                                dynamic_cast<const ir::Instruction*>(base);
                            if (base_instruction != nullptr &&
                                base_instruction->opcode == ir::Opcode::Alloca &&
                                escaped_allocas.count(base) == 0) {
                                // The object base is FP - alloca_offset; a GEP
                                // offset moves toward FP. Emit the direct frame
                                // form when it lands within the direct range.
                                const std::int64_t frame_disp =
                                    offset -
                                    static_cast<std::int64_t>(
                                        alloca_offset(*base_instruction));
                                if (frame_disp <= 0 && frame_disp >= -128) {
                                    address =
                                        frame_disp == 0
                                            ? "[r13]"
                                            : "[r13-" +
                                                  std::to_string(-frame_disp) + "]";
                                } else {
                                    // The direct d8 frame form cannot reach;
                                    // keep the object base in the destination
                                    // register and name the offset there.
                                    out << "  lea r" << destination
                                        << ", [r13-"
                                        << alloca_offset(*base_instruction)
                                        << "]\n";
                                    address = "[r" +
                                              std::to_string(destination) +
                                              displacement_suffix(offset) + "]";
                                }
                            } else if (const auto home =
                                           layout.registers.find(base);
                                       home != layout.registers.end()) {
                                address = "[r" +
                                          std::to_string(home->second) +
                                          displacement_suffix(offset) + "]";
                            } else {
                                if (base_instruction != nullptr &&
                                    base_instruction->opcode ==
                                        ir::Opcode::Alloca) {
                                    // An escaping object stays indirect: a
                                    // mov/sub address pair would be folded back
                                    // into a direct slot access by the
                                    // frame-address pass and lose the alias the
                                    // escaping pointer creates.
                                    out << "  lea r" << destination
                                        << ", [r13-"
                                        << alloca_offset(*base_instruction)
                                        << "]\n";
                                } else {
                                    materialize(base, destination);
                                }
                                address = "[r" +
                                          std::to_string(destination) +
                                          displacement_suffix(offset) + "]";
                            }
                        } else {
                            address = address_of(instruction->operands[0]);
                        }
                        if (bytes == 1) {
                            out << (is_signed ? "  ldbs r" : "  ldbu r") << destination
                                << ", " << address << "\n";
                        } else if (bytes == 2) {
                            out << (is_signed ? "  ldhs r" : "  ldhu r") << destination
                                << ", " << address << "\n";
                        } else {
                            out << "  ld r" << destination << ", " << address << "\n";
                        }
                        store_result(instruction.get(), destination);
                        break;
                    }
                    case ir::Opcode::Store: {
                        if (coalesced_stores.count(instruction.get()) != 0) {
                            // The parameter prologue already wrote the ABI home.
                            break;
                        }
                        if (instruction->operands.size() < 2) {
                            error = "kr232 backend: store without an address";
                            return std::nullopt;
                        }
                        // A floating-point store moves the value through f0 and
                        // writes eight bytes at the computed address.
                        if (instruction->operands[0]->type != nullptr &&
                            instruction->operands[0]->type->kind == ir::TypeKind::Float) {
                            materialize_float(instruction->operands[0], 0);
                            materialize(instruction->operands[1], kAddressReg);
                            out << "  fst f0, [r7]\n";
                            break;
                        }
                        // A record store copies its bytes: the value is an address
                        // and so is the destination.
                        if (instruction->operands[0]->type != nullptr &&
                            (instruction->operands[0]->type->kind == ir::TypeKind::Struct ||
                             instruction->operands[0]->type->kind == ir::TypeKind::Union ||
                             instruction->operands[0]->type->kind == ir::TypeKind::Array)) {
                            const std::uint32_t bytes =
                                type_bytes(instruction->operands[0]->type);
                            materialize(instruction->operands[1], kSecondReg);  // destination
                            materialize(instruction->operands[0], kValueReg);   // source
                            // Copy in a loop rather than unrolling: a 9 KiB
                            // aggregate otherwise emits tens of thousands of
                            // instructions and overruns the branch range.
                            if (bytes > 0) {
                                const std::string copy_loop =
                                    label_tag + "copy" + std::to_string(next_copy++);
                                out << "  ld r5, #" << bytes << "\n";
                                out << copy_loop << ":\n";
                                out << "  ldbu r" << kAddressReg << ", [r"
                                    << kValueReg << "]+\n";
                                out << "  stb [r" << kSecondReg << "]+, r"
                                    << kAddressReg << "\n";
                                out << "  sub r5, #1\n";
                                out << "  bne " << copy_loop << "\n";
                            }
                            break;
                        }
                        const auto bytes = type_bytes(instruction->operands[0]->type);
                        const auto* direct_address =
                            dynamic_cast<const ir::Instruction*>(
                                instruction->operands[1]);
                        const auto direct =
                            direct_address != nullptr
                                ? direct_stores.find(direct_address)
                                : direct_stores.end();
                        if (direct != direct_stores.end()) {
                            const ir::Value* base = direct->second.base;
                            const std::int64_t offset = direct->second.offset;
                            const ir::Value* value = instruction->operands[0];
                            const auto mnemonic = bytes == 1
                                                      ? "stb"
                                                      : (bytes == 2 ? "sth" : "st");
                            std::string source;
                            std::string address;
                            const auto materialize_source = [&]() {
                                if (const char* constant =
                                        constant_register(value)) {
                                    source = constant_source(constant);
                                } else if (const auto home =
                                               allocated_home(value)) {
                                    source = "r" + std::to_string(*home);
                                } else {
                                    materialize(value, kValueReg);
                                    source = "r" + std::to_string(kValueReg);
                                }
                            };
                            switch (direct->second.mode) {
                                case DirectStoreMode::Home: {
                                    const auto home =
                                        layout.registers.find(base);
                                    if (home == layout.registers.end()) {
                                        error =
                                            "kr232 backend: folded store base lost its home";
                                        return std::nullopt;
                                    }
                                    // A value materialization can use R6/R7 as
                                    // scratch (or a home). Preserve a base home
                                    // in those registers in R3 before forming
                                    // the source, and store through R3.
                                    unsigned address_reg = home->second;
                                    if (address_reg == kValueReg ||
                                        address_reg == kAddressReg) {
                                        out << "  mov r" << kSecondReg
                                            << ", r" << address_reg << "\n";
                                        address_reg = kSecondReg;
                                    }
                                    materialize_source();
                                    address = "[r" +
                                              std::to_string(address_reg) +
                                              displacement_suffix(offset) + "]";
                                    break;
                                }
                                case DirectStoreMode::Frame: {
                                    const auto* alloca =
                                        dynamic_cast<const ir::Instruction*>(
                                            base);
                                    if (alloca == nullptr) {
                                        error =
                                            "kr232 backend: folded frame store has no alloca base";
                                        return std::nullopt;
                                    }
                                    materialize_source();
                                    const std::int64_t frame_disp =
                                        offset -
                                        static_cast<std::int64_t>(
                                            alloca_offset(*alloca));
                                    if (frame_disp <= 0 && frame_disp >= -128) {
                                        address =
                                            frame_disp == 0
                                                ? "[r13]"
                                                : "[r13-" +
                                                      std::to_string(-frame_disp) +
                                                      "]";
                                    } else {
                                        if (source == "r7") {
                                            out << "  mov r" << kSecondReg
                                                << ", r7\n";
                                            source = "r" +
                                                     std::to_string(kSecondReg);
                                        }
                                        materialize(base, kAddressReg);
                                        address = "[r7" +
                                                  displacement_suffix(offset) +
                                                  "]";
                                    }
                                    break;
                                }
                                case DirectStoreMode::Scratch: {
                                    if (const char* constant =
                                            constant_register(value)) {
                                        source = constant_source(constant);
                                    } else if (value == base) {
                                        source = "r" +
                                                 std::to_string(kValueReg);
                                    } else if (const auto home =
                                                   allocated_home(value)) {
                                        source = "r" + std::to_string(*home);
                                    } else {
                                        // The map restricts this mode to a
                                        // source that does not write R6; form
                                        // a defensive fallback in R3, which
                                        // no frame scratch uses.
                                        materialize(value, kSecondReg);
                                        source = "r" +
                                                 std::to_string(kSecondReg);
                                    }
                                    address = "[r" +
                                              std::to_string(kValueReg) +
                                              displacement_suffix(offset) + "]";
                                    break;
                                }
                                case DirectStoreMode::Stable: {
                                    materialize_source();
                                    // A source home can be R6 or R7, the same
                                    // registers used to materialize the address.
                                    // Move an R7 source to R3; use R3 as the
                                    // address for an R6 source.
                                    const bool source_in_r6 = source == "r6";
                                    if (source == "r7") {
                                        out << "  mov r" << kSecondReg
                                            << ", r7\n";
                                        source = "r" +
                                                 std::to_string(kSecondReg);
                                    }
                                    const auto* stable_alloca =
                                        dynamic_cast<const ir::Instruction*>(
                                            base);
                                    if (stable_alloca != nullptr &&
                                        stable_alloca->opcode ==
                                            ir::Opcode::Alloca) {
                                        // Escaping alloca: stay indirect through
                                        // a LEA so the frame-address pass cannot
                                        // turn an interior word into a direct
                                        // slot the escaping pointer's alias
                                        // analysis does not cover.
                                        if (source_in_r6) {
                                            out << "  lea r" << kSecondReg
                                                << ", [r13-"
                                                << alloca_offset(*stable_alloca)
                                                << "]\n";
                                            address = "[r" +
                                                      std::to_string(kSecondReg) +
                                                      displacement_suffix(offset) +
                                                      "]";
                                        } else {
                                            out << "  lea r" << kAddressReg
                                                << ", [r13-"
                                                << alloca_offset(*stable_alloca)
                                                << "]\n";
                                            address = "[r" +
                                                      std::to_string(kAddressReg) +
                                                      displacement_suffix(offset) +
                                                      "]";
                                        }
                                    } else if (source_in_r6) {
                                        materialize(base, kSecondReg);
                                        address = "[r" +
                                                  std::to_string(kSecondReg) +
                                                  displacement_suffix(offset) +
                                                  "]";
                                    } else {
                                        materialize(base, kAddressReg);
                                        address = "[r" +
                                                  std::to_string(kAddressReg) +
                                                  displacement_suffix(offset) +
                                                  "]";
                                    }
                                    break;
                                }
                            }
                            out << "  " << mnemonic << " " << address << ", "
                                << source << "\n";
                            break;
                        }
                        if (const auto* address =
                                dynamic_cast<const ir::Instruction*>(
                                    instruction->operands[1]);
                            address != nullptr && folded_geps.count(address) != 0) {
                            const auto folded = folded_geps.find(address);
                            const ir::Value* base = folded->second;
                            const auto allocated_base =
                                layout.registers.find(base);
                            if (allocated_base != layout.registers.end()) {
                                const unsigned base_reg = allocated_base->second;
                                // The base home is the address; source
                                // materialization can overwrite R6/R7, so copy a
                                // base living there into R3 first.
                                unsigned address_reg = base_reg;
                                if (address_reg == kValueReg ||
                                    address_reg == kAddressReg) {
                                    out << "  mov r" << kSecondReg << ", r"
                                        << address_reg << "\n";
                                    address_reg = kSecondReg;
                                }
                                const ir::Value* value = instruction->operands[0];
                                std::string source;
                                if (const char* constant = constant_register(value)) {
                                    source = constant_source(constant);
                                } else if (const auto home = allocated_home(value)) {
                                    source = "r" + std::to_string(*home);
                                } else {
                                    materialize(value, kValueReg);
                                    source = "r" + std::to_string(kValueReg);
                                }
                                const auto* gep = dynamic_cast<const ir::Instruction*>(
                                    address);
                                const auto* index =
                                    gep != nullptr && gep->operands.size() > 1
                                        ? dynamic_cast<const ir::ConstantInt*>(
                                              gep->operands[1])
                                        : nullptr;
                                const std::int64_t offset =
                                    index != nullptr ? index->value : 0;
                                const auto mnemonic = bytes == 1
                                                          ? "stb"
                                                          : (bytes == 2 ? "sth" : "st");
                                std::string address_operand =
                                    "[r" + std::to_string(address_reg);
                                if (offset > 0) {
                                    address_operand += "+" + std::to_string(offset);
                                } else if (offset < 0) {
                                    address_operand += "-" + std::to_string(-offset);
                                }
                                address_operand += "]";
                                out << "  " << mnemonic << " " << address_operand
                                    << ", " << source << "\n";
                                break;
                            }
                            // The folded GEP already computed its full address
                            // into R3 when it was emitted. The source may use
                            // R6/R7, and a far frame access can use R6/R7 as
                            // scratch, but nothing in this store sequence writes
                            // R3, so the address survives.
                            std::string source;
                            if (const char* constant =
                                    constant_register(instruction->operands[0])) {
                                source = constant_source(constant);
                            } else if (const auto home =
                                           allocated_home(instruction->operands[0])) {
                                source = "r" + std::to_string(*home);
                            } else {
                                materialize(instruction->operands[0], kValueReg);
                                source = "r" + std::to_string(kValueReg);
                            }
                            const auto mnemonic = bytes == 1
                                                      ? "stb"
                                                      : (bytes == 2 ? "sth" : "st");
                            out << "  " << mnemonic << " [r" << kSecondReg
                                << "], " << source << "\n";
                            break;
                        }
                        // A value in an allocated home is stored straight from
                        // that home; a constant names R0/R1. Otherwise the value
                        // is formed first and the address follows, as before.
                        std::string source;
                        if (const char* constant =
                                constant_register(instruction->operands[0])) {
                            source = constant_source(constant);
                        } else if (const auto home =
                                       allocated_home(instruction->operands[0])) {
                            source = "r" + std::to_string(*home);
                        } else {
                            materialize(instruction->operands[0], kValueReg);
                            source = "r" + std::to_string(kValueReg);
                        }
                        std::string address;
                        if (source == "r6") {
                            // Keep the address out of R7's neighbourhood: a
                            // spilled address or alloca address materialized in
                            // R7 can use R6 as its far-frame scratch. Form it in
                            // R3, which no scratch in this sequence writes.
                            const auto* address_instruction =
                                dynamic_cast<const ir::Instruction*>(
                                    instruction->operands[1]);
                            if (address_instruction != nullptr &&
                                address_instruction->opcode ==
                                    ir::Opcode::Alloca &&
                                slot_of.count(address_instruction) != 0) {
                                const auto offset =
                                    alloca_offset(*address_instruction);
                                if (offset > 128u) {
                                    out << "  mov r" << kSecondReg
                                        << ", r13\n";
                                    out << "  sub r" << kSecondReg << ", #"
                                        << offset << "\n";
                                    address =
                                        "[r" + std::to_string(kSecondReg) + "]";
                                } else {
                                    address =
                                        "[r13-" + std::to_string(offset) + "]";
                                }
                            } else {
                                materialize(instruction->operands[1],
                                            kSecondReg);
                                address =
                                    "[r" + std::to_string(kSecondReg) + "]";
                            }
                        } else {
                            if (source == "r7") {
                                // The address materialization below uses R7.
                                out << "  mov r" << kSecondReg << ", r7\n";
                                source = "r" + std::to_string(kSecondReg);
                            }
                            address = address_of(instruction->operands[1]);
                        }
                        if (bytes == 1) {
                            out << "  stb " << address << ", " << source << "\n";
                        } else if (bytes == 2) {
                            out << "  sth " << address << ", " << source << "\n";
                        } else {
                            out << "  st " << address << ", " << source << "\n";
                        }
                        break;
                    }
                    case ir::Opcode::FPTrunc:
                    case ir::Opcode::FPExt: {
                        // The profile has one floating-point format, so `float` and
                        // `double` are both 64 bits and a conversion between them
                        // moves the same value: a copy, not an instruction. The ISA
                        // has no FCVT to emit.
                        if (instruction->operands.empty()) {
                            error = "kr232 backend: conversion without an operand";
                            return std::nullopt;
                        }
                        materialize_float(instruction->operands[0], 0);
                        const std::uint32_t offset = 4u + 4u * slot_of.at(instruction.get());
                        if (offset > 128u) {
                            out << "  mov r7, r13\n";
                            out << "  sub r7, #" << offset << "\n";
                            out << "  fst f0, [r7]\n";
                        } else {
                            out << "  fst f0, [r13-" << offset << "]\n";
                        }
                        break;
                    }                    case ir::Opcode::FAdd:
                    case ir::Opcode::FSub:
                    case ir::Opcode::FMul:
                    case ir::Opcode::FDiv: {
                        if (instruction->operands.size() < 2) {
                            error = "kr232 backend: a floating-point operation needs two operands";
                            return std::nullopt;
                        }
                        const char* op_name = "fadd";
                        switch (instruction->opcode) {
                            case ir::Opcode::FPTrunc:
                    case ir::Opcode::FPExt: {
                        // The profile has one floating-point format, so `float` and
                        // `double` are both 64 bits and a conversion between them
                        // moves the same value: a copy, not an instruction. The ISA
                        // has no FCVT to emit.
                        if (instruction->operands.empty()) {
                            error = "kr232 backend: conversion without an operand";
                            return std::nullopt;
                        }
                        materialize_float(instruction->operands[0], 0);
                        const std::uint32_t offset = 4u + 4u * slot_of.at(instruction.get());
                        if (offset > 128u) {
                            out << "  mov r7, r13\n";
                            out << "  sub r7, #" << offset << "\n";
                            out << "  fst f0, [r7]\n";
                        } else {
                            out << "  fst f0, [r13-" << offset << "]\n";
                        }
                        break;
                    }                    case ir::Opcode::FAdd: op_name = "fadd"; break;
                            case ir::Opcode::FSub: op_name = "fsub"; break;
                            case ir::Opcode::FMul: op_name = "fmul"; break;
                            default: op_name = "fdiv"; break;
                        }
                        // Floating-point values live in frame slots like everything
                        // else: two words each, moved through f6 and f7.
                        materialize_float(instruction->operands[0], 0);
                        materialize_float(instruction->operands[1], 1);
                        out << "  " << op_name << " f0, f1\n";
                        // The FP store names its register first: `fst fD, [addr]`.
                        {
                            const std::uint32_t offset = 4u + 4u * slot_of.at(instruction.get());
                            if (offset > 128u) {
                                out << "  mov r7, r13\n";
                                out << "  sub r7, #" << offset << "\n";
                                out << "  fst f0, [r7]\n";
                            } else {
                                out << "  fst f0, [r13-" << offset << "]\n";
                            }
                        }
                        break;
                    }
                    case ir::Opcode::FPToSI:
                    case ir::Opcode::FPToUI: {
                        if (instruction->operands.empty()) {
                            error = "kr232 backend: an FP conversion needs an operand";
                            return std::nullopt;
                        }
                        materialize_float(instruction->operands[0], 0);
                        const unsigned destination =
                            allocated_home(instruction.get()).value_or(kValueReg);
                        out << "  " << (instruction->opcode == ir::Opcode::FPToSI ? "f2i" : "f2u")
                            << " r" << destination << ", f0\n";
                        store_result(instruction.get(), destination);
                        break;
                    }
                    case ir::Opcode::SIToFP:
                    case ir::Opcode::UIToFP: {
                        if (instruction->operands.empty()) {
                            error = "kr232 backend: an FP conversion needs an operand";
                            return std::nullopt;
                        }
                        unsigned source = kValueReg;
                        if (const char* constant =
                                constant_register(instruction->operands[0])) {
                            source = constant[1] == '0' ? 0u : 1u;
                        } else if (const auto home =
                                       allocated_home(instruction->operands[0])) {
                            source = *home;
                        } else {
                            materialize(instruction->operands[0], kValueReg);
                        }
                        out << "  " << (instruction->opcode == ir::Opcode::SIToFP ? "i2f" : "u2f")
                            << " f0, r" << source << "\n";
                        // The FP store forms take a base register, not a frame offset.
                        out << "  mov r7, r13\n";
                        out << "  sub r7, #" << (4u + 4u * slot_of.at(instruction.get()))
                            << "\n";
                        out << "  fst f0, [r7]\n";
                        break;
                    }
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
                    case ir::Opcode::SDiv: {
                        if (instruction->operands.size() < 2) {
                            error = "kr232 backend: binary operation without two operands";
                            return std::nullopt;
                        }
                        const ir::Value* left = instruction->operands[0];
                        const ir::Value* right = instruction->operands[1];
                        const char* left_constant = constant_register(left);
                        const char* right_constant = constant_register(right);
                        const auto home = layout.registers.find(instruction.get());
                        unsigned destination =
                            home != layout.registers.end() ? home->second
                                                           : kValueReg;
                        const char* op_name = "add";
                        switch (instruction->opcode) {
                            case ir::Opcode::Add: op_name = "add"; break;
                            case ir::Opcode::Sub: op_name = "sub"; break;
                            case ir::Opcode::Mul: op_name = "mul"; break;
                            case ir::Opcode::And: op_name = "and"; break;
                            case ir::Opcode::Or: op_name = "or"; break;
                            case ir::Opcode::Xor: op_name = "xor"; break;
                            case ir::Opcode::Shl: op_name = "shl"; break;
                            case ir::Opcode::LShr: op_name = "shr"; break;
                            case ir::Opcode::AShr: op_name = "sar"; break;
                            case ir::Opcode::UDiv: op_name = "div"; break;
                            default: op_name = "divs"; break;
                        }
                        // A 0/1 second operand names R0/R1 directly: the
                        // two-address form only reads the left value, so the
                        // destination may be the left value's own home without
                        // destroying anything the operation still needs.
                        if (right_constant != nullptr) {
                            materialize(left, destination);
                            out << "  " << op_name << " r" << destination
                                << ", " << right_constant << "\n";
                            store_result(instruction.get(), destination);
                            break;
                        }
                        // For a commutative operation a constant left operand
                        // is moved to the second position, so the non-constant
                        // right operand is materialised into the destination
                        // and the constant register is named directly.
                        const bool commutative =
                            instruction->opcode == ir::Opcode::Add ||
                            instruction->opcode == ir::Opcode::Mul ||
                            instruction->opcode == ir::Opcode::And ||
                            instruction->opcode == ir::Opcode::Or ||
                            instruction->opcode == ir::Opcode::Xor;
                        if (left_constant != nullptr && commutative) {
                            materialize(right, destination);
                            out << "  " << op_name << " r" << destination
                                << ", " << left_constant << "\n";
                            store_result(instruction.get(), destination);
                            break;
                        }
                        // Name a right operand's home directly as the second
                        // operand (`add r6, r12`) instead of copying it to R3.
                        // The two-address form writes the destination, so when
                        // the result's home is the right operand's home, compute
                        // into R6 first and copy the result home afterwards: the
                        // right home must still hold its value when the operation
                        // reads it. The left operand is materialised into the
                        // destination in every case.
                        const auto right_home = allocated_home(right);
                        if (right_home && *right_home == destination) {
                            destination = kValueReg;
                        }
                        materialize(left, destination);
                        if (right_home) {
                            out << "  " << op_name << " r" << destination
                                << ", r" << *right_home << "\n";
                        } else {
                            materialize(right, kSecondReg);
                            out << "  " << op_name << " r" << destination
                                << ", r" << kSecondReg << "\n";
                        }
                        store_result(instruction.get(), destination);
                        break;
                    }
                    case ir::Opcode::URem:
                    case ir::Opcode::SRem: {
                        // DIV writes the quotient only (ISA §12), so the remainder
                        // is synthesised as a - (a / b) * b. R8 is the address
                        // register and carries no live value inside this block.
                        if (instruction->operands.size() < 2) {
                            error = "kr232 backend: binary operation without two operands";
                            return std::nullopt;
                        }
                        operand(0, kValueReg);
                        operand(1, kSecondReg);
                        out << "  mov r" << kAddressReg << ", r" << kValueReg << "\n";
                        out << "  " << (instruction->opcode == ir::Opcode::URem ? "div" : "divs")
                            << " r" << kAddressReg << ", r" << kSecondReg << "\n";
                        out << "  mul r" << kAddressReg << ", r" << kSecondReg << "\n";
                        out << "  sub r" << kValueReg << ", r" << kAddressReg << "\n";
                        store_result(instruction.get(), kValueReg);
                        break;
                    }
                    case ir::Opcode::FCmp: {
                        // FCMP writes N = (Fd < Fs), Z = (Fd == Fs) and
                        // V = unordered (ISA §10), so the ordered predicates are the
                        // integer branch conditions and the unordered ones test Z.
                        if (instruction->operands.size() < 2) {
                            error = "kr232 backend: comparison without two operands";
                            return std::nullopt;
                        }
                        materialize_float(instruction->operands[0], 0);
                        materialize_float(instruction->operands[1], 1);
                        const std::string tail =
                            label_tag + "fcmp" + std::to_string(next_compare++);
                        out << "  fcmp f0, f1\n";
                        const auto predicate = instruction->fcmp_predicate;
                        const unsigned result =
                            allocated_home(instruction.get()).value_or(kValueReg);
                        if (predicate == ir::FCmpPredicate::False ||
                            predicate == ir::FCmpPredicate::True) {
                            if (predicate == ir::FCmpPredicate::True) {
                                one_into(result);
                            } else {
                                zero_into(result);
                            }
                            store_result(instruction.get(), result);
                            break;
                        }
                        const char* branch = "beq";
                        switch (predicate) {
                            case ir::FCmpPredicate::Oeq: branch = "beq"; break;
                            case ir::FCmpPredicate::One: branch = "bne"; break;
                            case ir::FCmpPredicate::Olt: branch = "blt"; break;
                            case ir::FCmpPredicate::Ole: branch = "ble"; break;
                            case ir::FCmpPredicate::Ogt: branch = "bgt"; break;
                            case ir::FCmpPredicate::Oge: branch = "bge"; break;
                            case ir::FCmpPredicate::Ord: branch = "bvc"; break;
                            case ir::FCmpPredicate::Uno: branch = "bvs"; break;
                            default: break;
                        }
                        zero_into(result);
                        out << "  " << branch << " " << tail << "\n";
                        out << "  bra " << tail << "end\n";
                        out << tail << ":\n";
                        one_into(result);
                        out << tail << "end:\n";
                        store_result(instruction.get(), result);
                        break;
                    }                    case ir::Opcode::ICmp: {
                        if (direct_icmp.count(instruction.get()) != 0) {
                            // The CondBr emits this comparison directly.
                            break;
                        }
                        if (instruction->operands.size() < 2) {
                            error = "kr232 backend: comparison without two operands";
                            return std::nullopt;
                        }
                        const unsigned left =
                            compare_first_register(instruction->operands[0]);
                        const unsigned compared =
                            compare_second_register(instruction->operands[1]);
                        const std::string tail = label_tag + "cmp" + std::to_string(next_compare++);
                        const char* branch = "beq";
                        switch (instruction->icmp_predicate) {
                            case ir::ICmpPredicate::Eq: branch = "beq"; break;
                            case ir::ICmpPredicate::Ne: branch = "bne"; break;
                            case ir::ICmpPredicate::Ugt: branch = "bhi"; break;
                            case ir::ICmpPredicate::Uge: branch = "bcs"; break;
                            case ir::ICmpPredicate::Ult: branch = "bcc"; break;
                            case ir::ICmpPredicate::Ule: branch = "bls"; break;
                            case ir::ICmpPredicate::Sgt: branch = "bgt"; break;
                            case ir::ICmpPredicate::Sge: branch = "bge"; break;
                            case ir::ICmpPredicate::Slt: branch = "blt"; break;
                            case ir::ICmpPredicate::Sle: branch = "ble"; break;
                        }
                        out << "  cmp r" << left << ", r" << compared << "\n";
                        // The materialised boolean goes straight into the
                        // result's allocated home; R6 is used only when there is
                        // no home.
                        const unsigned result =
                            allocated_home(instruction.get()).value_or(kValueReg);
                        zero_into(result);
                        out << "  " << branch << " " << tail << "\n";
                        out << "  bra " << tail << "end\n";
                        out << tail << ":\n";
                        one_into(result);
                        out << tail << "end:\n";
                        store_result(instruction.get(), result);
                        break;
                    }
                    case ir::Opcode::Br: {
                        if (instruction->successors.empty()) {
                            error = "kr232 backend: branch without a target";
                            return std::nullopt;
                        }
                        const auto* target = resolved_block(instruction->successors[0]);
                        if (following_block != target) {
                            out << "  bra " << block_label(target) << "\n";
                        }
                        break;
                    }
                    case ir::Opcode::CondBr: {
                        if (instruction->operands.empty() || instruction->successors.size() < 2) {
                            error = "kr232 backend: conditional branch without a condition";
                            return std::nullopt;
                        }
                        const auto* true_target =
                            resolved_block(instruction->successors[0]);
                        const auto* false_target =
                            resolved_block(instruction->successors[1]);
                        const bool true_is_next = following_block == true_target;
                        const bool false_is_next = following_block == false_target;
                        if (true_target == false_target) {
                            if (!true_is_next) {
                                out << "  bra " << block_label(true_target) << "\n";
                            }
                            break;
                        }
                        const auto* condition =
                            dynamic_cast<const ir::Instruction*>(instruction->operands[0]);
                        if (condition != nullptr && direct_icmp.count(condition) != 0) {
                            const unsigned left = compare_first_register(
                                condition->operands[0]);
                            const unsigned compared = compare_second_register(
                                condition->operands[1]);
                            const char* branch = "beq";
                            const char* inverse = "bne";
                            switch (condition->icmp_predicate) {
                                case ir::ICmpPredicate::Eq: branch = "beq"; inverse = "bne"; break;
                                case ir::ICmpPredicate::Ne: branch = "bne"; inverse = "beq"; break;
                                case ir::ICmpPredicate::Ugt: branch = "bhi"; inverse = "bls"; break;
                                case ir::ICmpPredicate::Uge: branch = "bcs"; inverse = "bcc"; break;
                                case ir::ICmpPredicate::Ult: branch = "bcc"; inverse = "bcs"; break;
                                case ir::ICmpPredicate::Ule: branch = "bls"; inverse = "bhi"; break;
                                case ir::ICmpPredicate::Sgt: branch = "bgt"; inverse = "ble"; break;
                                case ir::ICmpPredicate::Sge: branch = "bge"; inverse = "blt"; break;
                                case ir::ICmpPredicate::Slt: branch = "blt"; inverse = "bge"; break;
                                case ir::ICmpPredicate::Sle: branch = "ble"; inverse = "bgt"; break;
                            }
                            out << "  cmp r" << left << ", r" << compared << "\n";
                            if (false_is_next) {
                                out << "  " << branch << " " << block_label(true_target)
                                    << "\n";
                            } else if (true_is_next) {
                                out << "  " << inverse << " "
                                    << block_label(false_target) << "\n";
                            } else {
                                out << "  " << branch << " " << block_label(true_target)
                                    << "\n";
                                out << "  bra " << block_label(false_target) << "\n";
                            }
                            break;
                        }
                        const unsigned condition_register =
                            compare_first_register(instruction->operands[0]);
                        out << "  cmp r" << condition_register << ", r0\n";
                        if (false_is_next) {
                            out << "  bne " << block_label(true_target) << "\n";
                        } else if (true_is_next) {
                            out << "  beq " << block_label(false_target) << "\n";
                        } else {
                            out << "  bne " << block_label(true_target) << "\n";
                            out << "  bra " << block_label(false_target) << "\n";
                        }
                        break;
                    }
                    case ir::Opcode::VaStart: {
                        // The variable arguments begin after the named ones: the
                        // first stack slot past the return address, eight bytes
                        // each (ADR 0057, variadic convention).
                        const auto fixed =
                            static_cast<std::uint32_t>(function->parameters.size());
                        out << "  mov r" << kAddressReg << ", r13\n";
                        out << "  add r" << kAddressReg << ", #" << (8u + 8u * fixed) << "\n";
                        store_result(instruction.get(), kAddressReg);
                        break;
                    }
                    case ir::Opcode::Call:
                    case ir::Opcode::Invoke: {
                        // An Invoke is a Call plus one recorded EH region on its
                        // normal edge. The abnormal edge is not a branch: the
                        // unwinder enters the landing pad directly, so the region
                        // is the descriptor's only trace of it (ADR 0065).
                        const bool invoke = instruction->opcode == ir::Opcode::Invoke;
                        if (instruction->operands.empty()) {
                            error = "kr232 backend: call without a callee";
                            return std::nullopt;
                        }
                        // Spill before the argument setup writes R2/R4/R5; a value
                        // that is also an argument has already been proven to be
                        // read before that overwrite.
                        if (!emit_caller_spill(instruction.get(), false)) {
                            return std::nullopt;
                        }
                        // The region labels are named from the per-function tag so
                        // they are unique in the object and the linker's
                        // name-keyed table cannot bind one function's region to
                        // another's address.
                        const std::string region_start =
                            label_tag + "invoke" + std::to_string(eh_regions.size());
                        const auto record_region = [&]() {
                            // A cleanup pad that resumes into itself must not be a
                            // protected region, or the unwinder re-enters it
                            // instead of continuing in the caller.
                            if (invoke && instruction->successors.size() >= 2 &&
                                instruction->successors[0] &&
                                instruction->successors[1] &&
                                instruction->successors[1] != block) {
                                eh_regions.push_back(
                                    {region_start, region_start + ".end",
                                     label_tag + "bb" +
                                         std::to_string(block_index[resolved_block(
                                             instruction->successors[1])])});
                            }
                        };
                        const auto emit_normal_edge = [&]() {
                            if (invoke && !instruction->successors.empty() &&
                                instruction->successors[0]) {
                                out << "  bra "
                                    << block_label(instruction->successors[0]) << "\n";
                            }
                        };
                        const auto* callee =
                            dynamic_cast<const ir::Function*>(instruction->operands[0]);
                        const bool indirect_call = callee == nullptr;
                        const ir::Type* callee_type =
                            indirect_call
                                ? function_type_of_value(instruction->operands[0])
                                : (callee->type != nullptr ? callee->type : nullptr);
                        if (callee_type == nullptr) {
                            error = "kr232 backend: call target has no function type";
                            return std::nullopt;
                        }
                        // A variadic or unprototyped call keeps the all-eight-byte
                        // stack convention. A fixed call uses the frozen ABI: the
                        // first four integer/pointer words in R2-R5, the first four
                        // FP values in F0-F3, and later arguments contiguously in
                        // parameter order from FP+8 (4 bytes integer/pointer, 8 bytes
                        // floating), as docs/abi-kr232.md describes.
                        const bool callee_variadic =
                            callee_type->variadic || callee_type->unprototyped;
                        std::vector<Kr232FixedArgument> call_arguments;
                        if (!callee_variadic) {
                            call_arguments =
                                classify_kr232_fixed_arguments(callee_type->parameters);
                        }
                        const std::size_t argument_count =
                            instruction->operands.size() - 1;
                        if (!callee_variadic &&
                            call_arguments.size() < argument_count) {
                            error =
                                "kr232 backend: call has more arguments than its "
                                "function type declares";
                            return std::nullopt;
                        }
                        std::uint32_t stack_bytes = 0;
                        if (callee_variadic) {
                            stack_bytes =
                                8u * static_cast<std::uint32_t>(argument_count);
                        } else {
                            for (std::size_t i = 0;
                                 i < argument_count && i < call_arguments.size(); ++i) {
                                if (!call_arguments[i].in_register) {
                                    stack_bytes = std::max(
                                        stack_bytes,
                                        call_arguments[i].stack_offset +
                                            call_arguments[i].bytes);
                                }
                            }
                        }
                        if (callee_variadic) {
                            // Every argument is an eight-byte slot, pushed last
                            // first so the first sits at [FP+8] in the callee.
                            for (std::size_t i = instruction->operands.size(); i-- > 1;) {
                                const ir::Value* argument = instruction->operands[i];
                                const bool argument_float =
                                    argument->type != nullptr &&
                                    argument->type->kind == ir::TypeKind::Float;
                                if (argument_float) {
                                    materialize_float(argument, 0);
                                } else if (const char* constant =
                                               constant_register(argument)) {
                                    // The argument is 0 or 1: the constant
                                    // register is the stack word, and the
                                    // padding word is always R0.
                                    out << "  sub r15, #8\n";
                                    out << "  st [r15], " << constant << "\n";
                                    out << "  st [r15+4], r0\n";
                                    continue;
                                } else {
                                    materialize(argument, kValueReg);
                                }
                                out << "  sub r15, #8\n";
                                if (argument_float) {
                                    out << "  fst f0, [r15]\n";
                                } else {
                                    out << "  st [r15], r" << kValueReg << "\n";
                                    out << "  st [r15+4], r0\n";
                                }
                            }
                        } else {
                            // Spilled arguments first: they materialise through
                            // R6/F0 and do not overwrite an argument register.
                            if (stack_bytes != 0) {
                                out << "  sub r15, #" << stack_bytes << "\n";
                                for (std::size_t i = 0; i < argument_count; ++i) {
                                    const auto& location = call_arguments[i];
                                    if (location.in_register) {
                                        continue;
                                    }
                                    const ir::Value* argument =
                                        instruction->operands[i + 1];
                                    if (location.floating) {
                                        materialize_float(argument, 0);
                                        out << "  fst f0, [r15+"
                                            << location.stack_offset << "]\n";
                                    } else {
                                        materialize(argument, kValueReg);
                                        out << "  st [r15+"
                                            << location.stack_offset << "], r"
                                            << kValueReg << "\n";
                                    }
                                }
                            }
                            // Then the register arguments in parameter order.
                            for (std::size_t i = 0; i < argument_count; ++i) {
                                const auto& location = call_arguments[i];
                                if (!location.in_register) {
                                    continue;
                                }
                                const ir::Value* argument =
                                    instruction->operands[i + 1];
                                if (location.floating) {
                                    materialize_float(argument,
                                                      location.register_index);
                                } else {
                                    materialize(argument,
                                                2u + location.register_index);
                                }
                            }
                        }
                        // An indirect target is materialised after every argument,
                        // exactly as before; the direct target is named by CALL.
                        if (indirect_call) {
                            materialize(instruction->operands[0], kAddressReg);
                        }
                        // A record return needs a destination the callee copies
                        // into; the caller names it in R6. Load it after argument
                        // evaluation and target materialisation so neither can
                        // overwrite it.
                        const auto destination = aggregate_destination.find(instruction.get());
                        if (destination != aggregate_destination.end()) {
                            out << "  mov r6, r13\n";
                            out << "  sub r6, #" << (4u + 4u * destination->second) << "\n";
                        }
                        if (invoke) {
                            out << region_start << ":\n";
                        }
                        if (indirect_call) {
                            out << "  call r" << kAddressReg << "\n";
                        } else {
                            out << "  call " << callee->name << "\n";
                        }
                        if (invoke) {
                            // The return address the callee pushes is this label's
                            // address: the unwinder matches it as the region's
                            // inclusive end_pc.
                            out << region_start << ".end:\n";
                        }
                        if (stack_bytes != 0) {
                            out << "  add r15, #" << stack_bytes << "\n";
                        }                        if (instruction->type != nullptr &&
                            instruction->type->kind == ir::TypeKind::Float) {
                            // A floating-point result comes back in F0.
                            out << "  mov r7, r13\n";
                            out << "  sub r7, #" << (4u + 4u * slot_of.at(instruction.get()))
                                << "\n";
                            out << "  fst f0, [r7]\n";
                        } else if (instruction->type != nullptr &&
                                   instruction->type->kind != ir::TypeKind::Void) {
                            if (layout.call_results_in_r2.count(instruction.get()) != 0) {
                                // The call's single consumer is a pointer
                                // identity cast read from R2; no R6 hop and no
                                // result-home move. A debug home for the call
                                // itself still receives the value.
                                if (layout.debug_home_values.count(instruction.get()) != 0) {
                                    const auto slot = slot_of.find(instruction.get());
                                    if (slot != slot_of.end()) {
                                        frame_store("st", slot->second, "r2");
                                    }
                                }
                            } else {
                                out << "  mov r" << kValueReg << ", r2\n";
                                store_result(instruction.get(), kValueReg);
                            }
                        }
                        // Reload after the result has been captured; R2 may hold
                        // the return value before this point.
                        if (!emit_caller_spill(instruction.get(), true)) {
                            return std::nullopt;
                        }
                        record_region();
                        emit_normal_edge();
                        break;
                    }
                    case ir::Opcode::LandingPad: {
                        if (!function_has_landing_pad) {
                            error = "kr232 backend: landing pad has no frame scratch";
                            return std::nullopt;
                        }
                        // The unwinder leaves SP wherever its own calls left it
                        // and sets FP to the frame that owns this pad. Restore SP
                        // to the locals base ENTER allocated before anything can
                        // call -- a handler that calls __cxa_begin_catch, a
                        // destructor or user code would otherwise build its frame
                        // over the frames being unwound. Both operands are known
                        // here, so this is emitted code, not descriptor data
                        // (ADR 0065). `lea r15, [r13-frame]` is the ISA's
                        // base-displacement address computation; the assembler
                        // picks the d8, d16 or d32 form from the frame size.
                        out << "  lea r15, [r13-" << frame << "]\n";
                        // The pad is entered with the exception object in R2 and
                        // its typeinfo in R3: R0 and R1 are the constant
                        // registers. The LandingPad value is a pointer to the
                        // 8-byte scratch, whose first word is the object and
                        // whose second is the typeinfo, which is the shape the IR
                        // generation reads with a GEP +0 / +4.
                        const std::uint32_t scratch_offset = 8u + 4u * eh_scratch_slot;
                        out << "  mov r7, r13\n";
                        out << "  sub r7, #" << scratch_offset << "\n";
                        out << "  st [r7], r2\n";
                        out << "  st [r7+4], r3\n";
                        out << "  mov r" << kValueReg << ", r7\n";
                        store_result(instruction.get(), kValueReg);
                        break;
                    }
                    case ir::Opcode::Resume: {
                        // Continue the walk in this function's caller; the call
                        // has no normal edge, so a return is a trap rather than a
                        // fall-through with the stack in an unknown state.
                        if (instruction->operands.empty()) {
                            error = "kr232 backend: resume without an exception";
                            return std::nullopt;
                        }
                        materialize(instruction->operands[0], 2);
                        out << "  call _Unwind_Resume\n";
                        out << "  halt\n";
                        break;
                    }
                    case ir::Opcode::Unreachable:
                        // The instruction after code that cannot fall through,
                        // such as a throw. HALT terminates the machine instead of
                        // the old "opcode is not implemented".
                        out << "  halt\n";
                        break;
                    case ir::Opcode::Ret: {
                        if (instruction->operands.empty()) {
                            zero_into(2);
                        } else if (function->type != nullptr &&
                                   function->type->return_type != nullptr &&
                                   function->type->return_type->kind == ir::TypeKind::Float) {
                            // A floating-point result is returned in F0.
                            materialize_float(instruction->operands[0], 0);
                        } else if (returns_record) {
                            // Copy the record out to the destination the caller named
                            // in R6, and hand that pointer back in R2.
                            const std::uint32_t bytes =
                                type_bytes(function->type->return_type);
                            materialize(instruction->operands[0], kValueReg);
                            frame_load("ld", return_pointer_slot,
                                       "r" + std::to_string(kSecondReg));
                            // Copy in a loop rather than unrolling: a 9 KiB
                            // aggregate otherwise emits tens of thousands of
                            // instructions and overruns the branch range.
                            if (bytes > 0) {
                                const std::string copy_loop =
                                    label_tag + "copy" + std::to_string(next_copy++);
                                // R7 stays the destination base because it is
                                // returned in R2; R4 is the write cursor.
                                out << "  mov r4, r" << kSecondReg << "\n";
                                out << "  ld r5, #" << bytes << "\n";
                                out << copy_loop << ":\n";
                                out << "  ldbu r" << kAddressReg << ", [r"
                                    << kValueReg << "]+\n";
                                out << "  stb [r4]+, r" << kAddressReg << "\n";
                                out << "  sub r5, #1\n";
                                out << "  bne " << copy_loop << "\n";
                            }
                            out << "  mov r2, r" << kSecondReg << "\n";
                        } else {
                            materialize(instruction->operands[0], 2);
                        }
                        for (std::uint32_t reg = 8; reg <= 12; ++reg) {
                            if (reg == 11 ||
                                (layout.saved_register_mask &
                                 (1u << (reg - 8))) == 0) {
                                continue;
                            }
                            const std::uint32_t saved_offset =
                                4u + 4u * layout.saved_register_slots[reg - 8];
                            out << "  ld r" << reg << ", [r13-" << saved_offset
                                << "]\n";
                        }
                        out << "  leave #0\n";
                        out << "  ret\n";
                        break;
                    }
                    default:
                        error = "kr232 backend: opcode " +
                                std::to_string(static_cast<int>(instruction->opcode)) +
                                " is not implemented yet";
                        return std::nullopt;
                }
            }
        }
        // The function's end label closes the scope and bounds the F range. kr232
        // lowers every `ret` as an inline epilogue (`leave #0; ret`), so there is
        // no single pre-epilogue point without a branch per return; unlike KR32's
        // `.L<symbol>.ret`, the label therefore sits after the epilogue and the F
        // range includes it. A pc in the epilogue stays inside the function (and
        // its line is the return statement's line); the scope and the function
        // range end together. A target that wanted the reference's narrower range
        // would have to lower returns through one shared epilogue block first.
        out << ".L" << name << ".end:\n";
        // One lexical scope per function. The function and scope fields are the
        // symbol, matching V and W, so a consumer can join the records; krdbg
        // ignores K today.
        out << ".debug_scope " << name << " " << name << " - " << name
            << " .L" << name << ".end\n";
        // The exception descriptor (ADR 0065): 32-bit words, magic "32EH", the
        // function's half-open span, then one {start_pc, end_pc, landing_pad}
        // per protected call site with end_pc inclusive -- the return address
        // the call pushes. It carries no frame_size: the fixed [FP]/[FP+4]
        // chain steps a frame, and the pad restores SP from emitted code. Only a
        // function that contains an invoke has a protected region, so only it
        // gets a record; a function without one needs no metadata.
        if (function_has_invoke) {
            out << ".cpp_except\n";
            out << "  .word 0x48453233\n";
            out << "  .word " << name << "\n";
            out << "  .word .L" << name << ".end\n";
            out << "  .word " << eh_regions.size() << "\n";
            for (const EhRegion& region : eh_regions) {
                out << "  .word " << region.start << "\n";
                out << "  .word " << region.end << "\n";
                out << "  .word " << region.pad << "\n";
            }
            out << ".text." << name << "\n";
        }
    }
    std::string text = out.str();
    if (optimizes(level_)) {
        const int passes = is_aggressive(level_) ? 2 : 1;
        for (int pass = 0; pass < passes; ++pass) {
            const auto before = text;
            text = forward_frame_loads(text);
            text = fold_frame_addresses(text);
            text = reuse_frame_addresses(text);
            text = reuse_frame_addresses_across_blocks(text);
            text = fold_frame_addresses_to_lea(text);
            text = fold_frame_arithmetic_to_lea(text);
            text = coalesce_argument_moves_impl(text);
            text = coalesce_address_moves(text);
            text = forward_frame_loads_across_blocks(text);
            text = eliminate_local_dead_frame_stores(text);
            text = eliminate_dead_frame_stores(text);
            text = eliminate_dead_register_definitions(text);
            if (pass > 0 && text.size() >= before.size()) {
                text = before;
            }
        }
        // Run last: the earlier text passes predate auto-increment operands and
        // must not be asked to reason about the side-effecting base register.
        text = fold_auto_increment_addresses(text);
    }
    return text;
}

}  // namespace krc::backend
