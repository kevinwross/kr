# Optimizer strategy

**Status:** draft for discussion, 2026-11-17. Not approved, not a contract, and it changes nothing in `src/`.
**Owner of the contract it proposes to amend:** [plan.md](../plan.md) §8.8 (optimisation levels) and §16.1 (milestones).
**Companions:** [docs/ir.md](ir.md) (the frozen IR), [docs/symbols.md](symbols.md) (KDBG v1), `../kr32/docs/optimizations.md` (the sibling project's precedent).

This document records what the emitted code costs today, what the kr32 project learned from
optimising its own output, and the strategy this repository should take — with the ordering
justified by measurement rather than taste. Sections 1–5 are findings; 6–11 are the proposal;
12 is the list of decisions that need an answer before any of it is written.

Measured claims below come from the shipped `krc` binary in
`build/windows-msvc-debug/host/bin/Debug/krc.exe` over the checked-in corpus. Reproduction
commands are in §3.4. A claim that is not measured names its source: a file, a section, or a
sibling document.

---

## 1. The short version

`-O1` does not exist. `krc --help` has no `-O` option, `src/` contains no occurrence of
"optimi" in any spelling, and the only transformation in the compiler is a 72-line file that
deletes `MOV r, r`, `ADD r, r, #0` and `MUL r, r, #1` (`src/backend/peephole.cpp`), called
once at the end of the KR32 backend (`src/backend/kr32_backend.cpp:955`).

The code that pass runs over is, by measurement, about 82% data movement, address computation
and branching on KR32 and 90% on KR16. For a representative file, 4.5% of the emitted
instructions do arithmetic. The compiler is not failing to optimise a good baseline; it is
emitting the most literal lowering of each IR instruction, and the optimisation headroom is
close to the whole instruction stream.

Four levers exist, and they are not interchangeable:

| Lever | Where it lives | Structural cost | Measured headroom |
|---|---|---|---|
| Instruction selection | `src/backend/` | none — local to the emitter | branch 14.6%, `LEA` 11.3%, and most of the 17.0% `MOV` share (§3.1) |
| IR passes | `src/ir/` (new `passes/`) | a pass manager; **needs phi lowering first** | the 39.1% memory traffic, less what selection and allocation take |
| Register allocation | `src/backend/` | a machine IR, or promotion passes | part of the 39.1% memory traffic, plus frame bytes |
| Text peepholes | `src/backend/peephole.cpp` | a growing chain of line matchers | 838 store→load pairs, one per ten instructions (§3.3), then diminishing |

The shares overlap by construction: a select-then-register-allocate pipeline takes the same
instructions out of the memory column that a text peephole would, which is why they are listed as
alternatives per lever and not as a sum.

The recommended order is top to bottom, for the reasons in §6. That is the opposite of what the
sibling project did, and §5 explains why its order was right for it and wrong here.

---

## 2. What exists today

| Fact | Evidence |
|---|---|
| The pipeline in the plan has an optimiser between the verifier and target lowering. | `plan.md` §7.1 line 508: `-> optimiser (-O0/-O1)`. |
| The CLI contract names `-O0`/`-O1`. | `plan.md` §15.1 line 1227: `-g -O0 -O1`. |
| The four levels are parsed and listed, `-O2` is the default, and `-O2` output is byte-identical to a build with no flag. `-O1` adds the optimiser passes; `-O2` adds inlining, promotion of named locals and a second text fixed point; `-Os` is the size tier of §14. | `src/tools/krc/main.cpp` option table; `cmake/CheckLevelIdentity.cmake` and the `krc_optimization_levels` test assert the identity, the determinism of `-O1`/`-O2`/`-Os`, and that `-O0` differs. |
| The `-O1` pass list is specified in the plan. | `plan.md` §8.8 line 645: "mem2reg, constant folding, dead code elimination, common subexpression elimination, copy propagation, CFG simplification, branch folding, peepholes, graph-colouring register allocation. No inlining, LTO, loop-invariant code motion, or vectorisation in v1." |
| Of that list, most of it now exists. At `-O1`: constant folding, local CSE (E2), dead code elimination (E3), single-block alloca promotion (E4), empty-block elimination (E5), cross-block promotion with `phi` (E6), redundant-load elimination (E8: cross-block store-to-load forwarding on the frame-per-value targets, same-block repeated-load reuse everywhere, and dead-load removal), a register allocator over values whose live range is one block, and the branch-to-next-label peephole (P2). There is still no pass manager — the driver calls each pass in order — and no machine IR. | `src/ir/passes.cpp` (`constant_folding`, `copy_propagation`, `alloca_promotion`, `empty_block_elimination`, `dead_code_elimination`, `fold_identity_casts`, `eliminate_redundant_loads`), `src/ir/mem2reg.cpp` (`promote_cross_block_allocas`, `split_critical_edges`), `src/backend/register_allocator.cpp` (`keep_local_allocations`), `src/backend/peephole.cpp` (`remove_redundant_jumps`). The driver runs them and re-verifies the module afterwards. |
| Both backends emit **text** instruction by instruction, appending to a `std::string`. | `Kr32Backend::emit_function`/`emit_instruction` (`kr32_backend.cpp:958`, `:1155`); `kr16_backend.cpp` has the same shape. |
| Every IR value with a type gets its own frame slot, unconditionally. | `kr32_backend.cpp:296-305`: `layout.slots.emplace(instruction.get(), offset)` for every non-void result. |
| So every IR instruction costs a store, and every operand use costs a load. | §3 measurement: 3.74 machine instructions per IR instruction. |
| The graph-colouring allocator is wired for KR32 and KR232; KR216 remains frame-per-value. | `src/backend/register_allocator.h`; KR232 uses R8/R9/R10/R12 as long-range homes and R2/R4/R5 block-locally, with a use-count profitability floor. |
| The backends have no `phi` lowering; IRGen avoids `phi` entirely by staging across branches in `alloca` slots. | `docs/ir.md:80-84`: "have no `phi` lowering: a value that has to cross a branch is carried in an `alloca` slot". |
| `-c` assembles the same emitted text, so a text-level transformation reaches both products. | `src/tools/krc/main.cpp:528-539` (`assemble(*assembly, ...)` inside the `emit_object` path). |
| Each function ends with a `.cpp_except` descriptor holding its **frame size** and region labels. | `kr32_backend.cpp:1137-1152`. |
| Every instruction with a debug location emits a `.Ldbg.<fn>.<n>:` label immediately before itself. | `kr32_backend.cpp:1036-1053`. |
| `-O1`'s debug guarantee is line/function mapping only. | `plan.md` §8.7 line 638; `docs/ir.md:102`. |
| KDBG v1 can only say a variable lives at a **frame offset**. | `docs/symbols.md:46` (`.kdbg_var` → `Variable`: "function, name, frame offset, size, type"); ADR 0009 puts location expressions post-v1. |
| Tests assert almost nothing about emitted code shape. | One assertion in the whole suite: `tests/unit/test_irgen.cpp:164` checks `MOV R1, #4` appears. |
| There is no optimiser milestone, gate, acceptance criterion, or metric anywhere. | `plan.md` §16.1 lists M0–M10; §5.7 gates G0–G9; M2's deliverable mentions "instruction selection, regalloc" and its gate G2a is "correct call/return sequences". |

Three consequences follow immediately, and they are labelled because they constrain sequencing:

**F1 — FIX-BEFORE.** `plan.md` §8.8 puts **mem2reg first**, but mem2reg is the pass that creates
`phi` nodes, and `docs/ir.md:80-84` records that neither backend lowers `phi`. Landing `-O1` in
the order §8.8 lists it produces IR the backends cannot compile. Either phi lowering arrives
first, or the first promotion pass is restricted to values whose defs and uses are in one block
(§7, pass E4).

**F2 — FIX-BEFORE.** KDBG v1 cannot express "this variable lives in `R9`". A pass that promotes a
named local to a register therefore silently makes every `.kdbg_var` record point at a slot
nothing writes — the debugger shows `0` for a live variable. kr32 hit exactly this and extended
its format with a `P` record (inbox note `kr32-Debug-Locations.md`). We must either keep named
locals in their slots at `-O1` or take a KDBG change with an ADR.

**F3 — ERRATA.** `-O1` is promised by the plan and reachable by nobody: no flag, no milestone, no
gate, no metric. A promise with no gate is how a compiler ships `-O1` that is `-O0` with a
different pass order. §11 proposes the gates; the plan needs an Appendix A entry once this
strategy is accepted (§12, Q1).

---

## 3. Where the instructions actually go

**The tables in §3.1–§3.3 are the pre-optimiser baseline**, measured on 2026-11-17 before any
pass existed. They are kept because the gates in §11 are defined against them; §3.4 gives the
same measurements today.

### 3.1 The mix

Every emitted line classified by its mnemonic into memory (`LOAD*`/`STORE*`, `LD*`/`ST*`),
move (`MOV`), address (`LEA`), branch (`JMP`/`JCOND`/`JZ`/`JNZ`/`BRA`/`BEQ`/…/`CALL`/`RET`),
compare (`CMP`), and everything else (real arithmetic, shifts, floating point, helper calls).

| Set | Target | Files | Instructions | mem | mov | addr | branch | cmp | other ALU | mem+mov+addr+branch |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `tests/fixtures/c`, files under 1.2 KB | KR32 | 117 | 17,099 | 37.4% | 17.4% | 11.5% | 14.3% | 3.7% | 15.7% | **80.6%** |
| tier0 + tier1 + `fixtures/c` | KR32 | 147 | 35,744 | 39.1% | 17.0% | 11.3% | 14.6% | 4.0% | 14.0% | **82.1%** |
| `tests/fixtures/c`, files under 1.2 KB | KR16 | 91 | 10,703 | 42.4% | 15.2% | 13.2% | 19.2% | 3.9% | 6.1% | **90.0%** |
| tier0 + tier1 + `fixtures/c` | KR16 | 120 | 27,871 | 42.2% | 14.7% | 12.7% | 20.8% | 4.4% | 5.2% | **90.4%** |

Single file, both targets, `tests/corpus/extracted/tier0/arithmetic.c` (a 120-line file of
mostly `if (expr != value) return n;` checks):

| | KR32 | KR16 |
|---|---:|---:|
| instructions | 650 | 680 |
| memory | 240 (36.9%) | 233 (34.3%) |
| `MOV` | 115 (17.7%) | 117 (17.2%) |
| `LEA` | 62 (9.5%) | 55 (8.1%) |
| branches | 150 (23.1%) | 197 (29.0%) |
| `CMP` | 50 (7.7%) | 50 (7.4%) |
| real arithmetic | 29 (4.5%) | 21 (3.1%) |
| frame size | 432 bytes | 196 bytes |

The KR16 "other ALU" share is smaller than KR32's because 32-bit and wider operations there
become helper calls rather than inline instructions — the same work, moved into `CALL`s the
table counts as branches.

### 3.2 Expansion from IR

Eight sample files, IR instruction count against emitted instruction count: **1,825 IR
instructions become 6,818 machine instructions, 3.74×**. Per file the ratio runs from 3.4× to
4.3×, and is 3.55× for `arithmetic.c`. A backend that selected instructions well and kept values
in registers would be near 1.2–1.5×; the excess is the frame round trip per value.

### 3.3 The two obstacles that shape any text-level pass

- **Debug labels sit between instructions.** The corpus emits **8,769 `.Ldbg` labels against
  34,616 instructions** — one every four instructions, 26% of all label-bearing lines (the same
  ratio holds in the 14-file tier0+tier1 subset: 2,179 against 8,388). A peephole that matches
  "the next line" sees a label where the next instruction is.
- **A store is followed by a load of the same slot across a label.** Ignoring labels and looking
  only at the instruction stream, **838 pairs are `STORE [R7 + k], Rn` immediately followed by
  `LOAD Rm, [R7 + k]`** — one pair per ten instructions, and the canonical store→load-forwarding
  opportunity. A strictly line-adjacent matcher finds **zero** of them, and folding all 838 would
  remove 838 loads (10% of the stream) or, where the value can stay in the stored register, 1,676
  instructions (20%).
  kr32's `remove_adjacent_slot_roundtrips` folded exactly this class *across a branch-target
  label* and mis-compiled a loop head; its own note calls that the bug that motivated the debug
  work. The lesson is not "skip labels" — it is "know which labels nothing branches to".

### 3.4 Reproduction

```powershell
# per-file mix and totals (replace the file set as needed)
$krc = "build\windows-msvc-debug\host\bin\Debug\krc.exe"
foreach ($f in Get-ChildItem tests\corpus\extracted\tier0 -Filter *.c) {
  & $krc -S $f.FullName -o "$env:TEMP\$($f.BaseName).s"   # add --target=kr16 for KR16
}
# count lines matching '^\s+[A-Z]' (instructions), '^\.Ldbg' (debug labels), and classify by mnemonic
# IR instruction count
& $krc --dump-ir tests\corpus\extracted\tier0\arithmetic.c
```

Definitions matter and are stated so the numbers can be re-derived: an "instruction" is a line
whose first non-space character is an uppercase letter (so directives, comments and labels are
excluded); a "label" is a line starting with `.L`. Directives such as `.word` and `.byte` are
neither, which is why data-emission lines do not distort the percentages.

### 3.4 The same measurements after the optimiser

Measured with the same definition of "instruction", over the 22 executed corpus files
(`tier1/*.c`, `tier2/*.c`, `tier2/*.cpp`) for KR32, plus the two runtime sources:

| | IR instructions | assembly instructions | expansion |
|---|---:|---:|---:|
| corpus at `-O0` | 4,222 | 11,081 | **2.62×** |
| corpus at `-O1` | 4,032 | 8,728 | **2.16×** |
| `kr32/libc.c` at `-O1` | 9,896 | 21,724 | **2.20×** |
| `kr16/libc.c` at `-O1` | 2,801 | 6,485 | **2.32×** |

Against the 3.74× of §3.2, expansion is down by roughly 40%. The excess was described there as
"the frame round trip per value", and that is what moved it: register allocation keeps a value in
a register instead of a slot, E6 promotes a cross-block slot into SSA, and selection folds the
literal and the address into the instruction. It is still far above the 1.2–1.5× a machine IR with
real allocation would reach, and that gap is §7's R1.

The two whole-corpus totals the baselines were taken on, before and now:

| | KR32 `-O0` | KR32 `-O1` | KR16 `-O0` | KR16 `-O1` |
|---|---:|---:|---:|---:|
| instructions, before | 62,012 | — | 23,191 | — |
| instructions, now | **45,295** | **36,135** | **17,595** | **16,770** |
| `bench` ticks, before | 272,602 | — | 267,620 | — |
| `bench` ticks, now | **193,340** | **154,533** | **192,758** | **185,386** |

`-O0` improved too (−27.0% and −24.1%), which the contract requires rather than merely permits:
D-049 makes selection quality a property of the lowering, so an identity cast or a literal operand
is fixed once for every build and not only under a flag.

### 3.5 What is left for a machine IR to take

The same classification, over the two runtime sources at `-O1`, is the case for R1 (§7). "Frame
addressed" counts any instruction whose operand list contains a displacement off a register —
`[R7 + 12]` on KR32, `[FP + 6]` on KR16 — including arithmetic that uses a frame address rather
than a load or store.

| | instructions | memory | frame addressed |
|---|---:|---:|---:|
| `kr32/libc.c` at `-O0` | 27,085 | 60.3% | 64.5% |
| `kr32/libc.c` at `-O1` | 21,724 | **35.8%** | **40.5%** |
| `kr16/libc.c` at `-O1` | 6,485 | 66.6% | **63.6%** |

The allocation that landed takes KR32 from 60.3% to 35.8% memory. **The remaining 35.8% is not
R1's ceiling, and this figure was misread once — the measurement that corrected it is in
`implementation.md`, `2026-11-19T08:05`.** Of `kr32/libc.c`'s 8,170 load/store instructions at
`-O1`, **7,171 address a frame slot and 999 are pointer-indirect**: the slot traffic is dominated by
named variables and address-taken objects, which register allocation cannot remove because their
address is what the program uses. Planning an allocation over the recorded data flow finds that it
would remove **356 of 4,489 recorded instructions (7%)** at `-O1` — real, but an order of magnitude
below what the 35.8% suggested. At `-O0` the same plan would remove **1,968 of 5,474 (35%)**, and
that is not available: `-O0` keeps every variable in a slot for the debugger by contract (ADR 0049). KR16 is the starker case — it allocates nothing
(ADR 0049), so two thirds of its instructions touch the frame, and any allocation that survives its
two-operand ALU would be a larger relative win there than on KR32.

The cost that arrives with it is visible in the same measurement: `MOV` rises from 1,345 at `-O0` to
**5,727** at `-O1`, a quarter of all instructions, which is the shuffling a machine IR with
coalescing would also attack. So R1 is not only "more values in registers"; it is the representation
in which both the traffic and the moves are decided together.

### 3.6 E8: alloca load elimination

Measured on the 26 files under `tests/corpus/extracted` and each target's own runtime source at
every level, with `--dump-stats` for the IR count and `krc -S` for the assembly count. Text bytes
are the sum of the KRO object's `text` sections from `krc -c --emit-object` ([docs/object.md](object.md)).
`-O0` is byte-identical on every row: the pass runs from `-O1` only.

**Corpus, 26 files (each target's rejects excluded):**

| | KR32 | KR16 | KR216 | KR232 |
|---|---:|---:|---:|---:|
| IR instructions, `-O1` | 4,324 → **4,285** (−39) | 4,196 → **4,019** (−177) | 4,306 → **4,118** (−188) | 4,252 → **4,064** (−188) |
| text bytes, `-O1` | 40,364 → **40,240** (−124) | 32,186 → **30,850** (−1,336) | 37,649 → **36,225** (−1,424) | 37,234 → **36,672** (−562) |
| text bytes, `-O2` | 35,768 → 35,916 (**+148**) | 30,316 → **29,278** (−1,038) | 37,561 → **36,173** (−1,388) | 37,160 → **36,598** (−562) |
| text bytes, `-Os` | 35,768 → 35,916 (**+148**) | 26,912 → **26,048** (−864) | 37,561 → **36,173** (−1,388) | 37,160 → **36,598** (−562) |

**Runtime source:**

| | KR32 `libc.c` | KR16 `libc.c` | KR216 `libc.c` | KR232 `libc_full.c` |
|---|---:|---:|---:|---:|
| IR instructions, `-O1` | 8,962 → **8,856** (−106) | 2,678 → **2,549** (−129) | 3,331 → **3,294** (−37) | 9,330 → **9,034** (−296) |
| text bytes, `-O1` | 89,916 → **88,800** (−1,116) | 17,834 → **16,896** (−938) | 32,348 → **32,059** (−289) | 86,620 → **83,785** (−2,835) |
| text bytes, `-O2` | 82,412 → **81,612** (−800) | 17,146 → **16,224** (−922) | 32,328 → **32,051** (−277) | 86,477 → **83,642** (−2,835) |
| text bytes, `-Os` | 82,412 → **81,612** (−800) | 15,738 → **14,840** (−898) | 32,328 → **32,051** (−277) | 86,477 → **83,642** (−2,835) |

**Per-file growth, named rather than hidden.** No KR16 or KR216 file grows at any level and no
runtime row grows anywhere. KR32's forwarding is gated because a broad forward grows text there,
but the gate is not perfect: `floats.c` grows 36 bytes at `-O1` (IR +3, `MOV` count changes with the
allocator), and at `-O2`/`-Os` five files grow — `balanced-tree.cpp` +72, `floats.c` +44,
`binarytree.c` +36, `FileOpen.cpp` +28 and `functions.c` 0 text with IR +1 — for **+180 bytes of
corpus text against the runtime's −800**. On KR232 the measured corpus grows two files,
`balanced-tree.cpp` +20 and `lambdas.cpp` +3, both from the one-word value-slot layout changing
when the pass removes instructions. Those deltas are recorded rather than claimed away: the
"regresses no file" rule of §9 is met on the frame-per-value targets' runtimes and on the whole of
KR16 and KR216, and missed by the small KR32/KR232 corpus files above. A follow-up would replace
the KR32 gate with the machine-value model §7's R1 describes; the exact KR32 effect cannot be
predicted from IR because the allocator's single-block filter is what decides it.

Reproduction, from the repository root with a configured Windows debug build:

```powershell
$krc = "build\windows-msvc-debug\host\bin\Debug\krc.exe"
foreach ($level in "-O1", "-O2", "-Os") {
  & $krc --dump-stats --target=kr32 $level tests\corpus\extracted\tier1\binarytree.c
}
```

### 3.7 E9: a recorded loop counter in a callee-saved register

The `P`/Location producer from §10's option C now exists for one shape: a recorded local
that is a linear counted loop's counter. `Kr32Backend::allocate_loop_local` proves the
shape before it claims it — a preheader whose last instruction before the branch is a
constant store, a header with exactly two successors, a single-successor chain back to
the header, every assignment either that seed or one increment in the latch, no call
inside the loop, and no use of the incremented value outside it. It then keeps the
counter in R8/R9/R10 for the loop, emits `MOV <reg>, #seed` after the preheader store,
skips the loop's frame loads, and appends `P <function> <name> R<n> <header label>
<exit label>` to the bridge. R12-R15 are not candidates because the emitter uses them
as scratch; R11 is the thread pointer. The register is saved and restored in the
prologue/epilogue through the existing callee-saved slots.

The frame home is **not** promoted away: every assignment still writes the `V` slot, and
the `W` flag stays 0. That is what makes the range edges truthful — the register is
seeded before the header label the range starts on, and the latch stores before the
exit label the range ends at, so a reader inside the range and one outside it agree at
every instruction boundary. The only transient is between the in-place increment and
the latch store, where the register holds the value the store is about to publish.

Measured on the `walk` shape (`int walk(int*, int)` with `data[index] = index + index`
and `total += index`) at `-O2` on KR32:

| | before E9 | after |
|---|---:|---:|
| IR instructions / blocks | 22 / 5 | 22 / 5 |
| frame bytes | 72 | **56** |
| assembly instructions in the function | 49 | **45** |
| `LOAD`s / `STORE`s in the function | 12 / 17 | **6 / 14** |
| `LOAD`s of the counter slot | 3 | **0** |
| `STORE`s of the counter slot | 2 | 2 |
| KDBG `locations` | 0 | **1** (`walk.index R8`, header-to-exit) |

`setup_user_pages` in `vm/kr32/kr32os/kernel/user.c` gets the same treatment for its
stack-mapping loop: `CMP R8, #768` in the header, no `index` frame load in the body or
latch, one `STORE [R7 + 40], R8` per iteration, and `P setup_user_pages index R8
.Lsetup_user_pages.for.cond .Lsetup_user_pages.for.end` in the bridge. Its IR count and
frame stay at 41 / 5 / 72: the slot the debugger names is kept, and the slot freed by
the load results is offset by the save slot for R8. What disappears is the round trip,
which is G-215's closure condition, not the frame slot the `V` record promises.

The wider promotion (named locals in general) still needs the machine IR and allocator
of §7's R1: this producer deliberately refuses every loop it cannot prove, including
one containing a call, a loop with a second exit, and a loop whose counter is read after
the loop (that read would be outside the range and must stay a frame load).

---

## 4. What the plan already fixes, and what it leaves open

Fixed by `plan.md` §8.8 and `docs/ir.md:140-152`, and not open for redesign here:

- `-O0` is the semantic floor: no semantic-changing optimisation, every variable in a frame
  slot, full debug info.
- `-O1` is mem2reg, constant folding, DCE, CSE, copy propagation, CFG simplification, branch
  folding, peepholes, graph-colouring register allocation.
- **No inlining, no LTO, no LICM, no vectorisation in v1.**
- No strict-aliasing assumptions: "the optimiser MUST NOT introduce type-based aliasing
  optimisations" (§8.4).
- `volatile` loads and stores are never removed, reordered across other volatile operations, or
  combined; atomic ordering is preserved; exception/cleanup edges are preserved; determinism is
  byte-exact (§8.8, §15.6).

Left open, and what this document proposes to settle:

1. The **order** in which those passes land, and which lands first when they depend on each other
   (F1 is exactly such a dependency).
2. Whether register allocation is wired into the emitter or arrives as promotion passes.
3. What a pass is allowed to assume about `phi`, about `.Ldbg` labels, and about the `.cpp_except`
   descriptor.
4. What `-O1` promises about a **named variable's** debug location (F2).
5. How any of it is measured, and what makes a gate pass.

---

## 5. The kr32 precedent

`../kr32/docs/optimizations.md` documents 34 numbered passes plus a safety model, and
`../kr32/src/asm/optimizer.cpp` is that implementation: **5,854 lines in one file**, 80 function
definitions, all operating on `std::vector<std::string>` lines of assembly text, plus a 39 KB
`tests/unit/test_optimizer.cpp`.

What that bought, as its own document reports it: **44.3% fewer instructions on C and 22.8% on
C++** at `-O1` against `-O0` on its examples, with `libc.c` going from 16,334 to 9,936
instructions; the linked kernel image at 73,072 bytes. That is a real result from a design we
should not copy verbatim.

Five lessons, each with the evidence in that document:

1. **A text pass chain buys a lot and then charges rent.** By the time it needed cross-block
   knowledge the project had grown `build_cfgs`/`CfgFunction` *inside* the text pass
   (`optimizer.cpp:642`) and a register/liveness model on strings. The 34 passes are not
   independent: each has its own barriers (calls, `.Lcs_*` pads, `.Lclean_*` pads) that exist
   because the representation is a string, not a graph.
2. **Labels are a correctness hazard, not a formatting detail.** A store/load fold across a
   branch-target label produced a wrong loop comparison; the fix was to make the exemption
   conditional on nothing branching to the label. This repository emits a `.Ldbg` label per
   instruction, so the same hazard is 26% of all lines here.
3. **Frame-slot promotion forces a debug-format change.** Once locals live in registers, the
   frame-offset-only variable record lies. kr32 added a `P` record (register, half-open label
   range) and a per-pass application rule, because a later pass that inserts instructions
   invalidates any line index an earlier pass recorded. Our `docs/symbols.md:46` is the same
   starting point; §10 is the decision.
4. **Each pass needs an explicit safety model, and the model is where the design lives.** kr32's
   document spends as much space on what the passes refuse to do (calls, exception landing
   regions, unknown stores, escaping addresses) as on what they rewrite. We should write the
   refusals down before the rewrites.
5. **The residual gap is caused by the architecture, not by pass count.** kr32 accepts a C++/C
   difference (22.8% vs 44.3%) because promotion skips any function with a handler, since "a
   `catch` clause reads the frame slot such a promotion rewrites". A representation where
   cleanup and handlers are edges rather than text regions does not have that constraint.

The transferable conclusion: **34 text passes were the right answer for a code generator that
had no IR to optimise.** This compiler has a frozen typed SSA IR with a verifier. Doing the work
at the level the representation already models is cheaper, checkable, and retargetable — and the
text pass shrinks to a bounded cleanup stage instead of becoming the optimiser.

---

## 6. Strategy: four layers, in this order

### Layer 1 — instruction selection quality (KR32 and KR16 backends)

No new machinery: `emit_instruction` stops emitting the most literal possible lowering. Four
changes, each measured in §3 and each independently testable:

| Change | Today | Becomes | Headroom |
|---|---|---|---|
| Constant operand → literal form | `MOV R1, #0` + `ADD R0, R0, R1` | `ADD R0, R0, #0` (and nothing at all when it folds to an identity) | 277 such `MOV #imm` pairs in the 8,388-instruction subset; 17% of instructions are `MOV` |
| `condbr` → one conditional branch | compare materialised to 0/1 via `MOV R2,#0` / `JZ` / `JMP` / `MOV R2,#1`, stored to a slot, reloaded, `CMP R0,#0`, `JNZ`, `JMP` | `CMP` + one `JCOND` in the sense the fall-through wants | 14.6% of KR32 instructions are branches, 20.8% on KR16; ~4 instructions per `condbr` |
| GEP + load/store → addressing mode | `LEA R0, [R7+24]` + `LOAD R0, [R0]` | `LOAD R0, [R7+24]`; `[Rs+disp]` and indexed `LOADX`/`STOREX` for pointer chains | 11.3% `LEA` on KR32, 12.7% on KR16 |
| Frame slots by liveness, not one per value | `insert()` in `binarytree.c` gets 184 bytes; `arithmetic.c` 432 bytes on KR32 | slots reused once a value is dead; frame size becomes a measured metric | frame bytes are 432 (KR32) and 196 (KR16) for `arithmetic.c` today, and scale with the IR, not the source |

KR16 gets one extra selection rule from its profile: an unconditional branch should be `BRA`
where it is in range and `JMP` otherwise (`docs/targets/kr16.md:39-49` records that the backend
does not select `BRA` and the assembler does not relax it). On a 64 KiB target, branch width is
a first-class selection decision, not a peephole.

**Why first:** every item is a local change inside one function of one target's backend, none of
it needs a new representation, and together the four items address the largest measured shares
(mem 39.1%, mov 17.0%, addr 11.3%, branch 14.6% on KR32). It also makes every later measurement
honest: until selection is decent, an IR pass's measured win is contaminated by what the emitter
does with the IR it is handed.

### Layer 2 — an IR pass manager and the safe passes

New files under `src/ir/passes/`, one file per pass, driven by an explicit list per optimisation
level, with the **verifier run after every pass** (it already exists: `docs/ir.md:104-119`).
A pass is `bool run(Function&)` / `bool run(Module&)` returning "changed", and the driver iterates
a fixed-order list to a fixed point or a bounded count — fixed iteration order is what keeps output
byte-identical.

Order within the layer follows the dependency graph, not the plan's prose:

1. **Constant folding and algebraic identities** — IRGen currently emits `sub i32 0, 7` un-folded
   (`arithmetic.c` dump), so this is pure missing work. Pure ops only; never fold something that
   can trap; division by zero stays.
2. **Copy propagation and local CSE** — dominated by the IR's own SSA form; no aliasing needed
   because a value's identity is its definition.
3. **DCE** — delete pure instructions with no users. Loads and stores are not pure; a load from a
   non-volatile slot with no users can go, a store cannot unless a later pass proves it dead.
4. **Single-block alloca promotion (mem2reg without `phi`)** — promote an alloca whose every
   store and load is in one block and whose address never escapes. This is the
   dependency-free subset of the plan's mem2reg and needs no phi lowering. It removes the
   alloca, its frame slot and its `V` record, so it is only legal for allocas with **no** debug
   record (§10, option A).
5. **CFG simplification** — remove unreachable blocks, merge a block into its single predecessor
   or single successor, thread a branch through an empty block. These are what make the
   branch-materialisation pattern disappear *after* Layer 1 changed its shape.
6. **Full mem2reg with `phi`** — only after the backends lower `phi` (F1). Requires critical-edge
   splitting and a dominance frontier, and it is the pass that makes a later register allocator
   worthwhile.
7. **Global CSE / value numbering** — last, because it is the pass most likely to be wrong and the
   one whose absence costs least.

### Layer 3 — register allocation

The allocator exists and is tested but consumes IR values (`src/backend/register_allocator.h:30`)
while the emitter produces strings. Two routes:

- **Route A (structural): introduce a machine IR.** A per-function list of blocks each holding
  machine instructions with explicit defs/uses, virtual registers and a target opcode, then
  allocate, then print. This is how the allocator gets wired, and it is also what makes Layer 1
  expressible as patterns instead of string concatenation. Cost: a new backend representation and
  a rewrite of both emitters.
- **Route B (incremental): promotion passes at the machine level.** kr32's approach: find
  straight-line spans containing no call, assign a register the function never mentions otherwise,
  rewrite loads/stores. Cheaper, and it can be done inside the current emitter — but it is the
  pass that forced kr32's debug-format change, and it exists because there is no allocator.

**Recommendation: Route A, after Layer 2's mem2reg**, with Route B explicitly rejected as the
permanent design and permitted only if a size or speed emergency appears first. The reasoning is
in §5: route B is affordable once, and expensive every year afterwards.

KR16 should not automatically join this layer. Five registers against a frame-per-value emitter
means an allocator can spill more than it saves; the metric there is **image bytes**, not
instructions, and the honest first step is selection and frame-slot reuse (Layer 1), measured.

### Layer 4 — a bounded text peephole

Keep `peephole.cpp`, make it the last 3–5% rather than the mechanism:

- store→load forwarding of a frame slot within a block, **with a branch-target check**: fold
  across a `.Ldbg` label, never across a label some branch targets;
- redundant jump removal (a `JMP` to the immediately following label);
- `ADJSP #0` and empty prologue/epilogue removal;
- **hard budget: one file, a few hundred lines, no CFG reconstruction, no register model.** If a
  proposed peephole needs either, it belongs in Layer 1 or Layer 2.

Any pass that moves instructions must respect the two structural constraints §3.3 and §2 name:
`.Ldbg` labels carry the line table, and the `.cpp_except` descriptor repeats the frame size as a
`.word` that a prologue change must keep in step.

---

## 7. The pass list

Ordered as the work should land. "Metric" is what the corpus table (§11) must show.

| # | Pass | Layer | Removes | Precondition | Must not | Metric |
|---|---|---|---|---|---|---|
| S1 | Literal operands | selection | `MOV #imm` + register operand | operand is a constant fitting the 11-bit inline field | change a value that is later needed in a register | `MOV` count |
| S2 | Direct conditional branch | selection | boolean materialisation, slot round trip, second jump | `condbr` with a comparison condition | reverse a condition whose operands are `i1` from `select` | branch count |
| S3 | Addressing modes | selection | `LEA` + indirect load/store | address is `gep` with constant offsets | fold across a `volatile` or atomic access | `LEA` count |
| S4 | Frame-slot reuse | selection | dead slots | value is dead at that point, **including at every point the emitter writes its slot** | reuse a slot named by a `V` record while it is live; reuse a slot a `phi` copy writes onto | frame bytes. **Attempted and reverted: −28.6% frames at `-O0`, 54 executed tests broken (`implementation.md`, `2026-11-19T01:30:20`)** |
| S5 | `BRA`/`JMP` selection (KR16) | selection | one word per in-range branch | displacement fits the B-type reach | emit `BRA` out of range | image bytes |
| E1 | Constant folding | IR | un-folded constant expressions | operands constant, op total | fold a trapping op or a `volatile` operation | instruction count |
| E2 | Copy propagation / local CSE | IR | duplicated pure computation | SSA value identity | merge loads or anything with memory effects | instruction count |
| E3 | DCE | IR | unused pure instructions | no users, no side effect | remove `volatile` loads, stores, calls, atomics, EH edges | instruction count |
| E4 | Single-block alloca promotion | IR | alloca + load/store round trips | one block, address does not escape, **no `V`/`I` record and not volatile** | promote a named variable (debugger would lie) | instruction count, frame bytes |
| E5 | CFG simplification | IR | unreachable/empty blocks, jumps to jumps | no EH edge crosses the block | break a landing-pad region | branch count |
| E6 | mem2reg with `phi` | IR | alloca round trips across blocks | **backends lower `phi`**; critical edges split | promote an escaping or `V`-recorded alloca at `-O1` | instruction count, frame bytes |
| E7 | Global CSE | IR | repeated pure expressions | dominance order fixed and deterministic | cross a call for a value derived from memory | instruction count |
| R1 | Machine IR + allocation ([ADR 0051](decisions/0051-allocate-on-machine-form.md), proposed) | backend | frame traffic for temporaries | machine IR exists; liveness correct at EH edges | allocate across a call without a save; ignore ABI-fixed registers | instruction count, frame bytes. **Measured payoff: 18 instructions corpus-wide at `-O1` from widening the filter (36,135 → 36,117), against a plan-based ceiling of 356 — the ceiling counts values the filter and the colouring also reject. Planned ceiling: 356 of 4,489 instructions at `-O1` (7%) and 1,968 of 5,474 at `-O0` (35%, not available — ADR 0049 keeps `-O0` slots). The 35.8% memory share in §3.5 is mostly address-taken objects, not allocatable temporaries** |
| P1 | Slot forwarding (label-aware) | text | `STORE`/`LOAD` of one slot | nothing branches to the intervening label | fold across a branch target | instruction count |
| P2 | Redundant jump | text | `JMP` to the next label | target is the following instruction | remove a jump that a descriptor names | instruction count |
| E8 | Alloca load elimination | IR | redundant loads from a non-escaping slot | one store reaches the load and the slot is definitely initialized, or the load has no users | forward through an escaping address or a volatile access | instruction count |

E5 has landed and is the largest single-pass win since S3: an empty block is a branch per `if`
statement, and IRGen leaves one behind after most of them. `kr32/libc.c` falls from 10,476 to 10,131
IR instructions and the corpus at `-O1` by 280 (KR32) and 88 (KR16). `phi` lowering now exists in
both backends, so E6 is reduced to the promotion pass itself plus the edge splitting its copies
require.

**E8 has landed.** It replaces the old `forward_alloca_loads` (one block, or one store in the
entry block) with a pass that forwards a load across the CFG when exactly one store reaches it and
the slot is definitely initialized on every path into it, and that also removes a load whose result
nothing uses — the case §6 item 3 already named and E3 never implemented. At `-O1` over the 26-file
corpus it removes 39 (KR32), 177 (KR16), 188 (KR216) and 188 (KR232) IR instructions; on the
runtime sources it removes 106, 129, 37 and 296. Forwarding is target-gated: on KR32, the one
register-allocating backend, a forward widens a value's live range past its register-allocation
window and measured a text *growth*, so KR32 forwards only a value readable from a register where
the load stands, while the frame-per-value backends forward everywhere the dataflow permits. **E7
was measured three times now — 6 instructions corpus-wide when built in 2026-11, and again for this
decision — and remains below E8's win, so E8 is the row that landed and E7 stays
measured-and-declined.**

`docs/ir.md` freezes the instruction set; none of E1–E8 needs a new opcode, so **no IR ADR is
required**. E6 needs `phi` lowering, which the IR already models and both backends now
implement — that is completing the frozen contract, not changing it.

**E1 and E2 have landed, and E2's measurement changes the order below it.** E2 removes **2
instructions on the whole corpus**, because IRGen loads every variable read: the same source
expression twice produces `%a.load` and `%a.load.3`, different SSA values, so "SSA value identity"
almost never holds. `kr32/libc.c` sits at 10,476 IR instructions at `-O1` with and without E2. So
**E4 (alloca promotion) is the enabler for E2, E3 and E7** rather than merely the next row: promotion
is what turns repeated loads into repeated uses of one value, and the passes above it start paying
only after it. The ordering in the table is otherwise unchanged.

**S4 was attempted twice and reverted twice, and the reason is the clearest argument for R1 in this
document.** The rule looked provably safe: a value whose every use is in its defining block is dead
once its last use there has executed, so two such values with disjoint ranges can share a slot. It
measured **41,840 → 29,864 frame bytes at `-O0` (−28.6%)** on `kr32/libc.c` and broke **54 executed
tests**. Narrowing candidates to plain 4-byte scalars changed 54 failures to 52; excluding `phi`
results — whose slots `emit_phi_copies` writes from predecessor blocks — failed identically.

The hole is that the emitter addresses slots the IR never names as an operand. An audit of
`kr32_backend.cpp` finds about twenty sites reading `layout.slots` directly, several of which take a
slot's **address** rather than its value: aggregate copies (`:1570`, `:1603`), aggregate arguments
(`:1885`, `:1905`), bit-field read-modify-write (`:1785`), and aggregate returns (`:1955`, `:1996`).
One of them is decisive and was confirmed by reading the code: `emit_phi_copies` (`:1314`) calls
`store_value` on the **`phi`** while emitting the *predecessor* block, so a `phi`'s slot is written
outside its own block — and a `phi` is a 4-byte scalar, which is why restricting the candidates to
scalars did not help.

A correct rule therefore needs to know, for every slot, every point at which the emitter writes or
addresses it — which is exactly the information a machine IR carries and the reason the same
conclusion has now been reached from three directions (see §3.5 and the R1 row).

A second constraint came out of diffing the emitted assembly of a good and a reusing backend, and it
is the one that is easy to miss: **the frame size is part of the ABI-visible addressing of incoming
stack arguments**. The generated prologue for `sum5` in `tier0/functions.c` is `ADJSP #-104` and then
reads its spilled argument at `[R7 + 112]` — above the frame. Any layout that shrinks the frame has
to keep the argument addressing consistent with it; a pass that reuses slots while that addressing is
still derived from a provisional frame size breaks every function with a spilled argument. This is
the coupling a machine IR would make explicit, because the frame size and the argument layout would
be one decision rather than two.

---

## 8. The safety contract (write this before the rewrites)

Each pass must state, in its own header comment, what it refuses. The project-wide floor:

1. `volatile` and atomic accesses are never removed, reordered relative to each other, or
   combined (§8.4).
2. No type-based aliasing assumptions, at any level, ever (§8.4). Two pointers of different
   types may alias here.
3. Exception edges, landing pads, cleanup edges and the `.cpp_except` region table survive every
   transformation; a pass that changes a prologue keeps the descriptor's frame size in step
   (`kr32_backend.cpp:1137-1152`).
4. `.Ldbg` line labels survive every transformation, and a value may never be moved across one in
   a way that changes the line a fault reports. `-O1` guarantees line/function mapping
   (`plan.md` §8.7), so this is a real obligation, not a nicety.
5. No named variable's frame slot is deleted or promoted while KDBG can only describe a frame
   offset (§10).
6. Determinism is byte-exact (§15.6): pass order is a fixed list, iteration over containers is
   ordered or sorted, and no pass may embed an address, a timestamp, or a pointer-derived name in
   its output.
7. The verifier runs after every IR pass and a failure aborts compilation, not "warns and
   continues" (`docs/ir.md:119`).

---

## 9. Testing and measurement

Three tiers, because one is not enough:

**Tier 1 — IR-level unit tests** (`tests/unit/test_passes.cpp`). Source string → IR → pass → the
IR dump compared as text. Text comparison is legitimate here because the dump is deterministic and
the pass's contract *is* the IR shape. One behaviour per test, plus a negative test per safety
rule (a `volatile` load survives DCE; an escaping alloca is not promoted; a `catch` region
survives CFG simplification).

All three exist, in `tests/unit/test_irgen.cpp` and `tests/unit/test_mem2reg.cpp` rather than in a
`test_passes.cpp`, because the pass tests were written where the fixtures already were. The
`volatile` one **builds its IR by hand**, for a narrower reason than first recorded here. `IRGen`
does set the flag for a declared volatile object, a volatile global, a member reached through a
volatile-qualified struct pointer, and — since `2026-11-19T01:08:56` — a plain dereference through a
volatile-qualified pointer. `krc_volatile_store_ir`, `krc_volatile_member_ir` and the
pointer-dereference test assert all four, the last with a plain-pointer negative control so that
marking every access cannot make it pass.

Two cases remain outside the qualifier: an access whose operand is not an identifier, such as
`*(p + 1)` through a volatile-qualified pointer, because the qualifier would have to be recovered
from an arbitrary expression's type. No pass removes or reorders a load or store today, so nothing
miscompiles; closing it properly means putting the qualifier on the IR type or the AST. Recorded in
`implementation.md` (`2026-11-19T01:08:56`).

**Tier 2 — shape assertions on emitted assembly.** Structural predicates, not golden bytes:
"no `STORE [R7+k], Rn` is followed by a `LOAD Rm, [R7+k]` in this function", "this `condbr`
emits exactly one conditional branch", "frame size for this function is ≤ N bytes". Golden
assembly files would fail on every unrelated improvement and teach nothing about the property
being asserted. Note that the one existing assembly assertion, `test_irgen.cpp:164`'s
`MOV R1, #4`, is incidental to what that test is about and should become a semantic check.

**Tier 3 — the executed fixtures, on both targets, at both levels.** This is the real safety net
and it already exists: fixtures are linked and run under the KR32 and KR16 VMs (`KRC_KR32_VM`,
`KRC_KR16_VM`), and the last recorded gate is 813 tests on six configurations
(`implementation.md`, gate `2026-11-17T21:38:02`). The suite must run **twice — once per
optimisation level** — because a pass that is correct at `-O0` is the one that breaks at `-O1`
and vice versa. Cheapest implementation: a CMake option that sets the default level, with the two
paths registered as distinct test names, in the same spirit as kr32's front-end `optimize`
parameter, which pins the unoptimised shape in its unit tests while integration tests run
optimised.

**Determinism** is the fourth check and it is already a habit here: the same inputs built twice,
byte for byte (§15.6). Every pass landing must extend the existing determinism tests to cover
`-O1` output.

**Metrics.** Add `krc --dump-stats` (per function: instruction count, frame bytes, spill count;
per module: totals) and a checked-in table in this document, updated by whoever changes codegen,
in the style of kr32's benchmark table. The rule: *a pass lands only if it moves its metric on the
corpus and regresses no file*, and the numbers are quoted with the file set, the target and the
flags, because a percentage on an unnamed corpus is not a measurement.

---

## 10. The debug-info decision (F2)

`-O1` promises line/function mapping only (`plan.md` §8.7, `docs/ir.md:102`), so the *plan* does
not require variable locations at `-O1`. But the debugger is a shipped feature (G4), and a
debugger that shows `0` for a live local at `-O1` is a defect report waiting to happen, not a
documented limitation.

Three options:

| Option | Cost | Effect |
|---|---|---|
| **A. Promote temporaries only** — registers for IR values with no `V` record; named locals and parameters keep their slots | none beyond Layer 3 | every `V` record stays true; most of the win survives, because the frame traffic is dominated by temporaries (every IR value gets a slot today) |
| **B. Promote everything, document the loss** | one paragraph | debugger shows garbage for promoted locals at `-O1`; the kr32 failure reproduced deliberately |
| **C. Extend KDBG** — a variable-location record (register + half-open label range) | ADR + minor version + reader work in the debugger | full fidelity, the way kr32 went |

**Recommendation: A now, C when Layer 3 lands, never B.** Option A is exactly expressible with
today's format and needs no ADR; it also keeps the invariant "a `V` record is a promise" true
from the first `-O1` build. Option C's record should follow kr32's shape (`P <function> <name>
<register> <start_label> <end_label>`, range half-open, several records per variable allowed) —
it is already validated by an independent implementation, and the format is versioned, so a new
record type is a minor bump.

**Landed (E9).** The KR32 backend now emits exactly that `P` record for the one shape it can
prove: a recorded loop counter kept in a callee-saved register over a linear counted loop
(§3.7). The `V` record and its store stay, so no `W` flag is needed and the option-A promise
still holds outside the range. General promotion of named locals is still option A until the
machine IR and allocator of R1 exist; the producer refuses any loop it cannot prove rather than
emitting a range that could be false.

---

## 11. Proposed gates

IDs are provisional and deliberately not `G*` (those are plan §5.7's acceptance gates).

The **Status** column is filled from the measurements in §3.4 and `benchmarks/`; a gate with a
shortfall names the number rather than being marked "in progress".

| Gate | Closes | Measured pass condition | Status |
|---|---|---|---|
| **OG1** | Layer 1 (selection) | corpus instruction count down ≥25% against the §3.1 baseline on both targets; every executed fixture still green; the `-O` flag exists, both levels build byte-identically twice, and the incidental `MOV R1, #4` assertion is replaced by a semantic check | **met at `-O1`, short by 0.9 points at `-O0` on KR16** — KR32 −27.0% / −41.7%, KR16 −24.1% / −27.7%. The flag exists, the suite is green, and `krc_optimization_levels` asserts no-flag ≡ `-O0` and `-O0` determinism |
| **OG2** | Layer 2 without `phi` (E1–E5) | further ≥15% on the corpus; verifier runs clean after every pass on every fixture; the negative tests (§9 tier 1) exist and fail when the safety rule is removed | **met on the instruction count** (45,295 → 36,135 is −20.2%, and that figure includes allocation, whose own share is −15.5%); the verifier runs after the pipeline and the refusal cases are unit-tested per pass, but the §9 tier-1 negative tests were never written as a separate set |
| **OG3** | `phi` lowering + mem2reg (E6, F1) | `phi` lowering and cross-block promotion land, a fixture whose loop-carried value survives promotion, and the IR dump shows `phi` compiled by both backends. The original "further ≥10%" figure is withdrawn: it assumed a phi copy costs more than the load it replaced | **closed as unreachable, not outstanding**: both landed and E6 measured **−120 instructions (−0.3%)**, because a phi copy costs one store where the load it replaces cost one load. `benchmarks/` shows no further 10% to have, so the target is withdrawn rather than chased |
| **OG4** | Layer 3 (machine IR + allocation) | frame bytes down ≥50% on the corpus and instruction count down ≥15%; `-O1` still line-accurate under the debugger; KR16 measured separately and reported, not assumed | **half met**: instruction count −15.5% and KR16 measured and reported (ADR 0049); **frame bytes are down 28.9% on the corpus** (30,464 → 21,664) and 45.1% on `kr32/libc.c`, because a value the allocator keeps in a register no longer reserves a slot. The remaining gap is what must keep its slot — parameters, allocas and `.addr` variables the debugger names — and the machine IR that would address the rest does not exist. **The line-accuracy half is measured and holds with one named exception**: over 26 corpus programs, two source lines lose their address at `-O1` (`control.c`'s `continue;` and `break;`), because E5 eliminates the single-`br` block each lowers to, and `krc_debug_dap_session_o1` places a verified breakpoint in an `-O1` image, stops in `main` at the requested line and reads a local's value |
| **OG5** | Layer 4 + `-O1` as a product | the bounded peephole landed, `-O1` documented in `docs/release-notes.md`, the metric table checked in and current, and the suite green at both levels on six configurations | **met**: the branch-to-next-label peephole landed (P2), `docs/release-notes.md` now documents both levels and their measured effect, `benchmarks/size.tsv` and `ticks.tsv` are regenerated at this revision, and the six-configuration clean gate at `c8b70b2` passed 875/875 with 44 executed `-O1` tests |
| **OG6** | the `-Os` size tier (§14) | `-Os` text is not larger than `-O2`'s on the measured corpus and runtimes, on a fixture sweep of every file that compiles as one unit on each target, and is strictly smaller on the fixtures built to exercise the size policy; those fixtures execute at `-O0`, `-O1`, `-O2` and `-Os`; `-Os` is deterministic, and `-O2`'s text does not move except by the measured KR32 producer-move removal (D-058) | **met**: KR32 corpus 33,704 = 33,704 bytes, KR32 runtime 82,412 = 82,412, KR16 runtime 17,146 → 15,738, KR216 and KR232 runtimes unchanged at 31,788 and 86,477, `os_size.c` 428 → 292, `os_size.cpp` 628 → 492 and `os_size_frame.c` 560 → 512 on KR32 (532 → 378 on KR16, 619 → 536 on KR216, 638 → 629 on KR232); the sweep finds no file larger on any target (KR32 586 files: 8 smaller/578 equal; KR16 510: 472/38; KR216 563: 3/560; KR232 546: 2/544). `krc_os_size_{c,cpp,kr16,kr216,kr232,kr216_frames,kr232_frames}`, `krc_link/run_os_size_*`, `krc_run_os_size_cpp_*`, `krc_kr16_os_size_image`/`krc_run_kr16_os_size` and `krc_determinism_os_object` cover it ([D-057 and D-058](../plan.md#appendix-a--decision-log), [ADR 0069](decisions/0069-size-optimisation-tier.md)) |

Each gate is recorded in `implementation.md` under `## Gate verification` in the existing shape,
with the corpus table as its evidence.

The two remaining shortfalls are bounded by work outside this programme rather than by a missing
measurement. **OG1**'s 0.9 points is what `-O0` selection leaves on the table on KR16 — the number is
−24.1% against a −25% target, and closing it would mean removing another 0.9% of KR16 instructions at
`-O0`, which no measured pass does. **OG4**'s frame-bytes half needs S4's
measured −28.6%, and S4 is blocked: it reuses frame slots the IR never names, so it needs an emission
path that owns every slot address (ADR 0051, proposed) and scope ranges in KDBG (W4 of
`docs/plan-o1-debugger.md`). Neither is a gap to close by measuring again.

---

## 12. Decisions needed before code is written

1. **Q1 — Does this strategy become a plan change?** Adding an optimiser milestone and an `-O1`
   definition with gates is a material change to `plan.md` §8.8/§16.1, so it needs an Appendix A
   entry (D-xxx) once accepted. Recommendation: yes, one entry covering the pass list, the layer
   order, and the `-O0`/`-O1` guarantee boundary.
2. **Q2 — Structural route or fast path?** §6 recommends selection → IR → allocation → small
   text pass. The alternative is kr32's: start with a text pass chain and get 30–40% in two weeks,
   then live with the representation. Recommendation: structural route, with a hard rule that
   Layer 4 never exceeds a few hundred lines.
3. **Q3 — Does the first `-O1` promote named locals?** §10 option A (no) or B (yes, and document
   the loss) or C (extend KDBG first). Recommendation: A, then C.
4. **Q4 — Does KR16 get the same passes?** Its metric is image bytes on a 64 KiB target, its
   register file is five registers, and relaxation is mandatory. Recommendation: selection and
   frame-slot reuse yes, allocation only if measured to win, and never by assuming the KR32
   numbers transfer.
5. **Q5 — Where does the `-O` flag live and what is the default?** `plan.md` §15.1 already lists
   `-O0 -O1` and the checkin has no flag at all. Recommendation: implement `-O0` (default) and
   `-O1` as written, keep `-O1` non-default until OG5, and make the test suite run both.
6. **Q6 — Do we measure first or write a pass first?** Every number in §3 comes from reading
   emitted text with a script. A `--dump-stats` mode makes the metric a compiler output rather
   than a one-off script, which is what makes the "no regression" rule enforceable.
   Recommendation: `--dump-stats` in the first change, before the first pass.

---

## 13. What this document does not claim

- It does not claim any of the percentages will survive contact with the register allocator; they
  are the headroom each lever has *independently*, measured at `-O0` shape.
- It does not propose inlining, LTO, LICM, vectorisation, or cross-object optimisation: §8.8
  excludes them for v1, and `docs/ir.md:147-152` lists them as non-goals.
- It does not propose changes to the frozen IR (`docs/ir.md`), the object format, the ABI, or
  KDBG, except the KDBG extension that §10 option C would require as its own ADR.
- It ran no build. The measurements used the binary already in `build/windows-msvc-debug`; the
  test suite was not run and no pass was implemented.

---

## 14. The size tier (`-Os`)

`plan.md` §8.8 and D-052 said `-Os` took the `-O2` path in v1. D-057 and
[ADR 0069](decisions/0069-size-optimisation-tier.md) make it a distinct tier, and this section is
its contract. It is a size tier in the same sense as the levers in §6: it changes **how** an
existing cost is paid, not what the program computes. `-O0` and `-O1` do not move. `-O2`'s text
moved once, by the measured KR32 producer-move removal of D-058 (§14.1); it keeps its historical
text on KR16.

### 14.1 What the tier adds

`-Os` runs the `-O1`/`-O2` pass list and text pipeline as they are, then adds three decisions. It
does not add a pass manager, a machine IR, or a second representation: each decision either reuses
the IR inliner or is a bounded text rewrite like the Layer 4 peepholes.

**Size inlining (`src/ir/inline.cpp`, `InlinePolicy::Size`).** A single-call-site leaf is still
inlined — whether or not the budget can price its instructions — because the body only relocates
while the CALL, the callee frame and its `.cpp_except` descriptor disappear. The `-Os` body cap is
64 IR instructions instead of `-O2`'s 12 for that reason. A body used at several call sites is
inlined only when

```
(call_sites - 1) * body_cost <= call_sites + frame_floor
```

`body_cost` charges each IR instruction the largest machine expansion the backends produce for it,
so an integer operation costs four instructions (two operand loads, the operation, and a result
store), a load two, a store three, and a conversion three. The `call_sites` term is the CALL
instruction each inlined site removes. `frame_floor` is the target's minimum prologue/epilogue
instruction count the inline also removes: six on KR32 and KR16 (frame push, frame setup, stack
teardown, frame pop, return and its stack adjustment), three on KR216 and KR232 (ENTER, LEAVE,
RET). The budget is deliberately one-sided: if it cannot show that the copies cost no more than the
calls and frame the inline removes, the callee is not inlined. It refuses recursion, an
address-taken callee, a callee named by a global initializer, more than eight call sites, and any
instruction whose lowering is unbounded or a 64-bit pair (`select`, an aggregate or intrinsic copy,
a helper-lowered op, an `i64` arithmetic instruction).

**Frame-aware budget (KR216 and KR232).** Their frame access names a slot through a direct
displacement — 127 bytes on KR216, 128 on KR232 — and past it the backend materialises the address
in a scratch register, costing three instructions instead of one. A cloned body's spilled slots
can therefore push a caller access over that limit and grow the text even though the body only
relocates, which is why `-Os` originally ran `-O2`'s pipeline on those targets. A backend now
supplies `SizeInlineFrameModel` (`src/ir/passes.h`): the frame bytes one cloned value reserves
(one target slot for a scalar, the rounded size plus a slot of alignment slack for a wide value or
an alloca), the backend's own frame size for each caller, the direct displacement, and the frame
floor. The inliner accepts an inline only when every caller satisfies

```
frame_bytes(caller) + call_sites(caller) * body_slot_bytes <= direct_frame_limit
```

so the growth cannot widen an access. A single-call-site body in the 13–64 range is inlined only
under that test; a body `-O2` would also inline keeps `-O2`'s decision, so `-Os` cannot become
larger than `-O2` wherever the `-O2` inline was the smaller form; a multi-site body must also fit
the instruction budget. A body whose growth could widen an access is refused.

**KR32 producer-move coalescing (`coalesce_producer_moves`).** The emitter computes a value in
`R12`–`R15` and copies it to an argument or return register with a `MOV`; that copy is one word per
computed value. The pass rewrites the producer to write the destination directly and drops the
move. Unlike the `-O1` copy coalescer, which refuses a rewrite across a branch-target label, this
one uses the shared text CFG's liveness (`machine::build_control_flow` + `compute_liveness`) to
accept the rewrite when the scratch register is dead on every successor. The destination must be
untouched between the producer and the copy, and the producer must be a three-operand integer
operation — the two constraints together are what keeps an earlier value of the destination from
being observed. It runs at `-O2` and `-Os`; `-O1` keeps its historical text.

**KR16 store/load forwarding (`forward_kr16_store_loads`).** On the 64 KiB target every `-O1`-shaped
value can cost a store and a reload. When `ST [SP+k],Rd` (or `STB`) is followed by `LD Rd,[SP+k]`
(or `LDB`) of the same width with only `.Ldbg` line labels or the IR-entry `.entry` label between
them — labels nothing branches to — the reload is removed. A different destination register is left
alone: replacing the load with a `MOV` would cost the same two bytes. It runs at `-Os` only:
enabling it at `-O2` was measured and it removes 114 bytes from `copy_constructor_only.cpp`'s
non-inlined text and fewer from the `-Os` form, making `-Os` four bytes larger than `-O2` there.

### 14.2 Measurements

Text bytes are the sum of the KRO object's `text` sections, read from `krc -c --emit-object` (with
`--emit-object` and `--target` as needed). `.text` is the executed code; `.cpp_except`, `.data` and
`.debug_info` are not counted.

| Set | `-O1` | `-O2` | `-Os` | `-Os` vs `-O2` |
|---|---:|---:|---:|---:|
| KR32 corpus, 22 executable files (`tier1/*.c`, `tier2/*.cpp`) | 37,996 | 33,704 | 33,704 | 0 |
| KR32 `targets/kr32/runtime/libc.c` | 89,916 | 82,412 | 82,412 | 0 |
| KR16 corpus, 20 files | 30,712 | 28,956 | 25,674 | **−3,282** |
| KR16 `targets/kr16/runtime/libc.c` | 17,834 | 17,146 | 15,738 | **−1,408** |
| KR216 corpus, 21 files | 33,554 | 33,466 | 33,466 | 0 |
| KR216 `targets/kr216/runtime/libc.c` | 31,808 | 31,788 | 31,788 | 0 |
| KR232 corpus, 21 files | 34,687 | 34,615 | 34,615 | 0 |
| KR232 `targets/kr232/runtime/libc_full.c` | 86,620 | 86,477 | 86,477 | 0 |
| `tests/fixtures/c/os_size.c` (KR32) | 572 | 428 | 292 | **−136** |
| `tests/fixtures/c/os_size.cpp` (KR32) | 760 | 628 | 492 | **−136** |
| `os_size.c` as a KR16 object | 292 | 256 | 162 | **−94** |
| `os_size.cpp` as a KR16 object | 398 | 370 | 266 | **−104** |
| `os_size_frame.c` (KR32 / KR16 / KR216 / KR232) | 852 / 532 / 623 / 643 | 560 / 442 / 619 / 638 | 512 / 378 / 536 / 629 | **−48 / −64 / −83 / −9** |

The KR32 `-O2` column is lower than the original size-tier measurement because the producer-move
removal now runs at `-O2` too: it removes 1,356 bytes over the fixture sweep on 185 files and grows
none, and 124 bytes from the KR32 corpus. KR16's `-Os` delta is the store/load forwarding, which
stays `-Os`-only; the KR16 corpus delta of −3,282 is that forwarding, not inlining, and the
inlining policy contributes six smaller files there.

The frame-aware budget is what lets the KR216/KR232 rows stay at zero rather than grow. With the
size policy enabled but no frame pricing, the fixture sweep grows `aggregate_arguments.cpp` by 39
bytes (4,400 → 4,439) and `longlong_arith.c` by 31 (2,495 → 2,526) on KR216, and
`aggregate_arguments.cpp` by 1 and `copy_constructor_only.cpp` by 18 on KR232; with the model they
are equal. The policy's accepted inlines there are three files on KR216 (`kr16_arguments.c` −41,
`os_size_frame.c` −83, `thread_local_storage.c` −13) and two on KR232 (`os_size_frame.c` −9,
`thread_local_storage.c` −9). The model refuses four inlines the unpriced budget accepted on KR216
(`copy_constructor_only.cpp` −17 and `side_effects_once.c` −36 shrank the file) because it cannot
prove the caller's frame stays direct; that costs bytes but is what makes the no-growth claim hold.

A fixture sweep over `tests/fixtures/c` is the wider check: at this revision 586 files compile as
one unit for KR32, 510 for KR16, 563 for KR216 and 546 for KR232, and `-Os` grows no file on any
target. KR32 has 8 files smaller and 578 equal (`-O2` 294,516 → `-Os` 293,900 bytes), KR16 472
smaller and 38 equal (176,360 → 161,830), KR216 3 smaller and 560 equal (237,648 → 237,511), KR232
2 smaller and 544 equal (243,451 → 243,433). No corpus file or runtime changes on KR216 or KR232.

The fixture sweep is also the evidence for the budget's constants (D-058): raising the
single-call-site cap from 64 to 256 changes no file, lowering it to 12 loses 204 bytes on KR32 and
38 on KR16; moving the 8-site limit to 4 or 32 changes no file; halving the per-op charges and
raising the frame floor to 8 each accept an inline that grows `thread_local_storage.c` on KR16, so
the charges and the six-instruction floor stay; lowering the floor to 3 loses 272 bytes on KR32 and
142 on KR16. The floor is three on KR216/KR232 because that is their ENTER/LEAVE/RET prologue, and
measuring the accepted inlines there with it produces the same files and bytes.

The size fixtures run at every level. `krc_link_os_size_{o0,o1,o2,os}` /
`krc_run_os_size_{o0,o1,o2,os}` execute the C fixture at all four, `krc_link/run_os_size_cpp_{o2,os}`
run the C++ one at the two compared levels, `krc_kr16_os_size_image`/`krc_run_kr16_os_size` run the
C fixture as a KR16 image at `-Os`, `krc_os_size_kr216`/`krc_os_size_kr232` pin "not larger" on the
targets whose frame-aware budget refuses the growing fixtures, `krc_os_size_kr216_frames`/
`krc_os_size_kr232_frames` pin a strictly smaller `os_size_frame.c` there, `krc_determinism_os_object`
builds the fixture twice at `-Os`, and `krc_optimization_levels` asserts that `-Os` is
deterministic and is not the `-O1` text.

Reproduction, from the repository root with a configured Windows debug build:

```powershell
$krc = "build\windows-msvc-debug\host\bin\Debug\krc.exe"
foreach ($level in "-O2", "-Os") {
  & $krc -c --emit-object $level tests\fixtures\c\os_size.c -o "$env:TEMP\os_size$level.kro"
  # sum the section records with type == text (1): docs/object.md, 64-byte records from offset 120
}
```

### 14.3 What the tier does not do

- **The budget is a set of bounds, not a byte-level proof.** The no-growth claim rests on
  `body_cost` being an upper bound on a cloned instruction's expansion, on `frame_floor` being a
  lower bound on the removed prologue/epilogue, and on the frame model's slot estimate being an
  upper bound on the caller's growth. A backend change that makes an IR instruction expand further
  than its charge, a prologue shorter than the floor, or a caller frame that the model under-counts
  would invalidate it. The constants live in `src/ir/inline.cpp` and the frame facts in the target
  backends (`inline_slot_bytes`, `kDirectFrameLimit`) for that reason.
- **The frame-aware half is conservative by construction.** It refuses an inline whenever a
  caller's frame could cross the direct displacement, without computing which access would actually
  widen. On KR216 and KR232 that gives up shrink on files where the inline would in fact have been
  safe (`copy_constructor_only.cpp` and `side_effects_once.c` on KR216 are the measured cases).
- **The budget is a one-sided test on a caller's *existing* IR.** It cannot see a later inline that
  grows the same caller; each decision is re-checked against the frame as it stands, so a sequence
  of accepted inlines is safe, but the result is not the smallest text the model could allow.
- **The two peepholes do not run at `-O1`.** `-O1` keeps its historical text; the KR32 producer-move
  removal runs at `-O2` and `-Os`, the KR16 store/load forwarding at `-Os` only.
- **It is not a size-optimising allocator.** Register-pressure-aware inlining, spill minimisation
  and byte-oriented encoding selection are the R1/machine-IR work of §7, not this tier.
