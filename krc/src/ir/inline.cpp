#include "ir/passes.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace krc::ir {

namespace {

// A single call site of one callee: the block and the index within it. The
// module is re-scanned after every inline because inserting the cloned body
// moves every later index in the caller.
struct CallSite {
    BasicBlock* block = nullptr;
    std::size_t index = 0;
};

bool is_scalar(const TypePtr& type) {
    return type != nullptr && (type->kind == TypeKind::Integer ||
                               type->kind == TypeKind::Pointer ||
                               type->kind == TypeKind::Float);
}

bool is_inlineable(const Function& function, std::size_t max_body_instructions) {
    if (function.declaration || !function.type ||
        function.type->kind != TypeKind::Function || function.type->variadic ||
        function.blocks.size() != 1 ||
        function.linkage != Linkage::Internal) {
        return false;
    }
    if (!is_scalar(function.type->return_type) &&
        !(function.type->return_type &&
          function.type->return_type->kind == TypeKind::Void)) {
        return false;
    }
    for (const auto& parameter : function.parameters) {
        if (!is_scalar(parameter->type)) {
            return false;
        }
    }
    const auto& block = function.blocks.front();
    if (!block || !block->terminator() ||
        block->terminator()->opcode != Opcode::Ret) {
        return false;
    }
    if (block->instructions.size() > max_body_instructions) {
        return false;
    }
    for (const auto& instruction : block->instructions) {
        if (!instruction) {
            continue;
        }
        switch (instruction->opcode) {
        case Opcode::Alloca:
        case Opcode::Call:
        case Opcode::Invoke:
        case Opcode::Phi:
        case Opcode::LandingPad:
        case Opcode::Resume:
        case Opcode::VaStart:
        case Opcode::Br:
        case Opcode::CondBr:
        case Opcode::Switch:
        case Opcode::Unreachable:
        case Opcode::Intrinsic:
            return false;
        default:
            break;
        }
    }
    return true;
}

std::size_t call_sites(const Module& module, const Function* callee,
                       const Function* skip = nullptr) {
    std::size_t count = 0;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration || function.get() == skip) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (const auto& instruction : block->instructions) {
                if (instruction && instruction->opcode == Opcode::Call &&
                    !instruction->operands.empty() &&
                    instruction->operands.front() == callee) {
                    ++count;
                }
            }
        }
    }
    return count;
}

// A global initializer can name a function without any instruction mentioning
// it — a vtable slot or a callback table, which IRGen emits as a relocated
// ConstantAddressArray. Clearing such a definition would leave a dangling
// symbol, so a reference count has to include these references: the instruction
// scan below cannot see them. An address cast to an integer is not a relocatable
// initializer: IRGen lowers it to a `ptrtoint` store in `__krc_init_globals`,
// whose operand the instruction scan does count, so no numeric constant can
// name a function here.
bool referenced_by_global(const Module& module, const Value* function) {
    for (const auto& global : module.globals()) {
        if (!global || !global->initializer) {
            continue;
        }
        if (global->initializer->kind == ValueKind::ConstantAddressArray) {
            const auto* addresses =
                static_cast<const ConstantAddressArray*>(global->initializer);
            for (const auto* element : addresses->elements) {
                if (element == function) {
                    return true;
                }
            }
        }
    }
    return false;
}

std::size_t reference_count(const Module& module, const Function* callee) {
    std::size_t count = 0;
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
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
                for (const auto* operand : instruction->operands) {
                    if (operand == callee) {
                        ++count;
                    }
                }
            }
        }
    }
    if (referenced_by_global(module, callee)) {
        ++count;
    }
    return count;
}

std::optional<CallSite> find_call_site(const Module& module,
                                       const Function* callee,
                                       const Function* skip) {
    for (const auto& function : module.functions()) {
        if (!function || function->declaration || function.get() == skip) {
            continue;
        }
        for (const auto& block : function->blocks) {
            if (!block) {
                continue;
            }
            for (std::size_t index = 0; index < block->instructions.size();
                 ++index) {
                const auto* call = block->instructions[index].get();
                if (call && call->opcode == Opcode::Call &&
                    !call->operands.empty() &&
                    call->operands.front() == callee) {
                    return CallSite{&*block, index};
                }
            }
        }
    }
    return std::nullopt;
}

void replace_uses(Module& module, const Value* from, Value* to) {
    for (const auto& function : module.functions()) {
        if (!function || function->declaration) {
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
                for (auto*& operand : instruction->operands) {
                    if (operand == from) {
                        operand = to;
                    }
                }
                for (auto& incoming : instruction->incoming) {
                    if (incoming.first == from) {
                        incoming.first = to;
                    }
                }
            }
        }
    }
}

