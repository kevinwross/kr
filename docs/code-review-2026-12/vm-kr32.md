# Code review — vm/kr32 (kr32 VM host)

Date: 2026-12-10T11:27:27-08:00
Reviewer: review-kr32 (delegated read-only review for lead)

**Scope.** `vm/kr32/src/` (core, vm, container, debug, dis, adapter, app, commands,
input_encoding, display), `vm/kr32/include/kr32/`, `vm/kr32/tools/`. `vm/kr32/kr32os/`
was skimmed only (guest code, out of primary scope). `vm/kr32/tests/` was skimmed for
coverage. Context read first: root `AGENTS.md`, `cli-contract.md` (§4.5, §4.6, §5, §9),
`gaps.md`, `vm/kr32/docs/` listing. Per instructions, items already in `gaps.md` are
referenced, not re-reported. No builds were run; no files other than this report were
created or modified.

## Overall impression

The kr32 host is in good shape overall: the machine core, disassembler, fault reporter,
bridges and display layer are careful, bounds-checked code, and the CLI reads the full
family option surface for kr32 (no P9 "unknown option" path found). The main risks are
guest-controlled sizes that reach host allocations without validation (one host crash),
a handful of uint32 overflow / wrap-around sites in the container loader and graphics
device, and two contract deviations in CLI option handling and exit-code reporting. A
large body of retired embedded-OS code remains wired into compiled targets; the
2026-12-05 decision sanctions keeping headers and `kr32os/` in-tree, but the adapter
and debugger still carry unreachable OS-loading paths worth a decision.

## Findings

Ordered by severity. 14 findings; the 15-item cap was not reached.

---

### KR32-01 — High — Guest-controlled read/write count reaches host allocation unvalidated

**Location:** `vm/kr32/src/vm/host.cpp:218-240` (Read), `:242-273` (Write)

**Description.** `Host::read`/`Host::write` take `count` from guest register 2 and build
the staging buffer with it directly:

```cpp
std::vector<char> buffer(count);   // count: guest-controlled uint32, e.g. 0xFFFFFFF0
```

A guest syscall with a large `count` asks the host to allocate up to ~4 GiB before any
range check; on constrained hosts or under `--max-steps`-free runs this is a
`std::bad_alloc` / allocation-failure crash of the whole VM process (uncaught →
terminate). The file already has the right helper — `range_overflows` at `host.cpp:30`
— but it is only used by MemCopy/MemFill (`:727`, `:741`), not here. Secondary issue in
the same loops: `address + index` can wrap in uint32, so a high address with a large
count writes into low RAM instead of failing.

**Suggested action.** Validate `count` against a sane bound and the guest range before
allocating (reuse `range_overflows`; answer `kErrorValue`/`kErrorIo` per the errno-style
ABI), and check the `address + index` sum for wrap. Add a unit test with a huge count.

---

### KR32-02 — Medium — Byte/halfword MMIO accesses perform full-word RMW with real device side effects

**Location:** `vm/kr32/src/core/machine.cpp:268-309` (byte/halfword MMIO paths),
`:346-354` (`read_physical32`/`write_physical32`)

**Description.** Device MMIO reads/writes smaller than 32 bits are served by a full
32-bit access at `address & ~3U`, then the requested bytes are extracted. Because
several registers are consume-on-access or write-triggered, an oddly-offset byte access
fires the whole register's side effect:

- byte read at Serial Data +1..+3 → pops a received character (silent data loss);
- byte write at Serial Data +1..+3 → emits a NUL / garbage character;
- byte write at Timer Control +1..+3 → can clear the enable bit and stop the timer;
- byte read at Keyboard Data → pops a FIFO event.

Separately, `read_physical32`/`write_physical32` pass the address straight to the device
bus without the `& ~3U` alignment the MMIO path applies, and the physical write path
skips the LL/SC reservation invalidation the virtual path performs (see KR32-08).

**Suggested action.** Decide the documented MMIO access size (docs/devices.md) and
either fault on byte/halfword device accesses or implement them properly; align device
dispatch consistently and invalidate reservations on every device write.

---

### KR32-03 — Medium — Container reader reserves before validating counts; 32-bit size_t overflow bypasses bounds check

**Location:** `vm/kr32/src/container/container.cpp:33-43` (unchecked `get32`/`get16`),
`read()` (`image.sections.reserve(section_count)` and the `table_size` guard)

