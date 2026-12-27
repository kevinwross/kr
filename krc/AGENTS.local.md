# AGENTS.local.md

> **Imported pre-merge record (T2/M-37).** This file was imported with the
> compiler component from the pre-merge `krcompiler` repository. Its family
> build guide (`docs/kr-build-instructions.md`), `scripts/gate-clean.ps1`,
> `../kr232/scripts/check-family.ps1`, sibling-checkout mirror commands and
> `implementation.md` instructions describe that layout, not the merged tree.
> For the merged tree use the root [`AGENTS.md`](../AGENTS.md),
> [`README.md`](../README.md), [`scripts/README.md`](../scripts/README.md) and
> [`docs/README.md`](../docs/README.md). See
> [`scripts/README.md`](scripts/README.md) for the audit of the imported gate
> scripts.

Loaded immediately after `AGENTS.md`, and never overwritten by `DevTemplate` sync. This file is the repository's own layer: everything that is true of *this* project and not of every project.

Add entries here rather than editing the managed blocks in `AGENTS.md`; an edit inside a managed block is replaced on the next `--update` and will be lost.

**Keep this file current.** When a condition named here changes — a plan leaves DRAFT, a missing directory is created, a trap stops reproducing — update or delete the entry in the same change. A stale instruction is worse than a missing one: it is believed.

## Family build guide

`docs/kr-build-instructions.md` in this tree is the family build and gate guide:
how the six trees are configured and built, the preset names that exist, the gate
flags, the prefixes they install into, which test images the build generates
rather than tracks, and the clean-build procedure. Read it before configuring a
build or running the family gate; it is the entry point for a session that starts
one, and this file carries only what is specific to this repository.

## Build policy

Three tiers. Run the smallest one the change needs; never run a larger one "to be safe".

**1. Inner loop — per edit and per local commit.** One build: the preset for **the operating system you are working in**, not the other one. On a Windows host that is `windows-msvc-debug`; in WSL or on Linux, `linux-gcc-debug`. **The WSL presets are the Linux row, not the Windows inner loop** — building them while working on Windows means MSVC compiles nothing until the gate, and a `/W4 /WX` failure surfaces commits later, on a change that may not be the cause. While iterating, do not configure or build a release preset, a second compiler, or another host. **A local commit is not a milestone and does not earn a matrix.**

Use the preset form: `cmake --build --preset <preset>`, then `ctest --preset <preset>`. A hand-rolled `cmake -S . -B <dir>` works only because that directory already holds the preset's cache; on a fresh one it silently produces an untyped build with whatever compiler is first on `PATH`.

**A fix batch gets a targeted test selection on the inner loop, not a matrix.** Run the rows the change touches — `ctest --preset <preset> -R <pattern>`, plus the unit binary when the change is in a library it covers — and let the batch's family gate run the full suite once. Re-running the whole suite after every edit spends the day producing evidence the batch already owes; the matrix is tier 2, for a boundary change.

**A change confined to documentation needs no build.** `implementation.md`, `docs/` and `README`-type edits are verified by reading. A change that alters code, a test or a fixture takes the inner loop.

**2. Boundary change — the matrix for this host.** Run the matrix when the change crosses a boundary that can break another configuration: `include/krc/`, `src/ir/`, the target descriptor, the object or symbol format, the ABI, `CMakeLists.txt`, or `CMakePresets.json` — the same categories that require an ADR. Run it **before committing** the change, and before starting further work in that area; a boundary change committed without the matrix is outside the policy. Build and test every configuration this host can reach:

| Host | Configurations |
|---|---|
| Windows | `windows-msvc-debug`, `windows-msvc-release`, plus `linux-gcc-debug`, `linux-gcc-release`, `linux-clang-debug`, `linux-sanitize` in WSL |
| Linux x64 | `linux-gcc-debug`, `linux-gcc-release`, `linux-clang-debug`, `linux-sanitize` |

Run only your host's row. Front-end, backend, runtime and test changes that cross none of those boundaries stay on the inner loop until the gate.

**Build the row concurrently.** Each preset has its own binary directory and they are independent, so launch them as separate background jobs and collect the results rather than running them one after another — four at once on Windows, two on Linux. Never point two presets at one build directory.

