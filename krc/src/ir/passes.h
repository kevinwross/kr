#pragma once

#include <cstddef>
#include <functional>

#include "ir/ir.h"

namespace krc::ir {

// `-O1` passes over typed SSA. plan.md §8.8 lists the set; this file holds the
// ones that exist, and `docs/optimize.md` §7 records the order they land in.
//
// Every pass here preserves the invariants the verifier checks, so the driver
// verifies the module after the pipeline rather than after each pass, and each
// pass reports what it changed so a measurement can attribute the delta.
struct PassChange {
    std::size_t instructions_removed = 0;
    std::size_t instructions_folded = 0;
    // Control-flow edges replaced by a block of their own.
    std::size_t edges_split = 0;
    // Call sites replaced by a cloned single-block function body.
    std::size_t functions_inlined = 0;

    [[nodiscard]] bool changed() const {
        return instructions_removed != 0 || instructions_folded != 0 ||
               edges_split != 0 || functions_inlined != 0;
    }
};

// A source variable is the alloca IRGen named `<variable>.addr`; the backend
// writes a `V` record for it, so the address must survive promotion. A shadowed
// declaration's numeric suffix (`x.addr.4`) is recorded just the same. Shared
// by the load/store passes and mem2reg so both answer the question identically.
[[nodiscard]] bool is_recorded_variable(const Instruction& alloca);

// Folds a pure integer operation whose operands are all constants into a constant
// of the operation's own type, then rewrites every use. A bitcast between two
// same-width integer types folds to the same constant in the result type: it
// reinterprets one word, and an integer constant's word is its value. Only 32-
// and 64-bit results are folded: on a narrower type the backend keeps the value
// in a whole word and truncates at the store, so a folded constant would carry a
// different bit pattern than the sequence it replaces.
//
// Nothing that can trap is folded — no division, no remainder — and a shift is
// folded only when its count is inside the type's width, because the backend
// takes the count modulo the word size instead.
[[nodiscard]] PassChange constant_folding(Module& module);

// The machine facts the size inliner needs to price the frame a cloned body
// reserves in its caller. A target whose frame access uses a direct displacement
// (KR216, KR232) reaches a slot through one instruction only while the slot's
// offset fits that displacement; adding a cloned body's slots can push an access
// past it and pay a scratch-register address sequence. A target whose frame
// addressing does not widen (KR32, KR16) leaves the model empty, and the budget
// stays the instruction-only one described above.
//
// The IR does not know a target's frame layout, so the backend fills this in:
// `slot_bytes` reports an upper bound on the frame bytes a value-producing
// instruction reserves when it is cloned into a caller, and `frame_bytes`
// reports the frame the backend will allocate for a function as it stands. The
// two together let the inliner refuse every inline that could widen an encoding.
struct SizeInlineFrameModel {
    // Upper bound on the frame bytes one cloned value reserves, including the
    // target's slot granularity and any alignment padding. Empty disables frame
    // pricing.
    std::function<std::size_t(const Instruction&)> slot_bytes;

    // The largest frame offset the target's direct access encoding can name,
    // inclusive. A caller whose frame stays at or below it after the inline
    // cannot have an access widened by the body the inline adds.
    std::size_t direct_frame_limit = 0;

    // The frame size the target's backend allocates for `function`, in bytes.
    std::function<std::size_t(const Function&)> frame_bytes;

    // Lower bound on the prologue/epilogue instructions the inline removes. The
    // instruction budget counts them as the frame saving. KR32 and KR16 emit six
    // (frame push, frame setup and their teardown, plus return and its stack
    // adjustment); KR216 and KR232 fold the frame into ENTER/LEAVE and emit three.
    std::size_t frame_instructions = 6;

