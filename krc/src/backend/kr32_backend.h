#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <map>
#include <string_view>
#include <unordered_set>

#include "backend/machine_ir.h"
#include <vector>

#include "backend/peephole.h"
#include "ir/ir.h"
#include "krc/target/target.h"

namespace krc::backend {

// Folds `LEA Rd, [R7 + d]` followed by `ADD Rd, Rd, #k` into one
// `LEA Rd, [R7 + d + k]`. The two instructions compute the same 32-bit address
// and neither touches the flags, so the pair and the folded LEA are one
// computation; the summed displacement reaches the assembler's extension word
// exactly as far as the two instructions did between them. The window looks
// through `.Ldbg.` line labels only: any other label or instruction between the
// pair ends it, because a branch target would enter at the ADD. This is the
// text form of the frame-address fold for shapes the GEP lowering cannot see
// (a constant added by a separate IR instruction).
[[nodiscard]] std::string fold_lea_add(std::string_view assembly);

class Kr32Backend {
public:
    // The constructor's default is `-O0` so a direct caller can request the
    // unoptimised path without naming it. `krc` passes the level explicitly, and
    // its own default is `-O2` (ADR 0077).
    Kr32Backend(const ir::Module& module, const target::TargetProfile& profile,
                OptimizationLevel level = OptimizationLevel::O0);

    [[nodiscard]] std::optional<std::string> emit(std::string& error) const;
    [[nodiscard]] const std::string& debug_info() const { return debug_info_; }

    // The frame this function needs, in bytes. Public so `--dump-stats` can report
    // the metric S4 is measured by (docs/optimize.md §7) without emitting anything.
    [[nodiscard]] std::uint32_t frame_bytes(const ir::Function& function) const;

    // The machine-level form of the last emission, per function symbol. R1's plan is
    // to move emission onto this representation in place rather than to write a second
    // selection pass beside the emitter, so the recording grows as more emit sites are
    // converted; a function absent from the map has not been converted at all. Exposed
    // for the tests that hold the conversion to byte-identical output.
    [[nodiscard]] const machine::Function* machine_function(std::string_view symbol) const;

private:
    struct FrameLayout {
        std::unordered_map<const ir::Value*, std::uint32_t> slots;
        std::unordered_map<const ir::Instruction*, std::uint32_t> alloca_offsets;
        // At every optimised level: the `<parameter>.addr` allocas that own no
        // storage of their own because their object is aliased onto the
        // parameter's ABI home, and the copy stores whose value the prologue
        // already wrote. Both are omitted from the emitted function; see
        // `parameter_alloca_aliases`.
        std::unordered_set<const ir::Instruction*> coalesced_allocas;
        std::unordered_set<const ir::Instruction*> coalesced_stores;
        std::uint32_t outgoing_size = 0;
        std::uint32_t float_temp = 0;
        // Where the incoming memory-class return destination (R4) is saved.
        std::uint32_t return_pointer = 0;
        bool has_return_pointer = false;
        // Eight bytes a landing pad writes the exception object pointer and its
        // typeinfo into (ADR 0026).
        std::uint32_t eh_scratch = 0;
        bool has_eh_scratch = false;
        // Where R8, R9 and R10 are saved for a function that keeps a value in
        // one of them across a call.
        std::uint32_t callee_saved_offsets[3] = {0, 0, 0};
        std::uint32_t frame_size = 0;
    };

    // One call site that can unwind, as the `.cpp_except` descriptor records
    // it: the call's address, the return address it pushes, and the pad the
    // unwinder enters instead of returning.
    struct EhRegion {
        std::string start;
        std::string end;
        std::string pad;
    };