**Description.** `read()` trusts the header's `section_count`/`symbol_count`/
`relocation_count` (each up to 2^32−1) and calls `image.sections.reserve(section_count)`
before validating anything — a malformed image can drive a ~128 GiB reservation
(`bad_alloc`) on any host. The guard `table_size > bytes.size()` computes
`table_size = 64 + count*32 + sym*20 + rel*20 + strings` in `size_t`; on a 32-bit host
that product overflows and the guard passes, after which `get32`/`get16` read the
section/symbol tables with **no bounds checking at all** → out-of-bounds read. On the
project's 64-bit targets the overflow does not occur, so this is latent rather than
active, but the unchecked getters make the whole reader fragile.

**Suggested action.** Sanity-cap the counts (e.g. against `bytes.size() / entry size`)
before `reserve`, compute `table_size` with checked/wider arithmetic, and make
`get32`/`get16` bounds-checked or assert the validated span at construction.

---

### KR32-04 — Medium — `load_into` does not validate section addresses; a crafted container can overwrite ROM

**Location:** `vm/kr32/src/container/container.cpp:389-413`

**Description.** Alloc sections are loaded with `machine.zero_memory` /
`machine.load_image` at the section's own `address` without checking it against the
image `base`, the RAM window, or the relocation model. A K32 image with an Alloc
section at `0xFFFF0000` (the ROM range) or overlapping the TLS template / vector table
is accepted; `Machine` permits those writes, so the loader happily clobbers ROM or
guest-critical state. Sections are otherwise trusted to the byte.

**Suggested action.** Validate every Alloc section span `[address, address+size)` lies
within the intended load region (base .. base+image size, excluding ROM and the TLS
template) and refuse the image otherwise; add a negative test with an out-of-range
section address.

---

### KR32-05 — Medium — Graphics device: uint32 overflow in stride check, signed-overflow UB and guest-triggerable hang in draw_line, wrapped text origins

**Location:** `vm/kr32/src/core/devices.cpp:919-1345` (`GraphicsDevice::SetSurface`,
`draw_line`, `draw_text` at `:1288-1345`)

**Description.** Three guest-triggerable issues in one device:

1. `SetSurface` validates `stride < width * 4U` — `width * 4U` overflows uint32 for
   `width >= 2^30`, so an oversized width passes the check with a tiny/zero stride and
   the surface descriptor is internally inconsistent.
2. `draw_line` computes `std::abs(x1 - x0)` on signed guest coordinates: overflow is UB
   for extreme values, and even without UB the loop runs `|dx| + |dy|` steps — a guest
   can ask for ~2^31 iterations and hang the VM thread (no step budget applies inside a
   single MMIO command).
3. `draw_text` computes `origin_x = x + index * kTerminalCellWidth` in uint32; large
   indices wrap. The result is bounds-checked against VRAM before drawing, so this is
   mispositioned output rather than memory unsafety.

**Suggested action.** Do the size arithmetic in 64-bit (`uint64_t width * 4`), cap the
line loop (or reject spans above a documented limit), and compute text origins in
wider arithmetic before the bounds check.

---

### KR32-06 — Medium — Invalid CLI enum values are silently accepted; `--display-source text` is not rejected (contract violation)

**Location:** `vm/kr32/src/app.cpp:191-201` (`--display`), `:202-205`
(`--display-source`), `:237-245` (`--dump`), numeric truncations at `:106`, `:108`,
`:128`, `:137`, `:148`

**Description.** `cli-contract.md` line 174 restricts kr32 to `--display-source
auto|framebuffer`, and §9 line 421 lists "`--display-source text` rejected (framebuffer
only) | kr32" as an intended machine difference. The implementation only matches
`"framebuffer"` and ignores everything else:

```cpp
if (source.set && source.value == "framebuffer") { ... }   // "text" and typos: silently dropped
```

so `kr32 vm --display-source text` runs with the default instead of producing the
named usage error (status 125) the contract requires. Same pattern: any unknown
`--display` value silently becomes `Window` (`:198-200`), and unknown `--dump` kinds
are silently skipped (`:237-245`). Numeric options (`--ram`, `--base`, `--fs-quota`,
`--break`, `--watch`) `static_cast` uint64→uint32 with silent truncation. The file
already demonstrates the correct pattern — `--display-font-scale` refuses out-of-range
values with a named error (`display_font_scale_out_of_range`, `:29-34`, `:206-216`),
matching contract §4.5's "named usage error (status 125), not a silent clamp".

**Suggested action.** Reject unknown enum values with one-line `kr32: ...` diagnostics
and status 125 (extend the font-scale pattern to `--display`, `--display-source`,
`--dump`), and refuse values that do not fit uint32 instead of truncating.

---

### KR32-07 — Medium — Guest exit code is masked to 8 bits; contract says "verbatim", family machines pass the whole word