bool inline_at(Module& module, BasicBlock& block, std::size_t index,
               const Function& callee, std::size_t& clone_serial) {
    auto* call = block.instructions[index].get();
    if (!call || call->opcode != Opcode::Call ||
        call->operands.size() != callee.parameters.size() + 1) {
        return false;
    }

    // A clone keeps a name so the dump can print it and so two inlined copies of
    // the same source value are told apart. The name is qualified by the callee
    // (which says where the value came from) and a module-wide serial (which
    // makes it unique); both are functions of the module, never of an address.
    const auto clone_name = [&](const Instruction& source) {
        const std::string base = source.name.empty() ? std::string{"tmp"} : source.name;
        return callee.name + "." + base + ".inline." +
               std::to_string(clone_serial++);
    };

    std::unordered_map<const Value*, Value*> remap;
    for (std::size_t parameter = 0; parameter < callee.parameters.size();
         ++parameter) {
        remap.emplace(callee.parameters[parameter].get(),
                      call->operands[parameter + 1]);
    }

    const auto& callee_block = callee.blocks.front();
    Value* returned = nullptr;
    for (const auto& instruction : callee_block->instructions) {
        if (!instruction) {
            continue;
        }
        if (instruction->opcode == Opcode::Ret) {
            if (!instruction->operands.empty()) {
                const auto found = remap.find(instruction->operands.front());
                returned = found == remap.end()
                               ? instruction->operands.front()
                               : found->second;
            }
            break;
        }
        auto clone = std::make_unique<Instruction>(*instruction);
        clone->parent = &block;
        // A void instruction has no result to name; a value-producing one must
        // not print as a bare `%`.
        clone->name = clone->type && !is_void(clone->type) ? clone_name(*instruction)
                                                           : std::string{};
        clone->incoming.clear();
        clone->successors.clear();
        clone->switch_cases.clear();
        clone->default_successor = nullptr;
        for (auto*& operand : clone->operands) {
            const auto found = remap.find(operand);
            if (found != remap.end()) {
                operand = found->second;
            }
        }
        remap.emplace(instruction.get(), clone.get());
        block.instructions.insert(block.instructions.begin() + index,
                                  std::move(clone));
        ++index;
    }

    replace_uses(module, call, returned);
    block.instructions.erase(block.instructions.begin() + index);
    return true;
}

// The size policy's no-growth budget, in machine instructions rather than bytes
// because the IR does not know the target's encoding.
//
// Removing the callee removes its prologue and epilogue. KR32 and KR16 emit six
// instructions for it (frame push, frame setup, stack teardown, frame pop, return
// and its stack adjustment; the argument-home stores and any save/restore pairs
// only add to the saving), so the default floor is six. KR216 and KR232 fold the
// frame into ENTER and LEAVE, three instructions including the return, and the
// frame model supplies that smaller floor. Each removed call site also removes
// its CALL instruction — one instruction, one word. Against that, a body cloned
// into a caller that already had the callee's call inlined once adds one more
// copy per extra call site, so the budget is
//
//     (sites - 1) * body_instructions <= sites + frame_floor
//
// with `body_instructions` charged the largest machine expansion the backends
// produce for each IR instruction. The bound is deliberately pessimistic: every
// arithmetic operation is charged two operand loads, the operation and a result
// store, which is the slot form a cloned value can land in.
constexpr std::size_t kInlineFrameInstructions = 6;
constexpr std::size_t kSizeInlineMaxCallSites = 8;
// The body cap `-O2`'s policy applies; a size-policy single-call-site inline of
// a body this small must keep the same decision so `-Os` can never exceed `-O2`.
constexpr std::size_t kSpeedInlineMaxBody = 12;
// The size policy's larger single-call-site body cap. Measurement over the
// corpus, runtimes and fixture sweep (docs/optimize.md §14.2) shows raising it
// changes no file and lowering it to `-O2`'s 12 loses bytes, so it is the
// smallest cap that produces the measured shrink rather than a conservative
// guess.
constexpr std::size_t kSizeInlineMaxBody = 64;

bool size_bounded_type(TypePtr type) {
    if (!type) {
        return true;
    }
    switch (type->kind) {
    case TypeKind::Void:
    case TypeKind::Pointer:
    case TypeKind::Function:
        return true;
    case TypeKind::Integer:
        // A 64-bit integer is lowered as a low/high pair, which more than
        // doubles an operation's expansion.
        return type->bits <= 32;
    case TypeKind::Float:
        return type->bits <= 64;
    default:
        // Array, struct, union: an aggregate copy is a sequence, not one
        // instruction.
        return false;
    }
}