**3. Milestone gate — clean builds for this host.** Delete the build directories first; incremental output is not a gate. `scripts/gate-clean.ps1` is this gate as one command: it refuses on a dirty tree or a missing prerequisite before deleting anything, restores the VM copies into `vm/`, deletes the Windows trees and the WSL mirror trees, runs `gate-windows.ps1` and `gate-linux.sh --sanitize`, and prints the `## Gate verification` block (`-Record` appends it; the script never edits `implementation.md` without the flag). Its BitWhiz ARM64 step remains opt-in (`-IncludeArm64`); for the current program Linux x64 (WSL) and ARM64 (BitWhiz) are active for final verification (owner enabled 2026-12-17; see *Host verification policy* below).

**A gate is evidence for a revision, not a tax on every commit.** Run one before a milestone closes, before a tag, and at least once per session. It was previously required before every push, and that cost is measurable: about ten gates in one day, roughly twenty minutes each, and not one of them caught a defect the inner loop or a targeted `ctest -R` had not already surfaced. The configurations are still worth running; running all of them several times an hour is not.

**The milestone gate is not a push step.** A batch of fixes takes one family gate before it is pushed (below); the clean gate is what the push does not pay for. The trade is stated where it is made, in *Commits and pushing*: a revision published between milestone gates has no clean-build evidence of its own.

**The routine row is the four configurations that differ in compiler or instrumentation:** `windows-msvc-debug`, `linux-gcc-debug`, `linux-clang-debug`, `linux-sanitize`. Those are the axes that find things — a second front end, and a memory and undefined-behaviour checker.

**A gate closing a milestone adds the two release builds:** `windows-msvc-release`, `linux-gcc-release`. Their distinct value is a warning-free optimised compile rather than a second opinion on behaviour, so run them build-only unless the milestone changes something the optimiser could miscompile. A Linux host runs two or four rather than six, because `windows-msvc-*` is not reachable there.

**A gate subsumes the matrix.** If the gate is next — because a milestone is closing — skip tier 2 and let the gate's clean builds cover it. Running the configurations incrementally and then deleting them to run the same ones again is twice the work for one answer.

**The gate closes on this host's row, not on every host.** A Windows gate passing says nothing about native Linux or ARM64, and those are expected to need fixing when first built. Do not wait for them, and do not imply they passed.

**Record the gate** in `implementation.md` under a `## Gate verification` heading, one block per gate, most recent first — a line per configuration and an explicit list of what remains unverified:

```
<iso timestamp> — host gate (Windows)
Revision: <short sha the gate covers>

windows-msvc-debug    PASS <n>/<n>
linux-gcc-debug       PASS <n>/<n>
linux-clang-debug     PASS <n>/<n>
linux-sanitize        PASS <n>/<n>
not verified: windows-msvc-release, linux-gcc-release, native Linux x64, Linux ARM64
```

A gate closing a milestone adds the two release rows and drops them from the `not verified` list. Recording four when four ran is correct — the block names what ran, not what exists.

<One paragraph of prose: what the gate covers, why any row's count differs from the others, and anything that disturbed the run — a compiler crash that cleared on rebuild, a KRO CRC mismatch from a stale ctest, a row that had to be re-run. Say whether each was traced.>

**The timestamp is when the gate's builds started**, not when the record is written. Take it from the first build job's start line. `local-datetime` answers "what time is it now", which is the wrong question for a record of something that has already finished — a block stamped 14:45 for a gate that built at 14:41 points at a moment when nothing was built, and the timestamp exists to identify which gate this is.

A record saying "all configurations" or "six configurations" is not a record: name each one. Do not scatter the result into milestone evidence or a running log, and do not round the count.

**Target sources rebuild with the compiler.** `targets/**` and `sysroot/**` are compiled by `krc`, not by the host compiler, so a green host build says nothing about them. After any change under `src/`, rebuild the target artifacts and compare: an artifact that changes when only compiler internals changed is a regression signal — investigate it before committing rather than accepting the new bytes.

## Commits and pushing

**This section authorises local commits without asking, and authorises pushing when the tier the change needed is green and, for a batch that changes compiler code, tests or a gate script, the batch's family gate has passed.**