    [[nodiscard]] bool prices_frames() const {
        return direct_frame_limit != 0 && slot_bytes && frame_bytes;
    }
};

// How `inline_small_functions` decides that inlining is worth doing. The two
// levels have contradictory goals, so they use different budgets rather than one
// knob: `-O2` optimises for the call site it removes, `-Os` for the bytes it
// moves.
enum class InlinePolicy {
    // `-O2`: a single-call-site leaf is always worth inlining because the call,
    // the callee's prologue/epilogue and its metadata all disappear while the
    // body only relocates. A body cloned at a second call site is not considered,
    // so the policy cannot duplicate a body.
    Speed,
    // `-Os`: the same single-call-site rule, plus a strict no-growth budget for a
    // body used at several call sites. The budget compares the instructions the
    // extra copies add against the instructions the calls and the removed
    // prologue/epilogue save, charging every IR instruction the largest expansion
    // the backends produce for it. A body that does not fit is not inlined. The
    // size policy also accepts a larger single-call-site body (64 IR instructions
    // instead of 12), because that inline cannot grow the text.
    //
    // When a `SizeInlineFrameModel` is supplied the budget also prices the frame
    // the cloned body reserves in each caller. A target whose frame addressing
    // widens past a direct displacement will not inline a body that could push a
    // caller access past it: the inline is refused unless every caller's frame
    // stays inside the direct range. A single call site whose body `-O2` would
    // also inline keeps that decision, because refusing it could make `-Os`
    // larger than `-O2` where the `-O2` inline was the smaller form.
    Size,
};

// Inlines a leaf function with one basic block. The callee must take and return
// scalar values and contain no alloca, call, phi, invoke, landing pad, or variadic
// convention. The body is cloned at the call site, parameters are replaced by
// arguments, and the call result is replaced by the cloned return value.
//
// `InlinePolicy::Speed` (the default) inlines only a function with one call site
// in the module. `InlinePolicy::Size` inlines every call site of a callee that
// fits its no-growth budget; see the enum. `frame_model` supplies the target's
// frame facts for the size policy's frame-aware half, and an empty model prices
// instructions only.
[[nodiscard]] PassChange inline_small_functions(
    Module& module, InlinePolicy policy = InlinePolicy::Speed,
    const SizeInlineFrameModel& frame_model = {});

// E2: local common-subexpression elimination, which is copy propagation over the
// values an expression produces. Two instructions in the **same block** that
// compute the same pure expression on the same operands produce the same value,
// so the second is replaced by the first everywhere and removed.
//
// What it refuses, and why:
//  * anything with a memory effect — `load`, `store`, `alloca`, `call`,
//    `invoke`, atomics. Two loads from one address are not one value: a store
//    may sit between them, and this pass makes no aliasing assumption at all;
//  * `volatile` operations, which §8.4 keeps in order and count;
//  * operations that can trap — division and remainder — because two of them
//    are only interchangeable while neither has trapped;
//  * anything across a block boundary: it is *local* CSE, so dominance is the
//    block's own order and no CFG reasoning is needed.
//
// The debug location of the surviving instruction is the earlier one's, so
// merging cannot move a reported line forward.
[[nodiscard]] PassChange copy_propagation(Module& module);

// How far the redundant-load pass may move a value. A backend that keeps a
// value in a register only while every use shares its defining block and no call
// sits between pays a slot when the value gains a use elsewhere: the forward then
// trades one load for a store and a load. `All` forwards wherever the dataflow
// permits, which is what a frame-per-value backend wants -- the forwarded value
// already has a slot, so the forward is a pure removal.
enum class LoadForwardingPolicy {
    All,
    // Forward only a value that is free to read where the load stands: a
    // constant, parameter or global, or an instruction defined earlier in the
    // load's own block with no call between and not itself a call result. A
    // register-allocating target passes this; the driver picks it from the
    // target, and it keeps a forward from spilling a register-resident value.
    RegisterLocalValues,
};

// Eliminates the loads a non-escaping alloca does not need. The alloca and its
// stores stay in place, so a recorded `<variable>.addr` keeps the debugger's
// location; only loads disappear. A load goes when either
//
//  (a) exactly one store reaches it and the slot is definitely initialized on
//      every path into it. The reaching stores are a may analysis over the CFG
//      and initialization a must analysis; together they mean the store executes
//      on every path before the load, and the stored value dominates the store,
//      so the replacement dominates the load, a loop's back edge included; or
//  (b) an earlier load of the same slot in the same block reaches it with no
//      store between, so the later load is the earlier load's result. Both loads
//      read one object the address cannot escape to, so the two reads agree, and
//      the earlier load dominates the later one. This is what removes a loop
//      body's second and third reads of a recorded local while the frame slot,
//      and the store that maintains it, stay for the debugger; or
//  (c) no instruction uses its result, terminators and phi incoming values
//      included, so the read is unobservable.
//
// It refuses, and why:
//  * an alloca whose address escapes — a `getelementptr` of it, a store of the
//    pointer, an argument, a return, or any use other than a load or store
//    through it. Only then are the load and store instructions the complete set
//    of writers and readers, with no aliasing assumption (§8.4);
//  * a slot any `volatile` access names, which §8.4 keeps in order and count;
//  * forwarding a value into a slot wider than a scalar (an aggregate), whose
//    load the pass leaves alone but whose dead loads it still removes;
//  * a forward `LoadForwardingPolicy::RegisterLocalValues` would spill: the
//    value is not readable from a register where the load stands.
//
// Removing a dead load can leave an unrecorded temporary with no loads at all,
// which is what `eliminate_dead_alloca_stores`, running next, then deletes along
// with its stores. The pass repeats on a function until a round removes nothing.
[[nodiscard]] PassChange eliminate_redundant_loads(
    Module& module,
    LoadForwardingPolicy policy = LoadForwardingPolicy::All);

// Removes stores to a non-escaping temporary alloca that no longer has any
// loads, then removes the alloca. An alloca named `<variable>.addr` is kept: its
// store is the debugger's value even when the program never reads it.
[[nodiscard]] PassChange eliminate_dead_alloca_stores(Module& module);

// E4: single-block alloca promotion. An `alloca` whose address is named by no
// `V` record and whose only uses are a load or a store in its own block is not
// an object the program can observe — it is a temporary the emitter introduced —
// so its loads become plain uses of the last value stored and the round trips
// disappear. This is what turns `store; load; store; load` into SSA uses, and it
// is the change that lets E2 and E3 start to fire.
//
// What it refuses, and why:
//  * an alloca named `<variable>.addr`, which is a source variable with a `V`
//    record: promoting it would leave the debugger pointing at a dead slot;
//  * an address that escapes — a `getelementptr` of it, a store of the pointer,
//    an argument, a return. Only `load` and `store` uses are accepted, and only
//    in the alloca's own block;
//  * a load before any store, because the memory then holds nothing this pass
//    can name;
//  * a `volatile` load or store, which §8.4 keeps in order and count.
[[nodiscard]] PassChange alloca_promotion(Module& module,
                                          bool promote_recorded = false);

// E5: empty-block elimination. A block whose only instruction is an unconditional
// branch is a jump to a jump: every predecessor can branch to its destination
// directly and the block disappears. IRGen leaves one behind after most `if`
// statements (`if.end`) and one for an empty arm (`if.else`), so this removes a
// branch per block.
//
// What it refuses, and why:
//  * the entry block, which has no predecessor to redirect;
//  * a block holding anything but that branch — a landing pad, a `resume` or an
//    `invoke` is never a jump to a jump;
//  * an edge whose source terminator is an `invoke`, whose successor pair is the
//    normal and the unwind path: redirecting either would move an exception edge;
//  * a block a `phi` names as its predecessor, so a later promotion cannot have
//    its incoming edge renamed out from under it.
[[nodiscard]] PassChange empty_block_elimination(Module& module);

// E6 (src/ir/mem2reg.cpp): promote an alloca whose loads and stores span blocks,
// inserting a phi at every join the slot is live into. Refuses a recorded
// <variable>.addr, an escaping address, a volatile access, and a load that no
// store reaches on some path -- all decided before anything is rewritten.
[[nodiscard]] PassChange promote_cross_block_allocas(Module& module);

// Splits every edge whose source has more than one successor and whose destination
// has more than one predecessor, so a phi has a block of its own to write on.
[[nodiscard]] PassChange split_critical_edges(Module& module);

// E3: remove a pure instruction whose result nothing uses, and repeat, because
// removing one may orphan the operands that fed it. The whitelist is the safety
// argument: a candidate computes a value and has no other effect.
//
// What it refuses, and why:
//  * anything with a memory effect — `load`, `store`, `alloca`, `call`, `invoke`
//    — and anything `volatile`, which §8.4 keeps in order and count;
//  * division and remainder, which trap: an unused one still has to execute, and
//    an unused trap is observable;
//  * terminators, which have no result to be unused.
[[nodiscard]] PassChange dead_code_elimination(Module& module);

// Lowering, not optimisation (D-049): a `bitcast` whose operand already has the
// target type computes nothing. Types are canonicalised (ADR 0050), so this is a
// pointer comparison and it removes the cast instead of reintroducing one. Runs at
// -O0 as well as -O1, because it is selection quality rather than a level.
[[nodiscard]] PassChange fold_identity_casts(Module& module);

}  // namespace krc::ir