    // A recorded source variable kept in a callee-saved register over one loop:
    // the shape `setup_user_pages` and `walk` have. The frame home is still
    // written at every assignment, so the `V` record is true outside the range;
    // inside it the `P` record this describes is honoured instead, and the two
    // agree at every instruction boundary the register is updated on.
    struct LoopLocal {
        // The source name without IRGen's `.addr` marker, as the `V` record spells it.
        std::string name;
        std::uint32_t reg = 0;
        // The last store before the loop. Its constant seeds the register, and it
        // is the last instruction of its block so no branch intervenes.
        const ir::Instruction* init_store = nullptr;
        // The loop header and the block after the loop; `P`'s half-open range.
        const ir::BasicBlock* header = nullptr;
        const ir::BasicBlock* exit = nullptr;
        // The reads inside the loop, replaced by the register.
        std::unordered_set<const ir::Instruction*> loads;
    };

    // One conditional branch a boolean-materialisation diamond collapses into.
    // `compare` names a comparison whose 0/1 result used to be stored to a frame slot
    // (or copied through a phi) and reloaded at the join; the branch tests it
    // directly. When the incoming value is a constant the branch becomes a plain jump
    // in `jump_target`. `true_target` is the join's true successor and `false_target`
    // its false successor, so the predicate polarity and the successor order the IR
    // gave the join are preserved.
    struct ThreadedBranch {
        const ir::Instruction* compare = nullptr;
        const ir::BasicBlock* jump_target = nullptr;
        const ir::BasicBlock* true_target = nullptr;
        const ir::BasicBlock* false_target = nullptr;
    };
    // A conditional branch whose edge to a dropped join is redirected to that join's
    // successor: `true_target`/`false_target` replace the emitted label of successor
    // 0/1. Null means "keep the IR successor".
    struct RedirectedBranch {
        const ir::BasicBlock* true_target = nullptr;
        const ir::BasicBlock* false_target = nullptr;
    };