- Batch local commits rather than committing each change: hold a commit until five functional changes have accumulated, or the change to source and tests passes 180 lines, whichever comes first. Documentation (implementation.md, docs/) does not count toward that total. A batch is committed once the tier it required is green, and the regression tests covering the batch are run before the commit. Local commits need no permission.
- **Before pushing a batch that changes compiler code, tests or a gate script, take exactly one family gate and record it in `implementation.md`.** The family gate is `../kr232/scripts/check-family.ps1`. Linux x64 and ARM64 host gates are active for this program's final verification (owner enabled 2026-12-17; see *Host verification policy*); routine per-push work stays on Windows, while the program closes with all three platforms at one verified tip — a second run is a fact about the batch or the machine, and the record should say which. The gate inspects the working tree, not git, so run it on the tree you intend to publish. Then push when the tier your change needed is green. Documentation alone: no build. Source or test changes: the inner loop for this host, and the matrix when the change crosses a boundary. **The milestone gate is not a push step** — see tier 3 above. The trade is deliberate and worth restating: commits published between milestone gates are verified on the inner loop plus the batch's family gate, so a period with no milestone gate is a period with no clean-build evidence and one host's opinion, and the once-per-session floor is a floor, not a target.
- **Use `scripts/push.ps1` instead of a bare `git push`.** It is the fail-closed form of the rule above: it classifies `upstream..HEAD` plus uncommitted paths, skips the gate only when every path is Markdown, under `docs/` or `.agents/`, or `LICENSE`, runs the family gate on the working tree otherwise, and pushes only after it passes. A missing or failing gate, a mid-merge tree or an unclassifiable range refuses the push with a sentence naming the reason. `-DryRun` prints the decision without running or pushing; `-Base` covers a branch with no upstream and `-Gate` another family layout. It has no force path, and it is a command rather than an installed hook so it changes nothing about a clone that does not use it.
- A tier 2 change runs its matrix before it is committed, and still takes the batch's one family gate before publication; the matrix is additional evidence for the configurations it names, not a substitute for the batch gate. It does not also wait for the milestone gate. If the change touches an ABI, the object format, the symbol format or the target descriptor, prefer the milestone gate anyway — those are the changes a second compiler or a sanitizer is most likely to disagree with.
- **Tidy unpublished history before pushing** if that produces a clearer record — squash fixups, reorder, reword. That rewrites only commits nobody has seen.
- **Never rewrite or force-push anything already pushed.** If CI fails on a pushed commit, fix forward with a new commit.
- One logical change per commit; subject imperative, at most 72 characters.

## Definition of done

- [ ] Builds clean with **no warnings** in **every configuration this host built**: `/W4 /WX` on MSVC, `-Wall -Wextra -Wpedantic -Werror` on GCC/Clang (plan §15.4).
- [ ] `ctest --preset <host-debug>` is green, and so is the test run for every other configuration this host built.
- [ ] The deterministic-output check passes: the same inputs built twice compare byte-for-byte (§15.6).
- [ ] A release unpacks and runs: `pwsh -File scripts/verify-release.ps1` packages twice, compares the archives, unpacks one, compiles and links a fixture with the packaged headers and sysroot, and executes the image in a kr32 VM (exit 7). The release row of `scripts/gate-windows.ps1` runs this with `-SkipBuild` after its own release build and suite, so the gate gets the archive check without a second build or suite.
- [ ] `docs/` and `implementation.md` are updated in the same change — every merged change updates the implementation log (§15.7).
- [ ] An ADR under `docs/decisions/` exists when the change touches ABI, object format, symbol format, target description, or IR.
- [ ] An Appendix A entry exists when a `D-xxx` decision changes.
- [ ] No external runtime dependency added; doctest is the only vendored test dependency.
- [ ] No secrets, debug output, or unrelated edits in the diff.

## Platform targets

<!-- Generated by `sync.mjs --targets=...`; regenerated on `--update`. The Notes column is
     yours and is preserved. The universal portability rules in AGENTS.md apply whether or
     not anything is listed here. -->