**Location:** `vm/kr32/src/vm_run.cpp:512-514`

**Description.**

```cpp
const int exit_code = machine.exit_code_set()
                          ? static_cast<int>(machine.exit_code() & 0xFFU)
                          : static_cast<int>(machine.reg(0) & 0xFFU);
```

`cli-contract.md` §5 (line 286): "guest exited normally | the guest's own status,
verbatim". kr232 passes the full word and tests it explicitly —
`vm/kr232/tests/test_machine.cpp:454-470` (`the_exit_status_is_the_whole_word`,
`exit_status() == 300u`, `0x12345678u`); kr216 forwards `reg(2)` as an int unmasked
(`vm/kr216/src/machine.cpp:549`). A kr32 guest exiting 300 becomes process status 44,
breaking the uniformity rule (AGENTS.md: "same … exit codes … on every machine") and
the contract. The `reg(0)` fallback when no exit syscall ran is a separate kr32
convention worth documenting either way.

**Suggested action.** Drop the `& 0xFFU` mask (process exit statuses are 0–255 on every
supported host, but the contract and sibling machines define the value passed to the
driver; align with kr232/kr216 or record a §9 difference if truncation is intended).

---

### KR32-08 — Medium — Block DMA address wrap; DMA and physical writes bypass paging and reservation invalidation

**Location:** `vm/kr32/src/core/devices.cpp:124-146` (`BlockDevice::start_dma`),
`vm/kr32/src/core/machine.cpp:346-354` (`read_physical32`/`write_physical32`)

**Description.** `start_dma` transfers `address_ + index` for `index` in
`[0, count)` with no wrap check: a guest that programs `address_` near 2^32−1 and a
large count gets a wrapped transfer into low RAM (and the DMA runs through physical
accesses, so paging does not confine it — it can target the ROM range or MMIO window).
Separately, `Machine::write_physical32`'s device path does not clear
`reservation_valid_` the way the virtual write path does, so an LL/SC reservation can
survive a physical write to the reserved word and a later SC can succeed against stale
data.

**Suggested action.** Bound-check the DMA end address against the RAM/ROM map and fail
the transfer otherwise; invalidate the reservation on every write to the reserved
physical address regardless of path.

---

### KR32-09 — Medium — Page-crossing stores are byte-wise (partial writes observable); range validation accepts zero-length ranges at unmapped addresses; copy fallback ignores failures

**Location:** `vm/kr32/src/core/machine.cpp:597-657` (`write_virtual16/32`),
`:659+` (`validate_virtual_range`), `~:731-773` (`copy_memory` fallback)

**Description.**

1. A 16/32-bit store that crosses a page boundary is split into byte writes; if the
   second page faults, the first bytes are already committed — a partially applied,
   non-atomic store the guest can observe (and that breaks "word stores are atomic"
   expectations in interrupt/trap handlers).
2. `validate_virtual_range` returns `true` for `count == 0` even when the address is
   outside any mapping, so zero-length operations "succeed" at unmapped addresses.
3. The `copy_memory` byte-loop fallback ignores per-byte failures, so a copy can stop
   partway while still reporting success.

**Suggested action.** Stage page-crossing multi-byte stores (validate both pages first,
then commit), treat zero-length ranges at invalid addresses as failures (or document
the choice), and propagate fallback copy failures.

---

### KR32-10 — Low — Trap delivery: dead duplicate locals; pending IRQ bit cleared before delivery is attempted

**Location:** `vm/kr32/src/core/machine.cpp:1089-1094` (`deliver`), `:1156-1168` (`step`)

**Description.** `deliver()` keeps two copies of the same state — `old_sp`/`old_flags`
(`:1089-1090`) used for rollback and `saved_sp`/`saved_flags` (`:1093-1094`) used for
the pushed frame — identical values, confusing to maintain. In `step()`, the pending
line's bit is cleared (`irq_ &= ~(1U << line)`, `:1162`) *before* `deliver()` runs
(`:1164`); if delivery fails (bad VTBR, handler fetch fault) the machine escalates to
the double-fault path and the original interrupt is silently lost — for an
edge-triggered source that never re-asserts, the event vanishes.

**Suggested action.** Delete the duplicate locals; clear the IRQ bit only after a
successful delivery (or document the loss-on-double-fault semantics).

---

### KR32-11 — Low — `vm_run.cpp` hygiene: debug global, dead code, ignored parameters, silent TLS truncation, hard-coded trace heuristics

**Location:** `vm/kr32/src/vm_run.cpp:37-43`, `:61`, `:97-119`, `:148-151`, `:425-437`