    // Finds the boolean-materialisation diamonds in `function` and plans what the
    // emitter replaces them with: an ICmp whose only reader is a bool phi or a bool
    // frame slot that only a conditional branch reads is fused into the branch, the
    // stores, moves and reloads disappear, and the join block is not printed. Only
    // shapes whose every incoming edge can be decided at the predecessor are planned;
    // anything else is left exactly as the IR wrote it. A chain of `||`/`&&` links is
    // collapsed as one diamond: the constant one link seeds for the next is threaded
    // through that link's join instead of leaving a block the chain cannot remove.
    void plan_boolean_diamonds(const ir::Function& function) const;
    // Chooses the order the emitter prints `function`'s blocks in: a greedy trace
    // that keeps one successor of a conditional branch physically next, so the
    // branch falls through instead of jumping over the other edge. `block_layout_`
    // is filled for every function, with the IR order when the trace would not save
    // a branch or when a loop-local `P` range must stay contiguous.
    void plan_block_layout(const ir::Function& function) const;
    // The blocks a terminator can actually branch to after the boolean-diamond
    // plans were applied: a threaded branch names the join's successors, a
    // redirected edge names the arm it now reaches. The layout and the emitter's
    // fall-through decision both use this so they cannot disagree.
    [[nodiscard]] std::vector<const ir::BasicBlock*> emitted_successors(
        const ir::Instruction& terminator) const;
    // The number of branch instructions `order` costs: a conditional branch with
    // neither successor next is two branches, an unconditional branch to a block
    // that is not next is one, and a fall-through is free.
    [[nodiscard]] std::uint64_t layout_cost(
        const std::vector<const ir::BasicBlock*>& order) const;
    [[nodiscard]] FrameLayout layout_function(const ir::Function& function) const;
    // The optimised-level parameter home, and the reason this is a layout
    // decision rather than an IR pass: the IR promotion at `-O2`/`-Os` would
    // delete the recorded variable's debug home, while a parameter's `V` record
    // already names the ABI home. A `<parameter>.addr = alloca <parameter type>`
    // of one word or narrower, non-volatile, non-floating, in a non-variadic
    // function, whose first access in the entry block is the copy store of the
    // parameter, aliases the parameter's ABI home: the object and the alloca's
    // pointer word disappear and the copy store is suppressed. Loads and later
    // stores through the alloca then address the ABI home, which is sound only
    // when every use of the parameter value precedes the first store of a
    // different value and no use of the parameter value is in another block.
    // More than one alloca for one parameter is refused. The map value is the
    // copy store to suppress.
    [[nodiscard]] std::unordered_map<const ir::Instruction*, const ir::Instruction*>
    parameter_alloca_aliases(const ir::Function& function) const;
    [[nodiscard]] std::optional<std::uint32_t> value_slot(
        const ir::Function& function, const FrameLayout& layout, const ir::Value* value,
        std::string& error) const;
    [[nodiscard]] std::uint64_t size_of(ir::TypePtr type, std::string& error) const;
    [[nodiscard]] std::uint64_t align_of(ir::TypePtr type) const;
    // True for an aggregate returned through the hidden destination pointer in
    // R4 rather than in registers.
    [[nodiscard]] bool is_memory_class_return(ir::TypePtr type) const;
    void emit_function(std::string& out, const ir::Function& function,
                       const FrameLayout& layout) const;
    // A `phi` has no code of its own: its value arrives on the incoming edge, so
    // the copy is emitted at the end of each predecessor, before its terminator.
    // An edge that is critical at both ends has nowhere to put that copy, so it
    // is refused loudly rather than miscompiled — see `docs/optimize.md` E6,
    // whose pass splits those edges before inserting any `phi`.
    void emit_phi_copies(std::string& out, const ir::Function& function,
                         const FrameLayout& layout, const ir::BasicBlock& block,
                         const ir::Instruction& terminator) const;
    // Copies an aggregate of `size` bytes between two frame or register-relative
    // memory operands: full 4-byte words first, then a 16-bit and/or 8-bit tail.
    // The final partial word never reads or writes past the object (H-06).
    void emit_aggregate_copy(std::string& out, machine::Operand destination,
                             machine::Operand source, std::uint64_t size) const;
    // Register-class aggregate moves: full words in consecutive argument or
    // return registers with a 16/8-bit tail, so a 3-, 5-, 6- or 7-byte record
    // is moved without reading or writing past its frame slot. The scratch
    // register must be caller-saved and outside the target register range.
    void emit_aggregate_register_load(std::string& out, std::uint32_t slot,
                                      std::size_t first_register,
                                      std::uint64_t size,
                                      unsigned scratch_register) const;
    void emit_aggregate_register_store(std::string& out, std::uint32_t slot,
                                       std::size_t first_register,
                                       std::uint64_t size,
                                       unsigned scratch_register) const;
    // Records the first unrecoverable emission error. emit() returns nullopt
    // with this message instead of leaving a runtime HALT or an unsupported
    // constant silently lowered to zero (M-26).
    void fail(std::string message) const;
    // `following_block` is the block the emitter prints next, which is the block
    // control falls into when a terminator does not branch. The order is
    // `plan_block_layout`'s; nothing is emitted between one block's last instruction
    // and the next block's label, so that is the lay-out a conditional branch can
    // exploit; a null pointer means nothing follows in this function.
    void emit_instruction(std::string& out, const ir::Function& function,
                          const FrameLayout& layout, const ir::Instruction& instruction,
                          const ir::BasicBlock* following_block) const;
    void load_value(std::string& out, const ir::Function& function, const FrameLayout& layout,
                    const ir::Value* value, std::string_view reg) const;
    // Loads the low 32 bits of an integer value, whether or not the value is
    // wider than a word. Index and condition uses need only the low word.
    void load_low_word(std::string& out, const ir::Function& function,
                       const FrameLayout& layout, const ir::Value* value,
                       std::string_view reg) const;
    // Leaves a 64-bit integer in the register pair R0 (low) and R1 (high).
    void load_wide(std::string& out, const ir::Function& function, const FrameLayout& layout,
                   const ir::Value* value) const;
    // Stores the R0/R1 pair into the two words reserved for the instruction.
    void store_wide(std::string& out, const ir::Function& function, const FrameLayout& layout,
                    const ir::Instruction& instruction) const;
    void emit_wide_binary(std::string& out, const ir::Function& function,
                          const FrameLayout& layout, const ir::Instruction& instruction) const;
    void emit_wide_icmp(std::string& out, const ir::Function& function,
                        const FrameLayout& layout, const ir::Instruction& instruction) const;
    // The 64-bit division helpers this module calls, in declaration order.
    [[nodiscard]] std::vector<std::string> wide_division_helpers() const;
    void load_fp(std::string& out, const ir::Function& function, const FrameLayout& layout,
                 const ir::Value* value, std::string_view reg) const;
    void store_fp(std::string& out, const ir::Function& function, const FrameLayout& layout,
                  const ir::Instruction& instruction, std::string_view reg) const;
    void add_debug_type(ir::TypePtr type) const;
    void store_value(std::string& out, const ir::Function& function,
                     const FrameLayout& layout, const ir::Instruction& instruction,
                     std::string_view reg) const;
    // Lowers an Opcode::Intrinsic to the KR32 tile, atomic and syscall
    // instructions it names.
    void emit_intrinsic(std::string& out, const ir::Function& function,
                        const FrameLayout& layout, const ir::Instruction& instruction) const;
    void emit_atomic_load(std::string& out, const ir::Function& function,
                          const FrameLayout& layout, const ir::Instruction& instruction) const;
    void emit_atomic_store(std::string& out, const ir::Function& function,
                           const FrameLayout& layout, const ir::Instruction& instruction) const;
    void emit_atomic_rmw(std::string& out, const ir::Function& function,
                         const FrameLayout& layout, const ir::Instruction& instruction) const;
    void emit_atomic_compare_exchange(std::string& out, const ir::Function& function,
                                      const FrameLayout& layout,
                                      const ir::Instruction& instruction) const;
    void emit_load_linked(std::string& out, const ir::Function& function,
                          const FrameLayout& layout, const ir::Instruction& instruction) const;
    void emit_store_conditional(std::string& out, const ir::Function& function,
                                const FrameLayout& layout, const ir::Instruction& instruction) const;
    void emit_syscall_intrinsic(std::string& out, const ir::Function& function,
                                const FrameLayout& layout, const ir::Instruction& instruction) const;
    [[nodiscard]] std::string block_label(const ir::Function& function,
                                          const ir::BasicBlock& block) const;
    [[nodiscard]] std::string escape_string(const std::vector<std::uint8_t>& bytes) const;
    mutable std::size_t compare_label_counter_ = 0;
    mutable std::size_t wide_label_counter_ = 0;
    mutable std::size_t atomic_label_counter_ = 0;
    // The call sites of the function currently being emitted.
    mutable std::vector<EhRegion> eh_regions_;
    // The comparisons of the function currently being emitted whose only use is
    // a conditional branch, so the branch carries the comparison and the boolean
    // is never materialised.
    mutable std::unordered_set<const ir::Instruction*> folded_conditions_;
    // Pointer-to-pointer bitcasts that exist only as a GEP base. The GEP names
    // the cast's operand directly, so the cast needs no value or move of its own.
    mutable std::unordered_set<const ir::Instruction*> elided_casts_;
    // The boolean-materialisation diamonds `plan_boolean_diamonds` found in the
    // function currently being emitted: the terminators it replaces, the
    // instructions it removes from the printed function, and the join blocks it
    // does not print at all.
    mutable std::unordered_map<const ir::Instruction*, ThreadedBranch> threaded_branches_;
    mutable std::unordered_map<const ir::Instruction*, RedirectedBranch> redirected_branches_;
    mutable std::unordered_set<const ir::Instruction*> dropped_instructions_;
    mutable std::unordered_set<const ir::BasicBlock*> dropped_blocks_;
    // The order the emitter prints the blocks of the function being emitted in,
    // with dropped blocks already removed. See `plan_block_layout`.
    mutable std::vector<const ir::BasicBlock*> block_layout_;