// Machine instructions one cloned IR instruction can add, or nullopt when the
// lowering is unbounded enough that the budget cannot answer for it. The numbers
// are upper bounds; the cost model is documented on kInlineFrameInstructions.
std::optional<std::size_t> size_instruction_cost(const Instruction& instruction) {
    if (!size_bounded_type(instruction.type)) {
        return std::nullopt;
    }
    for (const auto* operand : instruction.operands) {
        if (operand && !size_bounded_type(operand->type)) {
            return std::nullopt;
        }
    }
    if (instruction.opcode == Opcode::Alloca) {
        // A frame slot is reserved by the prologue; the instruction itself
        // materialises an address.
        return 3;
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
    // Division and remainder are not trapping here: they are executed on the
    // cloned path exactly as often as before, because only the copy count
    // changes, so their instruction cost is bounded like the other arithmetic.
    case Opcode::UDiv:
    case Opcode::SDiv:
    case Opcode::URem:
    case Opcode::SRem:
    case Opcode::FAdd:
    case Opcode::FSub:
    case Opcode::FMul:
    case Opcode::FDiv:
        return 4;
    case Opcode::ICmp:
    case Opcode::FCmp:
        return 4;
    case Opcode::Load:
        return 2;
    case Opcode::Store:
        return 3;
    case Opcode::GetElementPtr:
        return 3;
    case Opcode::Trunc:
    case Opcode::ZExt:
    case Opcode::SExt:
    case Opcode::FPTrunc:
    case Opcode::FPExt:
    case Opcode::FPToUI:
    case Opcode::FPToSI:
    case Opcode::UIToFP:
    case Opcode::SIToFP:
    case Opcode::BitCast:
    case Opcode::PtrToInt:
    case Opcode::IntToPtr:
        return 3;
    default:
        // Select lowers to a branch and two moves; an aggregate or intrinsic
        // copy is a sequence; anything else is not charged for by this budget.
        return std::nullopt;
    }
}

std::optional<std::size_t> size_body_cost(const Function& callee) {
    const auto& block = callee.blocks.front();
    std::size_t total = 0;
    for (const auto& instruction : block->instructions) {
        if (!instruction || is_terminator(instruction->opcode)) {
            continue;
        }
        const auto cost = size_instruction_cost(*instruction);
        if (!cost) {
            return std::nullopt;
        }
        total += *cost;
    }
    return total;
}

// The size policy: every call site of a callee whose copies fit the removing
// side's budget. On a target whose frame access is fixed-width one call site
// always fits, because the body only relocates and the frame and the CALL
// disappear.
//
// The frame-aware half answers a different question: a body that only relocates
// can still grow the text on a target whose frame access widens past a direct
// displacement, because the slots it spills land in the caller's frame and can
// push an access into a scratch-register address sequence. The budget refuses
// such an inline unless every caller's frame stays inside the target's direct
// range once the cloned body's slots are added. `frame_bytes` is the backend's
// own layout, and `slot_bytes` charges each cloned value one target slot plus a
// slot of alignment slack, so the estimate is an upper bound on the growth.

// How many calls of `callee` one function contains.
std::size_t call_sites_in(const Function& caller, const Function* callee) {
    std::size_t count = 0;
    for (const auto& block : caller.blocks) {
        if (!block) {
            continue;
        }
        for (const auto& instruction : block->instructions) {
            if (instruction && instruction->opcode == Opcode::Call &&
                !instruction->operands.empty() &&
                instruction->operands.front() == callee) {
                ++count;
            }
        }
    }
    return count;
}

// Upper bound on the frame bytes one cloned copy of `callee`'s body reserves.
// Only an instruction whose cloning reserves a slot counts; a store does not.
std::size_t body_slot_bytes(const Function& callee,
                            const SizeInlineFrameModel& frame_model) {
    std::size_t total = 0;
    for (const auto& instruction : callee.blocks.front()->instructions) {
        if (!instruction || is_terminator(instruction->opcode)) {
            continue;
        }
        total += frame_model.slot_bytes(*instruction);
    }
    return total;
}

