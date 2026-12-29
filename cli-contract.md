# `krcm` CLI contract and application driver — surface 2

**Status:** approved by the owner 2026-12-01. Nothing implemented; surface 2 is adopted per
VM in P2. This document is
the artifact the migration plan defers to: it defines the command line the **three**
machines will have — kr32, kr216, kr232 — and the `krcm::app` interface that owns `main()`.
It supersedes surface 1 (`krcm/docs/vm-cli.md` after the move, ADR 0074) rather than extending it, because
there is **no backward compatibility to preserve**.

**kr16 is out of scope** (owner decision, 2026-12-01): it is not imported, not built by this
tree, and not part of this contract.

Read alongside [`migration.md`](migration.md) §4.3 (the decision) and §6 (the migration's
CLI section). **The option table is the target, not the current capability:** every VM is to
accept every family option (P9), and each cell a machine cannot honour yet is a numbered gap
in [`gaps.md`](gaps.md).

---

## 1. Principles

| # | Principle |
|---|---|
| P1 | **One name per concept family-wide.** A name may be declared by a subset of VMs; the parser names the VMs that do declare it. If two VMs disagree about what a name means, that name is wrong, not per-VM. |
| P2 | **The executable names the machine.** No `--krNN.` prefixes. |
| P3 | **No aliases, no deprecations, no compatibility switches.** Old spellings are deleted; only test rows are patched. |
| P4 | **A flag is a flag; a value is typed.** `address`, `count`, `size`, `path`, `text`, `enum` — validated once, strictly, by the parser. |
| P5 | **Consolidate only when two names mean the same thing.** Renaming for taste is out; merging a duplicate concept (two VMs' names for one behaviour) is in. |
| P6 | **What the guest reads is separate from how the host presents.** Surface 1 got this right (`--display-input` queues bytes; `--display` presents). Keep the split. |
| P7 | **Observation is opt-in and uniform.** Traces, stats, dumps, screenshots are switches; the driver frames the output, the VM supplies the content. |
| P8 | **Verbs are commands.** `<vm> <command> [options] [-- args]`. Common commands on every VM, per-VM commands where the machine needs them. |
| P9 | **The common table is complete.** Every VM accepts every family option. Each cell is implemented, a numbered gap, or structurally not applicable (a named rejection). A family option is never "unknown"; unknown means typo. |

A control earns a place if it changes the guest run (load, execution, devices, budget) or how
that run is presented/observed, and cannot be derived from the image or fixed at build time.
Toolchain properties (target, sysroot, optimisation) are `krc`'s, not the VM's.

---

## 2. Grammar

```
<vm> <command> [<image>] [options] [-- guest args]
```

- `<vm>` is `kr32`, `kr216` or `kr232`. There is no single multi-VM binary.
- A machine's `--help` page prints the executable's name in place of `<vm>` in the usage line.
- `<command>` is required. Defaulting to `vm` when the first word is not a command makes
  `kr32 hello.kr32` and `kr32 vm hello.kr32` both valid, and then every future command name
  is a breaking change.
- Options any order after the command; `--` ends option parsing and every following word
  goes to the guest unchanged.
- `-h`/`--help`, `--version`, `--dump-schema` are handled by the driver before the VM is
  configured, so they work even when the VM would fail to initialise.
- Diagnostics are one line, start with `<vm>: `, and come from one formatter in `krcm`:

| Case | Text |
|---|---|
| unknown option | `kr232: unknown option '--dump-schema2'; did you mean '--dump-schema'?` |
| gap | `kr32: '--display' is not implemented on this machine (G-002)` |
| structurally n/a | `kr216: '--ram' is not applicable; kr216 memory is fixed by its image` |
| invalid value | `kr32: invalid value for '--fs-quota': '5MM' (one suffix allowed)` |
| missing value | `kr216: option '--screenshot' needs a value (<path>)` |

---

## 3. Commands

| Command | VMs | Arguments | Purpose | Replaces |
|---|---|---|---|---|
| `vm` | all three | `<image>` | run an image | `krNN vm` / `run` |
| `dis` | all three | `<image>` | disassemble, no execution | kr32 `dis`, `kr232-dis`, `kr216-dis` executables |
| `size` | all three | `<image>` | section table: name, address, size, alignment, entry, base | kr32 `size`; new for the other two |
| `dbg` | all three | `[<image>]` | open the debugger on an image; `--load <source>` builds and debugs a source | krdbg's separate demo binary as the only host |

`dis` and `size` becoming commands deletes two shipped executables (`kr232-dis.exe`,
`kr216-dis`). The compiler's round-trip rows run `kr232 dis`, so no separate
disassembler variable exists.

There is **no `shell` command** (decided 2026-12-01): a REPL over the command table is a
surface nobody asked for, and in a shared driver it would become a generic line editor with
its own terminal handling and tests. kr32 loses its `shell` verb with the rest of its
front end.

---

## 4. The option set

### 4.0 Support model

Every VM parses the whole family table. Each option × VM cell is one of:

| State | Meaning | What the caller sees |
|---|---|---|
| implemented | the VM honours it | normal behaviour |
| gap `G-nnn` | the grammar accepts it, the machine cannot honour it yet | one named line, status 125: `kr32: '--display' is not implemented on this machine (G-002)` |
| n/a | the machine has no such concept and never will | one named line: `kr216: '--ram' is not applicable; …` |

[`gaps.md`](gaps.md) is the worklist: every gap cell is an item, and closing one turns it
into implemented. In the tables below `✓` = implemented, `—` = not implemented today; the
register says whether a `—` is a planned gap or structurally n/a. Defaults and per-VM support
are printed by `--help` and published by `--dump-schema`.

### 4.1 Load (command: `vm`)

| Option | Kind | Default | kr32 | kr216 | kr232 | Replaces |
|---|---|---|---|---|---|---|
| `<image>` | path | required | ✓ | ✓ | ✓ | — |
| `--base <addr>` | address | per-VM (`0x10000`, none, `0`) | ✓ | — | ✓ | `--base` |
| `--flat` | flag | off | ✓ | — | ✓ | — |
| `--user <path>` | path | none | — | — | ✓ | `--user` |
| `--ram <bytes>` | size (K/M/G) | 128 MiB | ✓ | — | — | `--ram-size` |

`--base` stays per-VM because it is a loader contract: kr32 `0x10000`, kr232 `0` = "read the
entry from `0x100`", kr216 images are self-addressed and declare neither `--base` nor
`--flat`. `--flat` is new for kr32/kr232: it forces a raw image where the loader would
otherwise accept a container.

### 4.2 Execution (command: `vm`, `os`)

| Option | Kind | Default | kr32 | kr216 | kr232 | Replaces |
|---|---|---|---|---|---|---|
| `--max-steps <n>` | count | `0` (no limit) | ✓ | ✓ | ✓ | `--max-steps` |
| `--trace` | flag | off | ✓ | ✓ | ✓ | `--trace` |
| `--trace-tail` | flag | off | ✓ | ✓ | — | `--trace-tail` |
| `--trace-leave` | flag | off | ✓ | ✓ | — | `--trace-leave` |
| `--trace-sp` | flag | off | ✓ | ✓ | — | `--trace-sp` |
| `--trace-fault` | flag | off | ✓ | ✓ | — | `--trace-fault` |
| `--stats` | flag | off | ✓ | ✓ | ✓ | `--stats` |
| `--symbols <path>` | path | none | ✓ | ✓ | ✓ | `--symbols` |

`--max-steps` counts instructions on all three remaining machines, so the unit is finally
uniform. Real-time pacing does not exist in surface 2: the option was withdrawn with kr16.

### 4.3 Debug instruments (command: `vm`, `os`)

| Option | Kind | Default | all three | Replaces |
|---|---|---|---|---|
| `--break <addr>` | address | none | ✓ | `--break` |
| `--break-max <n>` | count | `1` | ✓ | `--break-max` |
| `--watch <addr>` | address | none | ✓ | `--watch` |
| `--watch-page <addr>` | address | none | ✓ | `--watch-page` |
| `--watch-fp` | flag | off | ✓ | `--watch-fp` |

The line format stays per-VM (existing rows assert it); the driver guarantees the stream
(stdout) and that output stops with the run.

### 4.4 Input devices (command: `vm`, `os`)

| Option | Kind | kr32 | kr216 | kr232 | Device |
|---|---|---|---|---|---|
| `--console` | flag | ✓ | ✓ | ✓ | stdin/stdout become the console; stop at EOF |
| `--console-input <text>` | text | ✓ | ✓ | ✓ | console bytes |
| `--console-inputfile <path>` | path | ✓ | ✓ | ✓ | console bytes from a file |
| `--serial-input <text>` | text | ✓ | n/a | n/a | serial tty (a **different device** from the console on kr32) |
| `--serial-inputfile <path>` | path | ✓ | n/a | n/a | as above |
| `--display-input <text>` | text | ✓ | ✓ | ✓ | display line editor (kr32: keyboard events) |
| `--display-inputfile <path>` | path | ✓ | ✓ | ✓ | as above |
| `--keyboard-input <text>` | text | ✓ | n/a | ✓ | keyboard events |
| `--keyboard-inputfile <path>` | path | ✓ | n/a | ✓ | as above |

On kr32 the terminal paints the framebuffer, so `--display-input` text is delivered to the keyboard
device as events (the same text-to-event convention as `--keyboard-input`); there is no separate
line editor. The other two machines drive their line editor.
`--serial-input` is not merged into the console: kr32 has `ConsoleDevice` and `SerialDevice`
as separate devices (`include/kr32/core/devices.h:122,138`). kr216's line editor is the
display device; it declares no keyboard device.

### 4.5 Presentation (command: `vm`, `os`)

| Option | Kind | Default | kr32 | kr216 | kr232 | Replaces |
|---|---|---|---|---|---|---|
| `--display [auto\|window\|null]` | enum | `window` | ✓ | ✓ | ✓ | `--display` |
| `--display-source [auto\|framebuffer\|text]` | enum | `auto` | ✓ (`auto`, `framebuffer`) | n/a (text only) | ✓ | `--display-source` |
| `--display-font-scale <count>` | count (percent) | `130` | ✓ | ✓ | ✓ | — |
| `--screenshot <path>` | path | none | ✓ | ✓ | ✓ | `--screenshot` |

`--display-font-scale` sizes a text-display presentation in percent, 50-200, with the
debugger DISPLAY terminal's default of 130. It composes the text grid at a scaled
cell (130% is 10x21 pixels) and opens/keeps a text window at the grid's natural
size; a committed framebuffer is presented at its own size and is not scaled. A
value outside 50-200 is a named usage error (status 125), not a silent clamp. A
text window resizes in whole cells: an unlocked grid follows a user drag (the guest
observes the new `INFO` geometry), a guest-locked grid disables the resize and
snaps the window back to its locked natural size.

All three machines present through `krcm::presenter`. A `--screenshot` taken before the first FLIP
is the family host error (125). kr32 presents a framebuffer and accepts `--display-source
auto|framebuffer`; kr216 presents text only and declares no `--display-source`.

### 4.6 Observation (command: `vm`, `dis`)

| Option | Kind | Values | kr32 | kr216 | kr232 | Replaces |
|---|---|---|---|---|---|---|
| `--dump <kind>` (repeatable) | enum | `display`, `disassembly`, `frame-hash` | ✓ (`display`, `disassembly`, `frame-hash`) | ✓ (`display`, `disassembly`) | ✓ (`display`, `disassembly`, `frame-hash`) | `--display-dump`, `--dump-disassembly`, `--transcript`, `--frame-hash` |

`--dump display` prints the terminal grid as a `transcript:`. `--dump frame-hash` prints `frame <16 hex>` on every stop
path, the same FNV-1a field as kr232.
One concept — "print something observable at the end" — was four names, and two of them
(`--display-dump` on kr216, `--transcript` on kr232) were the **same** thing on different
VMs. They become `--dump display`. Values a VM does not implement are rejected like any
other unsupported value.

### 4.7 Filesystem (command: `vm`, `os`)

| Option | Kind | Default | kr32 | kr216 | kr232 | Replaces |
|---|---|---|---|---|---|---|
| `--fs-root <path>` | path | `.` | ✓ | ✓ | ✓ | `--fs-root` |
| `--fs-quota <bytes>` | size (K/M/G) | 1 MiB | ✓ | ✓ | ✓ | `--quota` |
| `--fs-read-only` | flag | off | ✓ | ✓ | ✓ | `--read-only` |
| `--fs-disable` | flag | off | — | — | — | kr16-only concept, retired |

Four names for two concepts on the old trees (`--read-only`/`--quota` on kr32,
`--fs-readonly`/`--fs-quota` on kr16) are two concepts, so they get two names each, once.

`--fs-*` is **required capability work**, not n/a. kr216 now has the sandboxed host filesystem
behind SYS 35–39 with kr32's containment/quota/read-only semantics; its guest stdio is
deliberately deferred because the 64 KiB address space may not fit it (kr216-isa.md §13.1).
kr232 has the block device at `0xFFF01000` page 1 and the same sandbox behind SYS 35–39 and 52–57.

### 4.8 Debugger (command: `dbg`)

| Option | Kind | Default | kr32 | kr216 | kr232 | Replaces |
|---|---|---|---|---|---|---|
| `--load <path>` | path | none | yes | yes | yes | krdbg `--load` |
| `--toolchain <dir>` | path | none | yes | yes | yes | krdbg `--toolchain` |
| `--source-root <dir>` | path | collection/prefix root | yes | yes | yes | krdbg `--source-root` |
| `--break-line <n>` | count | none | yes | yes | yes | krdbg `--break-line` |
| `--run <n>` | count | none | yes | yes | yes | krdbg `--run` |
| `--frames <n>` | count | none | yes | yes | yes | krdbg `--frames` |
| `--headless` | flag | off | yes | yes | yes | krdbg `--headless` |
| `--no-stop-at-main` | flag | off | yes | yes | yes | krdbg `--no-stop-at-main` |
| `--print-status` | flag | off | yes | yes | yes | krdbg `--print-status` |
| `--dap` | flag | off | yes | yes | yes | krdbg `--dap` |
| `--http <port>` | count | none | yes | yes | yes | krdbg `--http` (0 = ephemeral) |
| `--no-viewer` | flag | off | yes | yes | yes | krdbg `--no-viewer` (with `--http`) |
| `--http-allow-writes` | flag | off | yes | yes | yes | krdbg `--http-allow-writes` |

`--dap` serves the Debug Adapter Protocol on stdio (`debugger/docs/dap.md`) and
owns stdout: no window opens and the stream is pure protocol, with diagnostics on
stderr. It is accepted by all three VMs (`<vm> dbg --dap`). The endpoint is the
same server the `krdbg_demo --dap` harness and the `krdbg_dap_kr32` /
`krdbg_dap_kr232` CTest rows drive, and the shipped spelling has one row per VM
(`krdbg_dap_kr32_vm`, `krdbg_dap_kr216_vm`, `krdbg_dap_kr232_vm`) covering
initialize, launch or attach, a line breakpoint, stack/scopes/variables,
evaluate, source, a step and disconnect. There is no TCP listener and no port
option.

`--http <port>` serves the loopback HTTP debug API (`debugger/docs/http-debug-api.md`)
instead of opening the debugger UI. It binds only `127.0.0.1` (port 0 asks for a
free port), requires a bearer token from `KRDBG_HTTP_TOKEN` or a generated token
printed in the ready line, and is mutually exclusive with `--dap`. It is accepted
by all three VMs and by `krdbg_demo`. The normal HTTP mode shows only the passive
output-only display/framebuffer viewer; `--no-viewer` suppresses it, and
`--http-allow-writes` enables memory writes. DAP stdio remains unchanged.

The debugger is **inside the VM executable**: the VM hosts the same krdbg surface and
window the standalone demo used, with its own adapter linked. Without `--toolchain` the
VM looks for the toolchain beside its own executable (the canonical `bin/` or `bin/debug/`
collection, or an installed prefix). The default `--source-root` is the
collection/prefix root owning the executable (`<repo>/bin`, `<repo>/bin/debug`, or
an installed prefix), which is also where the LOAD dialog starts; a tree-built
`krdbg_demo` defaults to the checkout root. The help and schema print
`--source-root` as `default: collection/prefix root`. `dbg` is a session, so it also parses the family
execution and presentation options (`--display`, `--screenshot`, `--max-steps`,
`--fs-*`, …), but they are not forwarded to the embedded debugger and have no
effect on a debug session; the options above are the session controls. `--headless`
renders and exits, which is how the automated rows drive the same host as the
window.

### 4.9 Process and introspection (every command)

| Option | Kind | Notes |
|---|---|---|
| `-h`, `--help` | flag | command-aware: `kr32 help vm`, `kr32 vm --help` |
| `--version` | flag | `krvm surface 2 (schema 2)` + `<vm> <version>` |
| `--dump-schema` | flag | the whole family document, byte-identical from any VM |

### 4.10 Deleted names

| Deleted | Because |
|---|---|
| all surface-1 deprecated aliases | no compatibility (P3) |
| `--krNN.*` prefix (30 extensions) | P2; the concepts keep their names |
| `--quiet` | it only suppressed deprecation warnings, which no longer exist |
| `--exit-policy` | one policy now (§5) |
| `--input`, `--inputfile` | the per-device names cover all meanings |
| kr32 OS/BIOS command and options | the embedded images and loaders were retired; `kr32os/` remains source for future work |
| `--arg` | guest arguments go after `--` |
| `--ram-size` | `--ram` |
| `--read-only`, `--quota` | `--fs-read-only`, `--fs-quota` |
| `--display-dump`, `--dump-disassembly`, `--transcript`, `--frame-hash` | `--dump` |
| `--user` under a prefix | it is plain `--user` now |
| everything kr16-only | out of scope with the machine |

---

## 5. Process behaviour

| Condition | Status |
|---|---|
| guest exited normally | the guest's own status, verbatim |
| `--max-steps` exhausted | 124 |
| unhandled trap | 126 |
| host error: usage, unreadable image/symbols/screenshot path, failed load or init | 125 |

One policy, no switch. A `dbg` session adds its own mapping: the window closed by the
user or `--frames` reached exits 0; an unreadable image, failed build or failed load
exits 125; the guest's own status is not the debug session's status. The collision is documented: a guest that exits 124, 125 or 126 is
indistinguishable from the corresponding host stop.

Output: results and observations on stdout; diagnostics on stderr. `--stats` is printed by
the driver from the `Stats` the VM fills (decided 2026-12-01, §8 E), so the shape is the same
on every machine. A stop report (`HALTED`, `LIMIT`, trap) prints `R0`–`R15`, `PC`, `SP` and
`FLAGS` in hexadecimal and starts on a fresh line, even when the guest's last serial byte
did not end one. `--version`:

```
krvm surface 2 (schema 2)
kr232 0.1.0 (ISA 1, container 1, host ABI 1, debug 1)
```

`--dump-schema` (`schema_version: 2`): `schema`, `schema_version`, `surface`, `grammar`,
`commands[]`, `options[]` (name, kind, default, vms, repeatable), `exit_policy`, `vms[]`. No
`spellings` array. One golden, regenerated by a reviewed diff.

### Toolchain drivers (`krc`, `krc image`, `krld`)

The compiler/linker drivers use a separate three-code convention (Q5 decision, 2026-12-27;
review M-36), not the VM surface's 0/124/125/126 policy:

| Condition | Status |
|---|---|
| success, and `--help`/`--version` where the surface accepts them | 0 |
| processing, I/O, link or malformed-input failure (missing source/image, compile or link error, bad layout, failed `--dump-symbols`) | 1 |
| command-line usage error: unknown option/target, missing operand or option value, conflicting flags (`-S -c`, one `-o` with multiple `-c`/`-S` inputs), invalid option value, target/suffix contradiction, `--base=0`, empty `--entry=`, `--json` without `--dump-symbols`, `no output requested`, bare `krc`/`krld` | 2 |

`krc` and `krld` accept `--help` and `--version` (exit 0). `krc image` accepts `--help` (exit 0)
and has no `--version` option: `krc image --version` is an unknown option (usage error, 2). Bare
`krc` and `krld` print usage on stderr and exit 2. Usage errors print usage/diagnostics on stderr;
the toolchain's own output goes to stdout. The toolchain's `--version` text and built-in help
(`krc --help`, `krc image --help`, `krld --help`) state the same convention.

Three option combinations are explicit usage errors rather than silent fallbacks: an explicit
`--base=0` (omit `--base` for the target default), an empty `--entry=` (omit it for `_start`),
and `krc --json` without `--dump-symbols`. They exit 2 and leave no output; `--base=0` and empty
`--entry=` apply to both `krld` and `krc image`.

---

## 6. `krcm::app` — the driver

```text
krcm::vmcli      model, parser, help, schema        no I/O, no process, no policy
krcm::app        argv → parse → configure → run → status
krcm::app_entry  the single main() object; linked by executables only
vm/krN           App implementation, typed Options, subsystems
```

```cpp
namespace krcm {
enum class StopKind { Clean, Budget, Trap, HostError, Usage };
struct Stop { StopKind kind = StopKind::Clean; int guest_status = 0; };
struct Stats { std::uint64_t instructions = 0, cycles = 0, traps = 0, steps = 0; };
struct RunContext {
    std::FILE* out = stdout; std::FILE* err = stderr;
    bool stdin_is_terminal = false;
    std::span<const std::string_view> guest_args;
};
struct Result { bool ok = true; std::string message; };   // no exceptions cross this boundary

class App {
public:
    virtual ~App() = default;
    virtual const cli::Spec& spec() const = 0;
    virtual Result configure(cli::Reader&) = 0;   // typed conversion, exactly once
    virtual Stop   run(const RunContext&) = 0;
};

int run(int argc, char** argv, App& app);                       // process entry
int run(std::span<const std::string_view> argv, App& app, RunContext&);  // testable
}
```

`krcm::app_entry` is a one-file object containing `main()`; VM executables link it, and
`krN::core`/`krN::app` never do, so the debugger can link cores without gaining an entry
point. A VM defines one symbol: `std::unique_ptr<App> krcm::make_app();`.

Flow: pre-scan help/version/schema (works before init) → resolve the command and parse its
options → on failure print one line, status 125 → `configure(reader)` → `run(context)` →
print stats if asked → map `Stop` to status.

**Typed options, not a dictionary.** `configure` receives a `cli::Reader` and fills a
VM-owned `Options` struct of per-subsystem sub-structs; each subsystem receives its own
sub-struct by constructor injection and never parses or sees a string key. The reader records
what was taken, so a test asserts every declared option is consumed and nothing undeclared is
read. Presence is explicit (`Opt<T> { T value; bool set; }`).

Testing: parser rows in `krcm`; one `configure` coverage row and one `run` row per VM using
the testable entry; one end-to-end row per VM against the executable.

---

## 7. Per-VM change list

| VM | Front end | Gains | Loses |
|---|---|---|---|
| kr32 | new `krcm::app` front end; `vm`, `dis`, `size` | `--ram`, `--fs-*`, `--console`, `--dump disassembly`, `--stats`, `--flat` | `gui`, `display`, `debug`, `dap`, `shell`, `os`/`--os`/`--bios`/`--embedded`, `--arg`, `--input`/`--inputfile`, `krc_image` |
| kr216 | new front end; drop the optional `vm` word; `vm`, `dis`, `size` | `size` command, `--stats` and `--trace` when G-003/G-004 close | bare `kr216-emu` form, `kr216-dis` executable, `--display-dump`/`--dump-disassembly` (now `--dump`), `--max-instructions`, bundled toolchain |
| kr232 | new front end; `vm`, `dis`, `size` | `size` command, `--stats` | `kr232-dis` executable, `--transcript`/`--frame-hash` (now `--dump`), `--input` (display-input) |

Compiler harness: `KRC_KR232_DIS` becomes `kr232 dis`; `RunKr32Image.cmake`,
`RunKr232Image.cmake`, `BuildAndRunKr232.cmake`, `BuildAndRunKr216.cmake`,
`CheckKr232FrameLayout.cmake` and `CheckKr232EncodingRoundTrip.cmake` change in the phase
each VM adopts surface 2. There is no kr16 target any more, so `RunKr16Image.cmake` and
`KRC_KR16_VM` are deleted with it.

---

## 8. Decisions

Recorded 2026-12-01 after the owner reviewed the panel:

| # | Decision | Consequence |
|---|---|---|
| A | **KR32 OS/BIOS loading is retired.** | The embedded images, `os` command, `dbg os`, `--bios`/`--embedded` and the KERNEL debugger action are removed; `kr32os/` remains unbuilt source for future OS work. |
| B | **No `shell` command** on any machine. | kr32's `shell` verb disappears with its front end; no REPL, no line-editor surface, one fewer command in the schema. |
| C | `--dump` takes a **fixed, declared set of kinds** per VM. | Values are enumerated in help and schema; a typo is a named error; adding a kind is a spec change plus a golden. |
| D | `size` exists on **all three** machines. | kr216 and kr232 gain a section-table command over their loaders; one introspection tool, no per-VM holes. |
| E | The **driver formats `--stats`** from a `Stats` the VM fills. | One output shape and one framing; the VMs agree on the fields and their meanings. |
| F | **kr232 console/keyboard wiring and host filesystem are required** (G-008, G-022). | Wire `--console-input*` and `--keyboard-input*` to the existing devices with an ASCII+modifier text→event convention; add a block device and a sandboxed host filesystem so `--fs-*` behave as on kr32. The filesystem is a machine project scheduled after the P2.1 front end. |
| G | **kr216 must gain a host filesystem as well** (G-021). | Extend its SYS surface with file calls and add the sandboxed filesystem so `--fs-*` match kr32. **Acknowledged risk:** the 64 KiB address space may not fit the stdio layer yet — the file API may ship first and stdio follow, or the guest API may need to change. |

## 9. Uniformity (owner decision 2026-12-02)

The three machines are operated in the same way. The family surface is one table and one
driver, and the differences below are the only intended ones. This section is asserted by
the `family_uniformity` row (gaps.md G-212): `--version` shares its family line,
`--dump-schema` is byte-identical on all three, `--help` lists the same option names, the
usage line names the machine, and an unknown option or a missing image is one
`<vm>: ...` line with exit 125 on every machine.

Shared guarantees: option names and spellings; value types and defaults; `--dump` kinds
declared per VM with the same `--dump <kind>` grammar; the exit policy (§5); one diagnostic
prefix and one-line shape; stop reports (hex registers, fresh line); the `dbg` command and
its options; the filesystem options' semantics.

Intended machine differences (recorded, not accidental):

| Difference | Machines | Why |
|---|---|---|
| `--user` | kr232 | kernel/user image model |
| self-addressed images: no `--base`/`--flat` | kr216 | image format |
| fixed memory: no `--ram` | kr216, kr232 | machine model |
| `--serial-input` | kr32 only | kr32 has a separate serial device |
| text-only display: no `--display-source` | kr216 | output device |
| line-editor input: no `--keyboard-input` | kr216 | input device |
| `--display-input` delivered as keyboard events, not a line editor | kr32 | its terminal paints the framebuffer |
| `--display-source text` rejected (framebuffer only) | kr32 | no standalone terminal snapshot |
| guest stdio deferred; the file API (SYS 35–39) is the shipped surface | kr216 | 64 KiB fit risk (G-021) |
| register width and machine report values | per ISA | machine |

Anything else that differs is a bug or a numbered gap, not a convention.