    // At an optimised level: the values that live in a register instead of a
    // frame slot. Empty at `-O0`, which is what keeps that level's output
    // byte-identical (ADR 0049). Filled per function by `compute_allocation`.
    mutable std::unordered_map<const ir::Value*, std::uint32_t> allocated_registers_;
    // R8-R10 assigned to values that must survive calls, saved in frame slots.
    mutable std::vector<unsigned> callee_saved_;
    // The one recorded loop counter this function keeps in a callee-saved
    // register, if it has the shape `allocate_loop_local` proves.
    mutable std::optional<LoopLocal> loop_local_;
    // One scalar load or store whose address is a chain of single-use constant
    // GEPs and identity pointer casts folded into a base+displacement access.
    // `offset` is the 32-bit wrapped byte displacement the GEPs would have added.
    struct FoldedAccess {
        const ir::Value* base = nullptr;
        std::int32_t offset = 0;
    };
    // Plans keyed by the Load or Store instruction. `folded_address_instructions_`
    // names the GEP and BitCast instructions on those chains, which emit no code
    // and reserve no frame slot of their own.
    mutable std::unordered_map<const ir::Instruction*, FoldedAccess> folded_accesses_;
    mutable std::unordered_set<const ir::Instruction*> folded_address_instructions_;
    // Machine instructions recorded while emitting, per function symbol. See
    // `machine_function`.
    mutable std::map<std::string, machine::Function> machine_functions_;
    // The function being emitted, so a converted site can record without being told
    // which function it is in.
    mutable machine::Function* recording_ = nullptr;
    // `ADR 0051`: the virtual register each IR value lives in, and the next one to
    // hand out. Cleared per function so numbering is stable within a function.
    mutable std::unordered_map<const ir::Value*, int> virtual_registers_;
    mutable int next_virtual_register_ = 0;