<!-- project:targets:start — generated from .dev-template.json targets; edit the Notes column, not the rows -->
| Target | Architecture | Verified by | Notes (yours — preserved on update) |
|---|---|---|---|
| Windows | x64 | <windows-latest in CI, or name the dev machines> | MSVC 19.51 Debug/Release on the local dev machine. No CI workflow is configured (removed 2026-11-23), so the Windows rows are local only. |
| Linux | x64 | <ubuntu-latest in CI> | WSL 2, Ubuntu 26.04.1 LTS. GCC 15.2 and Clang 21.1.8, Debug/Release and ASan/UBSan: all four Linux presets are built and tested here. Clang's ASan/UBSan runtimes come from `libclang-rt-21-dev`, a separate package from `clang`. |
| Linux (Raspberry Pi) | ARM64 | **Verified 2026-12-15 at `b879bed`/`15dec44`; future ARM64 builds are deferred by owner for now** while smaller target projects are underway. Machines are available again; do not schedule new ARM64 builds until the deferral is lifted. Evidence: `krc/implementation.md` Gate verification. | Bitsmack (Pi 5, GCC 14.2.0 / Clang 19.1.7) passed all four gates at `b879bed` (gcc-debug/clang-debug 1403/1403, sanitize 1401/1401, gcc-release 1403/1403) and release at `15dec44` (1403/1403). Bitscratch (Pi 4, GCC 12.2.0 / Clang 14.0.6) passed debug 1403/1403 and built sanitize cleanly at `b879bed`, and passed release 1403/1403 at `15dec44`; its `b879bed` release failed on GCC 12 `-O3 -Werror=restrict` and was fixed in `15dec44`. The old BitWhiz `check-arm64.ps1` automation and `scripts/gate-clean.ps1 -IncludeArm64` step remain opt-in. `vm/` holds the arm64 VM copies outside `build/`; their hashes are in `implementation.md`. |

Target-specific notes:

- **Windows:**
  - Long paths beyond 260 characters fail unless long-path support is enabled.
  - Use the language path API even though Windows accepts `/`; the tool that rejects a slash is usually native, not the runtime.
- **Linux:**
  - Filename case is significant here. An import that mismatches on-disk case resolves on Windows and fails here.
- **Linux (Raspberry Pi):**
  - Confirm every native dependency has a prebuilt artifact for ARM64, or document the build-from-source requirement.
  - Do not assume word size, byte order, or the presence of SIMD.
  - No hosted runner here by default: record the machine and the last verified revision, and keep it current.
<!-- project:targets:end -->

**Host, not VM.** This table is where the toolchain is *built and tested*. The compiler's output targets are KR32, KR16, KR216, and KR232, with KR64 a profile only — they are not host platforms and do not belong here. ARM64 host CI is deliberately deferred (§15.4); the compiler must nevertheless stay portable C++20, so do not introduce host-specific code without an ADR.

## Architecture boundaries

Dependencies flow one way: **front end → IRGen → IR → backend → assembler → linker**, with shared services (diagnostics, source manager, target profiles) available to all and depending on none of them.

- `src/frontend/` — preprocessor, lexer, parser, Sema. Must not depend on any backend, linker, or runtime code.
- `src/irgen/` — lowers the C and C++ AST to IR. Depends on the front end and IR, never on a backend.
- `src/ir/` — typed SSA, validation, and target-independent passes (mem2reg, inlining). Must not depend on a specific target; target-specific choices belong in `src/backend/` and the target descriptor.
- `src/backend/` — machine IR and CFG, instruction selection, register allocation, frames, peepholes, asm printing, per-target descriptors. Depends on IR, never the reverse.
- `src/asm/` — per-target assemblers and encoders, and the KRO object writer.
- `src/linker/` — the linker library: objects, archives, relocations, and the per-target image writers.
- `src/debug/` — the KDBG writer, reader, and dumper.
- `src/image/` — readers for a target's container format that the compiler shares (the kr232 `K2` section reader).
- `src/target/` — target profiles, the image-extension table, and sysroot `bits` generation.
- `src/toolchain/` — the in-process `krc::toolchain` facade that `krc` and `krld` both consume.
- `src/tools/` — the `krc` and `krld` entry points and the fixture and sysroot-bit generators.
- `targets/` — target sources compiled by `krc`: `common/runtime/`, `kr32/runtime/`, `kr16/runtime/`, `kr216/runtime/`, `kr232/runtime/`. Never built by the host compiler.
- `sysroot/` — target headers and prebuilt libraries. Read by `krc`; never host-compiled.
- `include/krc/` — the public surface. Keep it minimal; internal headers stay under `src/`.
- One compiler driver: `krc` orchestrates, including its `krc image` link subcommand; `krld` remains a standalone binary. Do not add a third entry point.

## Environment assumptions