**Description.** (a) `g_debug` is a file-scope mutable global (`:148-151`). (b) A dead
`#if 0` `platform_file_dialog()` remains (`:37-43`). (c) `load_program` takes a `base`
parameter and ignores it (`(void)base`, `:61`). (d) `load_executable` copies the TLS
template at `tcb + 32 + index` with results discarded — a template larger than 992
bytes is silently truncated (`:97-119`). (e) `trace_leave` (`:425-437`) hard-codes the
RET opcode byte `0x76` and the image range `[0x00020000, 0x00040000)`; the comment
admits false positives/negatives for any other load base.

**Suggested action.** Remove dead code and the unused parameter (or honour it); error
out on an oversized TLS template; derive the trace-leave range from the loaded image
span instead of constants.

---

### KR32-12 — Low — Syscall error-handling rough edges; two divergent copies of the syscall dispatcher

**Location:** `vm/kr32/src/vm/host.cpp:449-466` (Arg), Open case in `handle()`;
`vm/kr32/src/debug/debug.cpp:363-433` (`install_syscall_handler`, Arg at `:411-430`)

**Description.** The `Arg` syscall discards every `write8` result —
`(void)current.write8(...)` — in both the VM host and the debugger session, so a guest
argument write that faults is reported as success. `Open` maps *any* path-resolution
failure to `kErrorIo`; an invalid/unauthorized path is arguably `kErrorInvalid` per the
errno-style ABI (the distinction matters to guests branching on errno). More broadly,
`Session::install_syscall_handler` (debugger) and `Host::handle` (VM) are two parallel
implementations of the same vector dispatch — the Arg handling is already duplicated
verbatim, and any future vector fix must be made twice.

**Suggested action.** Check write results and report failure; use distinct errnos for
path errors; factor the shared vectors into one handler used by both sessions.

---

### KR32-13 — Low — `dis` hard-codes base 0x10000 ignoring the container's base; container writer truncates section indices to 16 bits

**Location:** `vm/kr32/src/commands.cpp:27-37` (`run_dis`);
`vm/kr32/src/container/container.cpp` (`write()`, `put16(bytes, entry+12, static_cast<uint16_t>(symbol.section))`)

**Description.** `run_dis` sets `options.base = 0x00010000` unconditionally instead of
using `container::Image::base`, so disassembling an image linked at another base prints
wrong addresses (today's `krc_image` tool also hard-codes `0x10000`, so the mismatch is
latent). In the container writer, symbol section indices are silently truncated to
uint16 — harmless until a program has more than 65535 sections, at which point symbols
point at the wrong sections with no diagnostic.

**Suggested action.** Use the image's base in `run_dis`; check (or widen) the section
index in `write()`.

---

### KR32-14 — Low — Retired embedded-OS surface still wired into compiled code and tests

**Location:** `vm/kr32/src/adapter/kr32_adapter.cpp:696` (`load_os`), `:966-1028`
(`load_os_machine`, uses `kr32::os::BootInfo`/`write_boot_info`), `:1030`
(`load_os_bytes`), members at `:1156-1163`, `os_mode_` branches at `:308, 542, 586,
603, 615, 635, 652, 757, 765, 830`; `vm/kr32/src/debug/debug.cpp:278` (`Session::load_os`),
`:306` (`Session::load_raw`); `vm/kr32/include/kr32/os/defaults.h`;
`vm/kr32/tools/embed_os/main.cpp`; `vm/kr32/tests/fixtures/os-bios.s`, `os-kernel.s`;
`vm/kr32/tests/unit/test_ui.cpp` (includes `kr32/os/embedded_os.h`, `load_embedded_os`
at `:480-514`)

**Description.** The 2026-12-05 decision (`gaps.md` line 47) retired `os` command,
`dbg os`, `--bios`, `--embedded`, `--kr32-os`, `--kernel`, KERNEL action — and the CLI
indeed has none of them (verified in `app.cpp`). The decision also explicitly keeps
`vm/kr32/kr32os/` and the OS-facing headers in-tree, unbuilt, which is fine. What is
not clearly sanctioned is the *compiled* residue: the adapter's `load_os*`/`os_mode_`
code and `Session::load_os`/`load_raw` have no callers anywhere in the tree (unreachable
code shipped in live targets — the precedent in G-106 was to delete such dead code),
`test_ui.cpp` still exercises the retired OS surface through `embedded_os.h`, the
`os-*.s` fixtures are unused, and `defaults.h` comments still reference the removed
`--os`/`--bios`/`--embedded` options and `KR32OS_BIOS`, which is misleading.

