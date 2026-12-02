# Debugging instruments

Four command-line options that turn a run of a VM into a measurement, plus the trap
report that describes a fault. They were written during a hunt for one defect — an
immediate shift that selected the wrong direction, so every scaled index in every
compiled program came out zero — which took twenty-five rounds because none of these
existed. Each one answers a question that reading a listing cannot.

The options below are implemented in `kr232` (`kr232/src/main.cpp`) and, with
the same names and output, in `kr32`, `kr16` and `kr216`.

## `--watch <address>`

**Question it answers:** *which instruction writes this word?*

Prints a line for every step that changes the machine word at `<address>` — 32 bits on
`kr232` and `kr32`, 16 on `kr16` and `kr216` — with the program counter of the write.

```sh
kr232 vm program.kr232 --watch 0x07ffff98
watch 0x07ffff98 at pc=0x00166b41: 0x07ffffe0 -> 0x07ffffe1
```

**Implementation.** The loop already steps one instruction at a time for
`--max-steps`. Read the word before the step, read it after, and print when the two
differ. Nothing is hooked; a memory bus that reported writes would be faster and
would change the machine, and this does not.

**The defect class.** A value that is wrong at a known place but whose writer is
unknown — aliasing, a stale slot, a stack frame overwritten by a callee. It found
the shift bug's symptom: a pointer "incrementing by one" between iterations.

## `--break <address>` and `--break-max <n>`

**Question it answers:** *what were the registers and the frame when this
instruction ran?*

Stops at the instruction whose address matches, prints the registers the porting table below
lists for that machine, then exits. `kr232` also dumps the words below the frame pointer.
`--break-max` keeps going and repeats the dump for the next `n` hits, which turns a call site
into a sequence.

```sh
kr232 vm program.kr232 --break 0x1885fc --break-max 30
break at 0x001885fc: r2=0x07ffff70 r3=0x0000077c … fp=0x07fffff8 sp=0x07fffd54
  [fp- 4] = 0x07ffff70
  …
```

**Implementation.** Before each step, compare `machine.pc()` with the address. On `kr232` the
frame dump reads the eight words below `machine.reg(13)` through the ordinary memory API; an
address register dump (`[r8-8] … [r8+16]`) is equally useful and is what a later revision
printed.

**The defect class.** Wrong arguments at a call boundary: a caller passing garbage,
a callee reading the wrong slot, a register clobbered between two functions.
`--break-max` also distinguishes "always wrong" from "wrong from the tenth call",
which is the difference between a codegen bug and a buffer overrun.

## `--watch-page <address>`

**Question it answers:** *what wrote anything in this region, in order?*

Rounds the address down to a 4 KiB page and prints **every** changed word in that
page, with the PC of each write — a chronological log of all stores to the stack or
heap region.

```sh
kr232 vm program.kr232 --watch-page 0x07fff000
page 0x07ffffe0 at pc=0x00166a7c: 0x00000000 -> 0x00000770   ← array element 0
page 0x07ffff70 at pc=0x00166bb0: 0x00000001 -> 0x00000002   ← loop counter
page 0x07ffff98 at pc=0x00166b41: 0x07ffffe0 -> 0x07ffffe1   ← the bug
```

**Implementation.** Snapshot the page before the first step, then after every step compare it
byte by byte and print the differences, updating the snapshot. It costs one read per byte of the
page per instruction — 1024 words on `kr232`, 4096 bytes on `kr216` — which is affordable for
runs of tens of thousands of steps and is the reason it is not the default.

**The defect class.** An unknown writer in a known region. It answers "what is
touching this frame at all" when `--watch` needs an address you do not yet have,
and its ordering shows aliasing directly: two variables' values appearing at one
address is a slot collision, visible in one run.

## `--watch-fp`

**Question it answers:** *does the frame pointer ever move?*

Prints a line whenever `r13` changes, with the PC.

```sh
kr232 vm program.kr232 --watch-fp
fp 0x00000000 -> 0x07fffff8 at pc=0x00166a62
```

**Implementation.** Same shape as `--watch`: record `machine.reg(13)` before the
step, compare after.

**The defect class.** It is a *negative* instrument, and that is its value. During
the hunt I concluded from arithmetic that the frame pointer must be drifting; one
run of `--watch-fp` showed exactly one change — the function's `enter` — and killed
the hypothesis in a single line. A cheap test that can only confirm or refute one
claim is worth more than another afternoon of reading, because it ends the claim.

## The trap report (`--symbols`)

**Question it answers:** *what failed, at which address, from which instruction, and
who called it?*

A fault used to print one line, `kr216: faulted with no room for a trap frame`, which
named neither the access nor the code — and, when the vector table was empty, blamed
the frame allocation that the original fault caused. The machine now keeps the first
trap (vector, faulting PC, access address, width, direction, fetch) and the report
prints it:

```sh
kr216 vm program.kr216 --symbols program.sym --kr216.display-dump --display=null
trap 4 (address error) at 0x0000 while reading 2 bytes
  pc 0x027B  boom+0x0029
  fp=0xFEE6 sp=0xFEE0 r2=0x0000 r3=0x0000 r4=0x0002 r5=0x0000
  r6=0x0000 r7=0x0005 r8=0x0000 r9=0x0000
  stack:
    #0 0x027B  boom+0x0029
    #1 0x03CD  main+0x0007
```

- The first line names the vector, the address the access failed on, its width and
  direction (or that it was a fetch). It is recorded at the failed access, not
  reconstructed after the trap.
- The `pc` line is the faulting instruction. `--symbols` takes the listing
  `krc --dump-symbols image` writes; the emulator reads its
  `function NAME 0xSTART-0xEND` lines and does not parse KDBG itself.
- The stack walks `R13`: `ENTER` stores the caller's FP at `[FP]` and `CALL` left the
  return address at `[FP+2]` (kr216-isa.md section 10.7). The walk is bounded to 16
  frames, needs an even, in-range, strictly rising FP, and prints
  `(unwindable at 0x…)` rather than looping.
- When the chain yields fewer than two frames — a hand-written helper without a
  frame, or a zeroed FP — the top 256 bytes above the interrupted SP are scanned and
  each word that falls inside a known function is printed as `(candidate)`. A local
  can hold a code address too, which is why a candidate is kept separate from `#n`.
- Traps are resumable in this architecture: a nonzero vector word enters a handler and
  `IRET` clears the record, so the report appears only when the machine stops
  (`Faulted`). The `--kr216.display-dump` screen is printed on that path too.

## How to use them together

The order matters, and it took twenty-five rounds to learn:

1. **`--watch-fp` first**, when any hypothesis involves the frame. It costs one run
   and eliminates a whole class of explanation.
2. **`--break` at the boundary** where a good value becomes a bad one — a call, a
   return, a loop head. This localises the defect to a few instructions rather than
   a function.
3. **`--watch` on the address** once you know which word is wrong, to name the
   writer.
4. **`--watch-page`** when you do not yet know the address, or when you suspect
   aliasing rather than a single bad write.

And one rule that saved no time at all until it was followed: **read the address
out of the dump, never compute it from a frame size.** Four hand-computed slot
addresses were wrong during the hunt, and each one produced a confident, false
conclusion.

## What these instruments found

The shift defect, in one line of output each:

```
--watch-fp        fp never moves (kills the frame-drift hypothesis)
--break … --max   insert receives the right pointer for nine calls, garbage on the tenth
--watch-page      a pointer slot receives 0x07ffffe0 then 0x07ffffe1
--watch           one instruction, pc=0x00166b41, writes both
```

The instruction was `st [fp-96], r6` after `shl r7, #2`, and `shl r7, #2` was the
bug: it shifted right. A five-line assembly test of the shift — `ld r7, #1; shl r7,
#2`, break after, expect `r7 = 4` — now exists in `kr232/tests/test_machine.cpp` and
would have caught it in the first hour.
## Porting notes

The four options exist in `kr232`, `kr32`, `kr16` and `kr216` under the same names.
Each port adapts three things, and each port's commit records which it verified.

| Machine | Word watched | Registers dumped by `--break` | Frame register |
|---|---|---|---|
| kr232 | 32-bit | r2–r8, FP, SP | r13 |
| kr32 | 32-bit | r2–r5, SP | r13 |
| kr16 | 16-bit (two bytes) | r0–r4 and PC | none: kr16 keeps PC and SP outside the register file |
| kr216 | 16-bit | r2–r9, then FP and SP | r13 |

`--watch-fp` reports nothing on a machine with no frame register, which is a
statement about the machine, not a failure of the instrument.

**What has been seen working**, as opposed to implemented:

- kr232: all four, including the run that found the shift defect.
- kr32: a break at the entry printing the registers (`bios.kr32`), and on the
  compiled `hello_c.kr32` a watch hit and a page log of the stack stores
  (`0x0800FFEC` taking `0x0002F538` at pc `0x0002F530`).
- kr16: a break at the image entry, and both a watch hit (`0x2000` going from
  `0x1234` to `0x5678`) and a page log on a five-instruction program written to
  exercise them.
- kr216: all four, on a three-line program compiled with the bundled toolchain:
  a break at `0x0200` printing the registers and `SP=0xFEF0`, a watch hit at
  `0xFEC2` (`0x035E` stored by pc `0x0237`), a page log of the stack stores, and a
  frame-register change (`0x0000` to `0xFEEE` at the function entry).

One cosmetic difference is worth knowing: when `--break` stops kr216's run, the stop is taken
inside the step loop and still maps through the budget status (3 under `legacy`), not a clean
halt; with `--max-steps` set the emulator also prints the budget message, and with the default
no limit it prints nothing. The break output itself is correct.