- **Preferred shell: Developer PowerShell for VS 18.** It puts every MSVC tool on `PATH` — `cl.exe`, `link.exe`, `lib.exe`, the Windows SDK tools, and the CMake and Ninja that ship with Visual Studio — so it is the shell to use for any Windows build. The install is `C:\Program Files\Microsoft Visual Studio\18\Community`; a plain `pwsh` session has none of these tools. In a confined session the launch script itself cannot start: it calls `vswhere.exe`, the sandbox denies that pipe, and it falls back to reporting that it could not start — the same limitation the doctor has (next bullet).
- **Doctor:** `pwsh -File .agents/doctor.msvc.ps1` reports whether this machine can build with MSVC, and exits 2 naming each component that is missing. Run it from Developer PowerShell for VS 18 before a host gate, and whenever a build cannot find its compiler. No doctor exists for WSL yet; there, configuring `linux-gcc-debug` is the check. Resolved toolchains and their verification dates live in the Platform targets table above — do not restate them here. **In a confined session the doctor cannot answer:** it captures `vswhere.exe` output, the sandbox denies that pipe, and it then reports MSVC and CMake missing on a machine that builds. Treat that failure as inconclusive and fall back to the configure step, which either resolves the compiler or does not.
- **The merged tree builds its own VMs.** The root points `KRC_KR32_VM`, `KRC_KR216_VM` and `KRC_KR232_VM` at the in-tree `kr32`/`kr216`/`kr232` targets as generator expressions before the compiler configures, so there is no binary copy to maintain and no fallback path; a VM component present in the tree but not built fails the configure.
- CMake 3.25 or newer; C++20; no external runtime dependencies.
- The Linux presets use the Ninja generator, so `ninja` must exist on the Linux host. A WSL image may ship without it; configuring `linux-gcc-debug` then fails on the missing generator, which is a provisioning gap rather than a broken preset.
- MSVC on Windows and GCC/Clang on Linux, both with warnings as errors. Sanitizers (ASan/UBSan) are configured on Linux only.
- GCC 15 in this WSL image segfaults while garbage-collecting its own trees, which surfaces as `internal compiler error: Segmentation fault` inside standard headers. It is intermittent and hits different files, so build the Linux rows with `ulimit -s unlimited` and at most `-j8`, and rebuild once when it happens before treating a build as failed. With all four presets running at once it also fails on small files, so run the four Linux presets one at a time.
- Run the gate rows one at a time on this machine, and run each row's test suite with nothing else building. With four rows running at once, `ctest` reads the staged `libkrcrt.kro` while another job is rebuilding it, which surfaces as `krld: KRO CRC mismatch` in a single link test that passes on its own; the concurrency the build policy asks for assumes headroom this machine does not have.
- doctest is vendored for tests — do not replace it with a fetched framework.
- The executed tests run a linked image under a VM and check its exit status and, where it is meaningful, its output, which a link-only test cannot do. The binaries are the in-tree VM targets; the kr232 round-trip rows run `kr232 dis`, so no separate disassembler variable exists.
- Current state lives in `../migration.md`; read it before starting work. Do not restate it here.
- The superseded repositories are frozen reference only: this tree neither builds nor reads them, and `krc` is the only compiler.

## Known traps