    // Prints `instruction` and records it against the function being emitted, so that
    // the text and the machine form cannot disagree: one call site produces both.
    void emit_machine(std::string& out, const machine::Instruction& instruction) const;

    // `MOV <destination>, <source>`, and `LEA <destination>, [<symbol>]`. Both are
    // frequent enough in `load_value` to be worth naming rather than spelling out at
    // each site.
    void emit_move(std::string& out, const machine::Operand& destination,
                   const machine::Operand& source) const;
    void emit_symbol_address(std::string& out, const machine::Operand& destination,
                             const std::string& symbol) const;
    // The shapes the control-flow and arithmetic sites emit: a compare, a branch to a
    // label, a two-operand ALU instruction, and a call through a symbol.
    void emit_compare(std::string& out, const machine::Operand& left,
                      const machine::Operand& right) const;
    void emit_jump(std::string& out, machine::Opcode opcode, const std::string& label) const;
    // The control-flow tail of a conditional branch. `taken` branches to `true_label`
    // and `inverted` to `false_label`; both are KR32 mnemonics, and one the machine
    // form does not name is printed as text rather than substituted. When the layout
    // puts one successor next, a single conditional branch to the other is enough,
    // and the unconditional `JMP` is not emitted. Both successors being next means
    // they are the same block, where one branch to it is still correct.
    void emit_conditional_branch(std::string& out, std::string_view taken,
                                 std::string_view inverted, const std::string& true_label,
                                 const std::string& false_label, bool true_falls_through,
                                 bool false_falls_through) const;
    void emit_binary(std::string& out, machine::Opcode opcode,
                     const machine::Operand& destination, const machine::Operand& left,
                     const machine::Operand& right) const;
    void emit_call(std::string& out, const std::string& symbol) const;
    // A store names its destination address first and the source register second:
    // `STORE [addr], Rs`, the assembler's textual order.
    void emit_store(std::string& out, const machine::Operand& address,
                    const machine::Operand& source) const;
    // A store whose mnemonic is chosen by the stored type (`STORE`, `STORE8`,
    // `STORE16`). Destination address first, source register second.
    void emit_store_opcode(std::string& out, std::string_view mnemonic,
                           const machine::Operand& address,
                           const machine::Operand& source) const;
    // A load whose mnemonic is chosen by the loaded type (`LOAD`, `LOAD8S`, ...).
    void emit_load_opcode(std::string& out, std::string_view mnemonic,
                          const machine::Operand& destination,
                          const machine::Operand& address) const;
    // A zero double: two integer zeroes into the float scratch area, then an
    // `FLOAD` of it. `single` selects `FLOAD.W` over `FLOAD.D`.
    void emit_zero_float(std::string& out, const FrameLayout& layout, std::string_view reg,
                         bool single) const;
    // A two-operand float conversion, whose result register differs from its source.
    void emit_convert(std::string& out, machine::Opcode opcode,
                      const machine::Operand& destination,
                      const machine::Operand& source) const;
    // `LEA <destination>, <address>`: a frame slot or a symbol.
    void emit_lea(std::string& out, const machine::Operand& destination,
                  const machine::Operand& address) const;