// True when cloning every call site of `callee` keeps every caller's frame
// inside the target's direct displacement, so no access can widen.
bool frame_growth_is_direct(const Module& module, const Function& callee,
                            const SizeInlineFrameModel& frame_model) {
    const auto body = body_slot_bytes(callee, frame_model);
    for (const auto& function : module.functions()) {
        if (!function || function->declaration || function.get() == &callee) {
            continue;
        }
        const auto sites = call_sites_in(*function, &callee);
        if (sites == 0) {
            continue;
        }
        const auto frame = frame_model.frame_bytes(*function);
        if (frame + sites * body > frame_model.direct_frame_limit) {
            return false;
        }
    }
    return true;
}

bool size_policy_allows(const Module& module, const Function& callee,
                        std::size_t sites,
                        const SizeInlineFrameModel& frame_model) {
    if (sites == 0 || sites > kSizeInlineMaxCallSites) {
        return false;
    }
    // One call site cannot grow the text on a target whose frame access is
    // fixed-width: the body moves rather than being duplicated, and the CALL, the
    // frame and the descriptor disappear. The body cap is larger at `-Os` only
    // for that reason. A target with a widening frame prices the growth instead.
    if (sites == 1) {
        if (!frame_model.prices_frames()) {
            return true;
        }
        // A body `-O2` would also inline keeps `-O2`'s decision: refusing it
        // could make `-Os` larger than `-O2` wherever the `-O2` inline was the
        // smaller form, and a target whose frame widens is exactly where the two
        // can disagree.
        const bool speed_inlines = callee.blocks.front()->instructions.size() <=
                                   kSpeedInlineMaxBody;
        return speed_inlines ||
               frame_growth_is_direct(module, callee, frame_model);
    }
    const auto body = size_body_cost(callee);
    if (!body) {
        return false;
    }
    const std::size_t added = (sites - 1) * *body;
    const std::size_t frame_instructions =
        frame_model.prices_frames() ? frame_model.frame_instructions
                                    : kInlineFrameInstructions;
    const std::size_t saved = sites + frame_instructions;
    if (added > saved) {
        return false;
    }
    // The instruction budget above assumes the body relocates to the same
    // encodings. Where the frame can widen that assumption is false, so the
    // frame must be proven direct as well.
    return !frame_model.prices_frames() ||
           frame_growth_is_direct(module, callee, frame_model);
}

}  // namespace

PassChange inline_small_functions(Module& module, InlinePolicy policy,
                                  const SizeInlineFrameModel& frame_model) {
    PassChange change;
    const std::size_t max_body =
        policy == InlinePolicy::Size ? kSizeInlineMaxBody : kSpeedInlineMaxBody;
    // Clone names carry this serial, so they are unique within the module and
    // stable for the same input. It survives the fixed-point iterations below,
    // which is what keeps an earlier inline's names from colliding with a later
    // one's.
    std::size_t clone_serial = 0;
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& function : module.functions()) {
            if (!function || !is_inlineable(*function, max_body)) {
                continue;
            }
            const auto total_sites = call_sites(module, function.get());
            const auto external_sites =
                call_sites(module, function.get(), function.get());
            const auto self_sites = total_sites - external_sites;
            if (policy == InlinePolicy::Speed) {
                // `reference_count` also counts a name in a global initializer,
                // so a callee whose only surviving reference is a vtable or a
                // callback table is not inlined and cleared.
                if (total_sites != 1 ||
                    reference_count(module, function.get()) != 1) {
                    continue;
                }
            } else {
                // A recursive callee is not inlined: its call sites cannot all
                // disappear, so a partial inline would spend the budget without
                // the frame saving it was counted against.
                if (self_sites != 0) {
                    continue;
                }
                if (reference_count(module, function.get()) != total_sites ||
                    !size_policy_allows(module, *function, total_sites,
                                        frame_model)) {
                    continue;
                }
            }
            // Inline every call site of the callee, rescanning after each one
            // because the inserted body moves the indices behind it.
            std::size_t inlined = 0;
            for (;;) {
                const auto site =
                    find_call_site(module, function.get(), function.get());
                if (!site) {
                    break;
                }
                if (!inline_at(module, *site->block, site->index, *function,
                               clone_serial)) {
                    break;
                }
                ++inlined;
                ++change.functions_inlined;
            }
            if (inlined == 0) {
                continue;
            }
            changed = true;
            // A caller that is itself a call site cannot keep a dangling call:
            // if every site was inlined the definition has no user left, and
            // the module drops it so the backend emits no frame for it.
            if (call_sites(module, function.get()) == 0) {
                function->blocks.clear();
                function->declaration = true;
            }
        }
    }
    return change;
}

}  // namespace krc::ir