- **The suite runs in parallel at `jobs: 8`; keep every row's output path unique.** Measured on this 32-core host on 2026-12-01: `windows-msvc-debug` 1229/1229, 496 s serial, 5/5 green at `-j 8` (87–88 s) and 5/5 at `-j 16` (62 s); `windows-msvc-release` 1229/1229, 146 s serial, 3/3 at `-j 8` (27 s) and 3/3 at `-j 16` (21 s); all four Linux presets 877/877, 5/5 at `-j 8` (17 s gcc-debug, 6 s gcc-release, 18 s clang-debug, 72 s sanitize). The presets pin **8**, not 16: the Linux presets also run on the 4-core ARM64 host and the family gate overlaps rows, so 8 keeps headroom and still gives about 5.4–5.7x on this host. The setting is safe only because the shared write path was removed. With `"execution": { "jobs": 4 }` the suite failed tests nondeterministically: four failures across five parallel runs, a different test each time, and no failure in any serial run of the same build. The mechanism is a shared write path, not the compiler and not the VM: ctest rows write fixed filenames into `build/<preset>/stage/tests`, so two rows that name the same file remove and rewrite each other's output. That class is proven at HEAD `6ba4632` and fixed in this tree: `krc_determinism_balanced_tree` and `krc_determinism_balanced_tree_o1` both wrote `determinism_balanced_tree1.kro`/`2.kro` (5 of 5 full-suite `-j8` runs failed on the pair; after the two output stems became per-row, 10 of 10 passed), and `krc_link_static_local`/`krc_link_static_local_object` shared one output path (fixed the same way). The Nov-19 executed-row instance is of this class but its output was lost, so it is unreproduced rather than closed; the duplicate-path audit is the guard, and it must be re-run when a row is added. Do not give two rows the same `-DOUTPUT`/`-DOUT1`/`-DOUT2`/`-DWORK` path. Build parallelism is a separate setting and is unaffected. Recorded in `implementation.md`, `2026-11-19T00:45:40`, `2026-11-30T09:20:00` and `2026-12-01T00:11:57`.
- **Do not run two rows' test suites at the same time.** The preset's `jobs: 8` bounds the tests *inside* one row; it does not stop two rows' `ctest` processes overlapping, and rows that execute images launch the same `vm/` binaries. A Windows row running while a Linux row's suite ran in the background produced one failed executed test in 889 that passed on an immediate re-run — the same signature as the `jobs: 4` flake. Run a row's build and test to completion before starting the next row's tests. Parallelism above one inside a row is measured; overlapping rows at any `jobs` value is not, and stays forbidden. Recorded in `implementation.md`, `2026-11-19T06:35:30`.
- **`AGENTS.local.md` is an instruction file, not a log.** Update it when a rule it states becomes false; never record progress, status, or milestone state here — that belongs in `implementation.md`. This file was rewritten with milestone state in 117 of 135 commits, so the rules governing the work changed almost every commit and nothing reviewed those changes.
- **The plan is approved (2026-11-09).** Implement under §18.2; `implementation.md` is the live tracker. A `D-xxx` change needs an Appendix A entry; ABI, object, symbol, target, or IR changes also need an ADR under `docs/decisions/`.
- **"Target" is two words here.** Host platforms (Windows, Linux) versus VM targets (KR32, KR16). Confusing them produces wrong CI matrices, wrong ABI assumptions, and target-descriptor code checked into the front end.
- **Warnings-as-errors cuts both ways.** A change verified only on MSVC can fail the Linux build on `-Wpedantic`, and vice versa. When a warning appears, fix the code; do not add a pragma, and do not narrow the warning set.
- **A transitive include hides a missing header, and MSVC is the one that supplies it.** `706109b` called `std::strlen` with no `<cstring>`: MSVC compiled it, GCC and Clang both refused, and the tree was unbuildable on Linux until `37d60e2` — while the MSVC inner loop and all 821 tests were green. Warnings-as-errors cannot catch this, because the failure is a missing declaration rather than a diagnostic. **A change that adds a standard-library call or includes a new header must be built by a second compiler before it is pushed** — `cmake --build --preset linux-clang-debug` from Windows, or `linux-gcc-debug` in WSL — even though it crosses none of the boundaries the matrix names. This is the one case where the inner loop is not sufficient evidence on its own.
- **Do not delete `build/<preset>/stage/` on its own.** It holds `stage/tests/`, which nothing recreates, so every link test fails with `cannot open object output ...\stage\tests\...kro` — a message that names the output file rather than the missing directory, and 740 tests fail at once. A gate deletes the whole build directory and configures, which recreates it; a bare removal of `stage` does not. The same cause produces `krc -c failed with no such file or directory` when `cmake -P cmake/LinkRuntime.cmake` is invoked by hand.
- **Determinism is byte-exact.** Sorted symbols, stable section order, no timestamps, build-root remapping (§15.6). A new field in an object, symbol table, or IR dump can silently break the double-build comparison — run it, do not assume it.
- **Every merged change updates `implementation.md` and the owning doc.** The plan names it as the live tracker; a change without the log update is incomplete.
- **ABI, object, symbol, target and IR changes need an ADR first.** Not a note in the commit message — a file under `docs/decisions/`.
- **`D-xxx` identifiers are stable.** A changed decision takes an Appendix A entry; renumbering or deleting a decision breaks every reference that cites it.
- **The compiler is one program with many outputs** (`-c` object, `-S` assembly, `-o` linked image). Do not grow a second driver to handle a case; extend `krc`.
- **No CI workflow is configured.** The GitHub Actions workflow was removed on 2026-11-23 (`e3bed04`), so every gate is a local run and nothing pushes on a schedule. A golden or differential test that passes locally on one host proves nothing about the other; report which toolchain you ran.