**Suggested action.** Confirm intent with the workstream-A owner: either delete the
adapter/debugger OS paths, fixtures and UI tests (keeping the sanctioned in-tree
headers/`kr32os/`), or mark them clearly as retained-for-future-OS-work; fix the stale
`defaults.h` comments either way.

---

## Checked, no issues found

- `src/core/encoding.cpp`, `src/dis/disassembler.cpp` (bounds-checked fetch loop;
  extension-word detection `((first >> 12) & 1U)` matches `Machine::step`),
  `src/debug/fault_report.cpp` (depth-capped, RAM-bounded unwind),
  `src/vm/memory_bridge.cpp`, `src/vm/display_bridge.cpp`, `src/vm/vm.cpp`,
  `src/entry.cpp`, `src/display.cpp` (frame accessor guards `frame.number == 0` and
  `offset % 4`; screenshot before first FLIP → `HostError`, i.e. the contract's 125
  path; `hash_frame` bounds-checked; `backend_for` throw is caught at `vm_run.cpp:248`).
- Host filesystem sandbox: `resolve()` canonicalisation + authorized-path matching,
  `open()` flag handling, `read_guest_string()` 4096-byte cap — sound.
- Device models: Timer (reload ≥ 1, status ack), Console (peek semantics), Serial
  (pop-on-read, empty → 0xFFFFFFFF), Framebuffer (mode-checked FLIP), Keyboard
  (FIFO + overrun), Terminal (geometry clamp, control-character handling) — all sane.
- `Machine` constants, vector layout, PTE flags, LL/SC word alignment, canonical NaN
  handling; `push32`/`pop32` bounds are effectively enforced by the virtual-access
  layer (failed access leaves `sp_` unchanged).
- CLI surface 2 conformance for kr32: every family option in the contract tables is
  read by `app.cpp` (`--base/--flat/--ram/--max-steps`, trace family, `--stats`,
  `--symbols`, `--break*`, `--watch*`, console/serial/keyboard/display input and
  inputfile variants, `--display*`, `--screenshot`, `--dump`, `--fs-*`, all `dbg`
  options); `--user` correctly absent (kr232-only per §9); no `os`/`--bios`/`--embedded`
  paths remain in the CLI (2026-12-05 retirement honoured); load failures print
  `kr32: <path>: <error>` and exit 2→125 mapping via `HostError`.
- `tools/krc_image`: straightforward, error-checked tool; no issues.
- `input_encoding.cpp`: shift-table encoding matches the kr232 convention (G-020);
  note it emits only type-0 (key-down) events — no key-up ever. The guest event word
  carries a type field (`devices.h:183-192`), so if any guest driver distinguishes
  down/up, synthesized text looks like held keys. Guest expectations are out of scope
  (guest code), flagged here only as a question for the device docs.

## Test coverage gaps

- No test exercises `Host::read`/`write` with a huge `count` (KR32-01) or wrap-around
  addresses.
- No test for byte/halfword MMIO accesses (KR32-02).
- Container negative tests do not cover oversized section counts (KR32-03) or
  out-of-range section addresses (KR32-04); `write()` section-truncation untested
  (KR32-13).
- No CLI test asserts `--display-source text` is rejected (KR32-06) or that invalid
  enums produce status 125.
- No test pins the guest exit status as a whole word for kr32 (KR32-07) — kr232 has
  one (`test_machine.cpp:454`); parity would catch the mask.
- `tests/unit/test_ui.cpp` still drives the retired OS surface (KR32-14), and
  `tests/fixtures/os-bios.s`/`os-kernel.s` are unused leftovers of it.
- Otherwise coverage is broad: 17 unit suites (machine, ISA encoding, FP, matrix,
  privilege, container, graphics, terminal, adapter-display, bulk-memory, fault-report,
  golden vectors, input encoding, text display, guest headers, version) plus
  `app_test` and display fixtures.

## gaps.md cross-references

- No `gaps.md` item was contradicted by this review; nothing listed there is
  re-reported above.
- New observations relevant to **G-212** (uniformity matrix): KR32-06 (enum handling)
  and KR32-07 (exit-code masking) are kr32 drift from family behaviour not currently
  tracked as gap rows.
- **G-208** (ARM64 gate): nothing kr32-specific observed that would affect it; all
  guest-memory arithmetic uses fixed-width types, and the only 32-bit-host sensitivity
  is KR32-03's `size_t` overflow (latent on all current targets).
- **G-021** (kr216 guest stdio deferred) is unrelated to kr32; no kr32 action.
- The 2026-12-05 retirement row (`gaps.md:47`) is the authority for KR32-14's framing.