    // The virtual register for an IR value, assigned on first sight (ADR 0051).
    int vreg_for(const ir::Value* value) const;
    // Annotate the instruction just recorded with the value it defines or reads.
    // Separate from `emit_machine` so that a call site says what it means: these
    // modify the recording only, never the text.
    void annotate_destination(const ir::Value* value) const;
    void annotate_source(const ir::Value* value) const;
    // Runs the register allocator over one function and keeps the values KR32 can
    // actually hold: a word integer or pointer defined by an instruction, never
    // an alloca, a phi definition or a phi operand. The caller-saved R12-R15 pool
    // keeps a value whose whole life is one block with no call
    // (`keep_local_allocations`), or one that crosses blocks when no call-like
    // instruction lies on a path from its definition to a use
    // (`keep_cross_block_allocations`). A value that does cross a call is left
    // to `allocate_callee_saved` (R8-R10) and `allocate_loop_local`.
    void compute_allocation(const ir::Function& function) const;
    // Plans member/field addressing: a scalar Load or Store whose address is a
    // chain of single-use constant-offset GEPs and identity pointer bitcasts can
    // consume the base register (or a frame base) directly as `[Rb + disp]`, so
    // the GEP/bitcast chain emits no code. The plan is only made when every chain
    // instruction and the access share a block, no other use exists, a register
    // base is not written between its last chain use and the access, and a
    // parameter base has no alloca store that could rewrite its ABI home.
    void plan_folded_addresses(const ir::Function& function) const;
    // The byte offset of a GetElementPtr whose indices are all constant integers;
    // nullopt when any index is dynamic or an aggregate index is invalid. The
    // result is the 32-bit wrapped displacement the GEP's ADD would have used.
    [[nodiscard]] std::optional<std::int32_t> constant_gep_offset(
        const ir::Instruction& instruction, std::string& error) const;
    void coalesce_call_arguments(const ir::Function& function) const;
    void allocate_callee_saved(const ir::Function& function) const;
    // E9, the `P` producer: keeps a recorded loop counter in a callee-saved
    // register over the loop and records that range, while every assignment still
    // writes the variable's frame home. Refuses every shape it cannot prove: a
    // store outside the preheader or the latch, a use of the value outside the
    // loop, more than one way out of the loop, or a call inside it.
    void allocate_loop_local(const ir::Function& function) const;
    // The register an instruction's result belongs in: its allocated register at
    // an optimised level, `R0` otherwise. An operation that writes it directly
    // saves the move that would otherwise carry the result out of `R0`, which is
    // the whole reason allocation is worth wiring.
    [[nodiscard]] std::string result_register(const ir::Instruction& instruction) const;
    // Materializes a compare operand in its allocated register when it has one,
    // otherwise in `fallback`; returns the operand a CMP can name directly.
    [[nodiscard]] machine::Operand compare_operand(std::string& out,
                                                   const ir::Function& function,
                                                   const FrameLayout& layout,
                                                   const ir::Value* value,
                                                   int fallback) const;

    // Adds an L record for `label`, registering its file in the source table on
    // first use. The function entry and every statement use the same path.
    void add_debug_line(const std::string& label, const ir::DebugLocation& location) const;

    const ir::Module& module_;
    const target::TargetProfile& profile_;
    OptimizationLevel level_ = OptimizationLevel::O0;
    mutable std::uint32_t next_debug_source_ = 0;
    mutable std::unordered_map<std::string, std::uint32_t> debug_sources_;
    mutable std::unordered_set<std::string> debug_types_;
    mutable std::string debug_info_;
    mutable std::string emit_error_;
};

}  // namespace krc::backend