## Host verification policy (2026-12-17)

**Linux x64 (WSL on this host) and ARM64 (BitWhiz) are enabled for the current
program's verification.** Windows x64 remains the inner loop; the program closes
with the Windows Debug/Release gate, the four Linux x64 rows on WSL, and the four
ARM64 rows on BitWhiz at one verified tip. Linux x64 runs through the ext4 mirror
(`~/mirrors/kr`) using `scripts/gate-linux.sh` / `scripts/gate-x64.sh`.
BitWhiz (Pi 5, aarch64, 4 cores, GCC 14.2.0, Clang 19.1.7) runs concurrently and
independently: never serialize Windows or Linux work on it, and report its result
when it lands. The earlier deferral (2026-12-15) is lifted for this program.

Historical evidence before the re-enable:
- **x64 at `41bf64f`:** Windows Debug/Release 1405/1405; Linux x64 all four rows
  passed (gcc-debug 1405/1405, clang-debug 1405/1405, sanitize 1403/1403,
  gcc-release 1405/1405).
- **ARM64 at `b879bed`/`15dec44`:** Bitsmack four rows at `b879bed` (gcc-debug,
  clang-debug, sanitize, gcc-release) and release at `15dec44`; Bitscratch debug
  and release at `b879bed`/`15dec44`.
- **Baseline at `6408e43`:** Linux x64 failed to build on two Linux-only
  `-Werror` findings (parser unused `base_record`, four `const std::string` range
  loops), fixed in `3fa663c`/`545d3f2`; BitWhiz baseline failed on the same
  warnings and its build-only pass at `545d3f2` was clean. Linux x64 at `545d3f2`
  passed all four rows (1584 default / 1582 sanitize).
- **Current program final evidence** at the verified tip is recorded in the
  `## Gate verification` block of `krc/implementation.md` (Linux x64 rows at
  1685/1683; ARM64 rows at 1682/1680, run on BitWhiz).

The two-machine milestone split (Bitsmack full rows; Bitscratch debug/release and
sanitize build) remains an option when ARM64 needs independent cross-checking.
## WSL builds

**Linux x64 is active for the current program's verification** (2026-12-17); run the four rows from the ext4 mirror and record the evidence in `krc/implementation.md`.

A WSL build runs on an ext4 mirror, never on `/mnt/c`. A build under the mount carries
mount paths in its debug data and its file timestamps are too coarse for incremental
work, so the mirror is refreshed with the family tool and the gate runs from there:

    sh ../krcompiler/scripts/kr-mirror.sh krcompiler
    cd ~/mirrors/krcompiler && bash scripts/gate-linux.sh

A gate that supports it does this itself when it is started from a `/mnt/c` path: it
prints the mirror it used and re-executes there, and `--in-place` opts out for the
rare case where a mount build is intended. Editing happens on Windows; the mirror is
disposable and is never committed.

## Two-host ARM64 split (2026-12-18)

ARM64 now has two Pi 5 builders: **BitWhiz** (16 GB RAM, 512 GB NVMe root;
sanitize-only in the split) and **Bitsplit** (4 GB RAM, 512 GB NVMe root since 2026-12-18; old eMMC present;
gcc-debug, clang-debug and gcc-release in the split). Both run the same four presets when
needed; the recommended allocation puts the CPU/RAM-heavy `linux-sanitize` on
BitWhiz and the three faster rows on Bitsplit, concurrently. BOINC/Einstein@Home
on Bitsplit is left untouched — its own >50%-load suspend rule yields within
~15 s and it uses ~2.8% of CPU; it briefly resumes in low-load gaps. Bitsplit is
~3% slower than BitWhiz per row (eMMC/4 GB) and passed all three rows at
`cc1568b`; MemAvailable min 1.04 GB, no OOM, `throttled=0x0`. Projected
concurrent split window at `cc1568b`: **5,078 s** vs **7,883 s** single-host
(−35.6%); the first validated split was sequential because an external power
outage forced a sanitize rerun, so the concurrent wall-clock saving is projected,
not yet directly observed. Evidence in `Arm64-readme.md` and
`krc/implementation.md`.
