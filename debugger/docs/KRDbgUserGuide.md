# KRDbg User Guide

**KRDbg (`krdbg`) is the KR debugger linked into the `kr32`, `kr216` and `kr232`
executables and run with `<vm> dbg`.** It debugs the machine it is built for: source
and assembly, breakpoints, stepping, stack, variables, memory, registers, guest DISPLAY
and DAP.

Current for the merged tree after the project-workflow implementation; see
[`krc/implementation.md`](../../krc/implementation.md) for the verified tip and gate
counts. Design:
[docs/dbg-command.md](../../docs/dbg-command.md); CLI:
[cli-contract.md](../../cli-contract.md); build/release: [README.md](../../README.md).
`debugger/docs/` also carries imported history (build/gate sections predate the merge);
this guide, `dap.md`, `projects.md`, `settings.md` and `toolchain.md` are current. Windows
paths; Linux drops `.exe`.

## 1. Pieces

- **`<vm> dbg`** runs the debugger in process in a VM executable; there is no separate
  `krdbg.exe`.
- `debugger/` is the shared surface; adapters live in `vm/krN/src/adapter/`, and each VM
  links only its own (`kr32` loads `.kr32`, etc.); kr16 is out.
- **`krdbg_demo`** is the standalone host/test harness: same debugger plus harness-only
  flags (states, screenshots, project CLI, kr232 kernel pair, `--set`/`--settings`);
  built in the debugger build tree, not shipped; a full-tree build hosts all three
  adapters.
- Release ships the debugger in the three VMs; the verifier runs `$vm dbg --headless
  --frames 1`.

## 2. Quick start

```powershell
bin\kr32.exe  dbg debugger\tests\fixtures\kr32\m3.kr32 --source-root .
bin\kr232.exe dbg debugger\tests\fixtures\kr232\symbols_cpp.kr232 --source-root .
bin\kr32.exe  dbg --load debugger\tests\fixtures\kr32\m3.c
bin\kr32.exe  dbg --load krc\examples\tictactoe.cpp   # in-tree game; verified to build/load
```

`kr216` works the same (`debugger\tests\fixtures\kr216\session.kr216`); `bin\debug\...` is Debug.
Both collections carry `krc`/`krld`/`share/krc/sysroot` and the target catalogs under
`share/krc/targets`, so `--load` finds the toolchain and runtime catalog beside the
executable. `--load` takes `.c`, `.cc`, `.cpp`, `.cxx`, `.s`, an image or
`.krproj`; an image and `--load` are exclusive (exit 125). `<vm> dbg --load` builds for
that VM and writes `<cwd>/build/krdbg-host/`; run from a writable directory. Single-source
builds resolve their runtime and library units from the same target catalog (with the
catalog defaults and the same fallback) as project builds. Toolchain discovery and build
recipes: [toolchain.md](toolchain.md).

| Option | Effect in `dbg` |
|---|---|
| `[<image>]` | Load it; stop at `main` (entry with `--no-stop-at-main`). |
| `--load <path>` | Build a source for this VM, or load an image/project. |
| `--toolchain <prefix>` | `krc`/`krld`/`share/krc/sysroot` prefix; default found beside the executable. |
| `--source-root <dir>` | Root for recorded debug source paths (§5). |
| `--break-line N` | Arm a line breakpoint in the first source (or source at the PC). |
| `--run N` | Run N instructions after the initial stop, before the first frame (sleep continued). |
| `--frames N` | Windowed: exit 0 after N rendered frames. |
| `--headless` | Render one frame, print `frame hash <hex> <w>x<h>`, exit 0. |
| `--no-stop-at-main` | Start at the entry instead of running to `main`. |
| `--print-status` | Headless: print `status: <text>` before the hash. |
| `--dap` | DAP over stdin/stdout instead of the window (§8). |
| `--http <port>` | Loopback HTTP debug API instead of the window; port 0 is ephemeral (§8). |
| `--no-viewer` | With `--http`, do not open the passive output-only viewer. |
| `--http-allow-writes` | With `--http`, enable `POST /v1/memory/write`. |

`--help`, `--help dbg` and `--dump-schema` list the **whole surface**, not what `dbg`
honours. Other machine/presentation options (`--ram`, `--max-steps`, `--fs-*`,
`--display*`, `--screenshot`, `--dump`, `--trace*`, `--break <addr>`, …) are accepted
for `dbg` but not forwarded, so they have no effect (`--screenshot` writes no file,
`--dump display` prints no transcript, `--display-input` reaches no guest). Use `vm`
for run-time controls, `krdbg_demo` for screenshots/dumps, the window for input and
address breakpoints.

`<vm> dbg` exits **0** normally (window closed, `--frames` reached, headless render, DAP
ended) and **125** on usage/host errors (unknown option, unreadable image, failed
build/load); the guest's status is not the session's. `krdbg_demo` returns 0 normally, 1
on load/build failure, 2 on usage.

## 3. The window

With no image the window opens on **Home**: the last five unique recents (newest
compatible = CONTINUE), MISSING rows with LOCATE/REMOVE, **OPEN FILE...**,
**OPEN PROJECT...**, **NEW PROJECT...**, **QUIT**, catalog **EXAMPLES**, and the target
context (`krdbg_demo` selector chips; `<vm> dbg` fixed target, showing only recents for
its own model). `RECENT n` and `MISSING n` count the rows shown. `O`/`P`/`N`/`Q`/`Escape`, arrows + `Enter` work. A loaded program
keeps the debugger; `RETURN TO DEBUGGER` returns to the editor and `BACK TO HOME`
returns to Home when nothing is loaded. Headless with no image reports `status: no
program loaded`.

Automatic Continue is on by default (`ui.auto_continue`): on the first
interactive startup tick with Home visible, no program loaded and a compatible
recent, the debugger runs the same CONTINUE action once (including
target-locked/demo selection and migration/trust prompts). A missing newest
entry opens LOCATE instead of falling back to an older row; a failed load leaves
Home up with its message and is not retried. Returning to Home later does not
retrigger it, and headless/DAP/direct CLI loads never auto-continue. Set
`ui.auto_continue` false in Settings to keep Home visible at startup.

Toolbar: **RUN/PAUSE**, **RESET**, **LOAD**, **BUILD**, **PROJECT**, **ERROR**,
**KERNEL** (harness pair), **VIDEO** (with a framebuffer), settings gear and
`instr/time/ips` stats. Status: `no program loaded`, `running`, `paused at <pc>`,
`breakpoint at <pc>`, `halted: …`, `fault: …`, limit; errors appear there or in a
copyable popup.

Panels (hover = keyboard target; click = focus):

| Panel | Contents and actions |
|---|---|
| **SOURCE / DISASSEMBLY** | Source (dropdown, PIN) with line stepping; the shown file is re-read whenever it changes on disk (external edit or rebuild), including when pinned. Disassembly around the PC with its own OVER/IN/OUT instruction stepping. Gutter click toggles a line/address breakpoint; right-click adds/removes/enables/disables and runs to line/address. Hovering the mnemonic and arguments (not the address, bytes, comment or empty row space) shows actual text, placeholder signature and a descriptive name/explanation. |
| **STATE / MEMORY** | Register groups, flags, contexts, MEMORY summary; left-click a register label or value to send an integer value to MEMORY, right-click a writable value to edit it; writable flags toggle on click, read-only values are dimmed and marked read-only in the tooltip. MEMORY: 16×16 bytes (`??` unreadable, 256-byte window), `MAP`/`HEX`, editable address (`Enter`, `PageUp`/`PageDown` step 64), byte writes (click, then two hex digits). |
| **VARIABLES** | `LOCALS (n)` for the selected frame and `GLOBALS (n)`; structures, arrays and pointers to structures expand recursively (`this -> * -> members`, and struct members that are themselves pointers or aggregates expand further). A row opens the inspector; right-clicking a pointer such as `this` lists the pointee's members. The panel scrollbar thumb can be dragged. Locals are read-only. |
| **BREAKPOINTS / CALL STACK** | `[x]`/`[ ]`, `file:line` or hex, `(unresolved)`; click the box to enable/disable, a row to jump, right-click to remove/enable/disable. CALL STACK: `#i function pc`; clicking selects the frame and LOCALS follows. |
| **DISPLAY / COM1 / VIDEO** | Guest devices (§6); `POP OUT` opens a separate window. |

Controls: `F5` run/pause, `F6` pause, `F9` toggle the line breakpoint at the PC
(gutter/context menu also set breakpoints), `F10`/`F11`/`Shift+F11` step over/into/out (instruction step when DISASSEMBLY is
focused; kr232 line stepping follows ENTER-built frames, including stops at a
callee's entry before ENTER), `R` reset/restart, `Up`/`Down`/`PageUp`/`PageDown` scroll, `Escape` closes
menus/popups and clears focus. Hovering sets the keyboard panel target; clicking
DISPLAY gives it guest focus and sends a cell click. `Enter`/`Backspace` edit the MEMORY
address; typing and `Ctrl+V` send COM1 input; with DISPLAY focus they go to the guest.
Dialog and project editors are modal. `RESET`/`R` restarts what is loaded; `BUILD`
rebuilds a single source; `PROJECT` opens the project picker or editor. In the editor
**BUILD** compiles only and leaves the current program; **BUILD & DEBUG** builds and
loads (staying in the editor); **CLEAN** removes the native build directory. `LOAD`
opens the unified file picker and asks before running an untrusted external project
build.

## 4. Debugging tasks

**Breakpoints.** Line and address breakpoints work in the window; address breakpoints
are set in the DISASSEMBLY gutter/menu. A line resolves through KDBG; a line with
several locations stops at all, and an unresolvable line shows `(unresolved)` and DAP
`verified: false`. Breakpoints can be enabled/disabled and removed. **Conditions, hit
counts and log points are not supported** anywhere; DAP reports those unverified.
Address breakpoints are UI-only (`--break-line` is the only CLI breakpoint;
`--break <addr>` is a `vm` option `dbg` ignores).

Line breakpoints use normal statement/cleanup entries, not compiler-synthesized
exception-cleanup copies. A `return` line with local destructors stops at the
normal return cleanup entry before the destructors run; a closing `}` with
scope-local destructors stops at the normal scope-exit cleanup entry on that
brace line. Locals are still live at both stops. Exception-unwinding cleanup
rows remain available as source information for stack display.

RUN TO LINE on a line with no executable address does not run the instruction
guard: the program stays where it is and the status line reports `not resolved:
no executable address for <file>:<line>`. A temporary breakpoint is never left
behind.

Headless, `--break-line` only arms the breakpoint; the first frame still stops at
`main`/entry. Add `--run N` to execute into it:

```powershell
bin\kr32.exe dbg debugger\tests\fixtures\kr32\m3.kr32 --source-root . `
  --headless --frames 1 --break-line 26 --run 200 --print-status
# status: paused at 000101C0  (breakpoint PC; --run 200 without it stops at 00010028)
```

**Stepping, stack, variables.** Stepping is by source line, or by instruction when
DISASSEMBLY is focused; line stepping degrades to instructions without a line record.
CALL STACK comes from the adapter's unwind; selecting a frame changes LOCALS; GLOBALS
are image-wide. Values come from recorded frame slots, or a register location where a
producer emitted one; optimized-away locals show `<optimized out>`, register-located
values in caller frames show `?`. At `-O2`, inlining/promotion can coarsen lines and
remove frames; choose `cc.optimization = -O1`/`-O0` in Settings before loading for the
most literal mapping (especially kr32). There is no watch-expression box: use
variables, members and the inspector (DAP `evaluate` is limited, §8).

**Registers and memory.** STATE shows the machine's own groups: kr32 (R0–R15, CORE,
flags Z/N/C/V/I/K, F0–F15, CONTROL, TILE 0), kr216 (R0–R15, F0–F3, CORE, flags
Z/N/C/V/I/T) and kr232 (R0–R15, F0–F3, flags Z/N/C/V/I/T/K). Writes to registers,
flags and memory bytes are immediate and have no undo. Left-click either the register
label or its value characters to send a Hex/Unsigned/Signed value to the Memory window;
float, char and bool values do not jump. Right-click only the value characters of a
writable register to edit: the current text is prefilled with the caret at the end,
arrow/Home/End/Delete/Backspace and mouse clicks move the caret, Enter or clicking away
commits, and Escape cancels. Read-only registers (for example KR232 R0/R1, KR216 R0/R1
and KR32 TICKS/FAR) and read-only flags are dimmed, explain themselves in the tooltip
and cannot be edited or toggled. Memory rows show 16 bytes each.

## 5. Source and assembly debugging

Source debugging uses the image's KDBG section (`krc`/`krld`): sources, functions,
lines, globals, variables, types, scopes; no DWARF or symbol server. A recorded path is
tried as recorded, then beside the image, then under each source root.

- **Default source root:** for `<vm> dbg`, the collection/prefix root owning the
  executable (`<repo>/bin` or `bin/debug` here; the release prefix). The checked-in
  fixtures record repo-relative paths (`debugger/tests/fixtures/kr32/m3.c`), so from
  `bin/` pass `--source-root .` from the repo root (or set `dbg.source_roots`); frame
  and `source` paths then become absolute. A tree-built `krdbg_demo` defaults to the
  checkout root. Paths resolve at load; `dbg.source_roots` changes apply on the next
  load. `(source not found: …)` means add the root and reload. `--help` and
  `--dump-schema` print `--source-root` as `default: collection/prefix root`.
- **Assembly:** DISASSEMBLY, address breakpoints and instruction stepping work on any
  image. `.s` records: **kr232**'s assembler synthesises a KDBG bridge (lines,
  function/data symbols, `.debug_var`, `.debug_*`; `symbols_asm.kr232`); **kr216**'s
  emits no KDBG for `.s`; **kr32** assembly gets no backend bridge. Assembly-only images
  there disassemble and run but have no lines or names. Startup assembly (`crt0`) is
  unrecorded: stacks end at an unnamed outer frame, and kr32's unwind stops at the
  first PC outside a recorded function.

## 6. Guest display, input and games

- **DISPLAY** is the guest's character terminal (cell grid, colours, cursor), the
  guest's `printf`/`getchar` screen. The host line editor is armed here: typing echoes;
  `Backspace`/`Left`/`Right`/`Tab` edit; `Enter` completes; `Escape` cancels. Click the
  grid to give DISPLAY **guest focus** (also sends a cell click); printable keys,
  `Ctrl+V`, editing keys and clicks then go to the guest. `F5`/`F6`/`F9`/`F10`/`F11`
  stay with the debugger, and single-letter shortcuts such as `R` are not applied while
  the terminal has guest focus. `POP OUT` opens the grid at natural size.
- **COM1** is the debug serial stream, not stdio: passive text plus a raw input queue
  (`Enter` 0x0A, `Backspace` 0x7F, typing/`Ctrl+V` queue bytes).
- **VIDEO** is the kr232 committed framebuffer preview (and separate window); a cell
  console drawn into it is pixels, not parsed. kr32's standalone session has no VIDEO
  view; kr216 has no framebuffer.

`--display-input <text>` / `--display-inputfile <path>` are **`vm` options** (not
forwarded by `dbg`): kr216/kr232 feed the DISPLAY line editor one line at a time, kr32
delivers keyboard events; `--dump display` prints the transcript. Verified:

```powershell
bin\kr232.exe vm debugger\tests\fixtures\kr232\display.kr232 `
  --display-input "ada`n" --dump display
# console: DBG
# transcript: NAME? HELLO ada
```

In the debugger, click DISPLAY and type (run or step to where the guest reads input).
Single-file games live in `krc/examples/` (`tictactoe.cpp`, `startrek.cpp`,
`blackjack.cpp`); `--load krc\examples\tictactoe.cpp` was verified to build/load.
`vm/kr232/examples/stng/` is the multi-file StartrekNG example project
(`stng.kr232proj`).

## 7. Projects, startup and settings

Projects open from Home (**OPEN FILE...** / **OPEN PROJECT...**), `LOAD` or the
`PROJECT` toolbar. **OPEN PROJECT...** is a single-select project-file dialog: the
model's project filter (for example `kr232 projects (*.kr232proj)`) plus a separate
`Legacy projects (*.krproj)` row for migration; it does not open a folder picker. New
projects are single-target `name.kr32proj`, `name.kr216proj` or `name.kr232proj`;
**NEW PROJECT**/`N` opens the two-page wizard card immediately with an empty folder;
its Project page has FOLDER + CHOOSE FOLDER + NAME, a compact TARGET selector (or a
fixed target on a locked VM host) and previews `<folder>/<name>.<target>.proj`; only
CHOOSE FOLDER opens the folder picker. Choosing the folder does not scan or add any
sources: the Sources page starts empty and ADD FILES... adds only the files you pick
in its multi-select picker (inside that project folder). The Sources page carries
the review block and CREATE finishes the project and opens the editor at Build.
NAME, DESCRIPTION and the file preview repaint immediately while typing. Wizard
layout follows the debugger font scale, including 120%, and wraps constraints/hints
inside the card.
The editor is one scrolling modal with
**Project**, **Sources**, **Runtime & Libraries**, **Boot** and **Build** cards plus
its Memory Map; runtime/library/boot options are catalog ids from
`share/krc/targets/<id>/catalog.json`, not hard-coded paths. SAVE/SAVE AS write the
document; SAVE AS can change target (new extension, revalidation, warning for dropped
selections). The editor's visible scrollbar or the `MEMORY MAP` anchor reaches the
map; a successful BUILD/BUILD & DEBUG scrolls directly to the Memory Map, while a
failed build leaves the error/log and Build controls visible. A dirty exit asks
SAVE/DISCARD/CANCEL. An external `build` command needs **TRUST & RUN** (or
`--trust-external-build` in `krdbg_demo`). Legacy `.krproj` files
are read-only and open a migration prompt (choose one target; new file written, old
renamed `.krproj.bak`); CLI `--project` on v1 is a clear error. Tree example:
`vm/kr232/examples/stng/stng.kr232proj`; its legacy file remains as
`project.krproj.bak`. Harness
`--project`/`--build`/`--target` open/build/select; without `--build` an existing image
loads (`krdbg_demo --project vm/kr232/examples/stng --target kr232 --headless --print-status`). A
`--target` that conflicts with the project target is an error naming both. `<vm> dbg`
rejects those flags and loads only its VM's images. See [projects.md](projects.md) and
[docs/project-workflow-implementation.md](../../docs/project-workflow-implementation.md).

ADD FILES, ADD FOLDER and ADD OBJECT accept files outside the project root.
There is no reason prompt: an outside file is added immediately as a
project-relative `../...` path with a generated `{path, reason}` entry in the
document's `external` list (`Selected from outside the project folder`). A file
on another Windows drive, where no relative path exists, is stored as a
normalized absolute path with an absolute external entry. An existing covering
entry is reused; duplicate files and entries are not added. The same automatic
entry is created when an INCLUDES path outside the root is committed. Once
entries exist, the editor shows an **EXTERNAL SOURCES** block listing each path
and reason; select a row and use **EDIT PATH**, **EDIT REASON** or **REMOVE
ENTRY**. Reasons and paths are editable and validated; an outside path without
a covering entry (for example after REMOVE ENTRY) blocks SAVE until fixed.
Entries are auto-created only by these add/edit actions; a hand-edited document
with an uncovered outside path remains a validation error. The New Project
wizard's ADD FILES also accepts outside files and writes their external entries
when the project is created. File and folder pickers for project editing start
in the project folder (the wizard's chosen folder during creation).

Settings (gear): search/groups, `ADV`, badges `D`/`U`/`P`, `*` = reload needed, `SAVE:
USER`/`PROJ`, `APPLY`, `APPLY & RELOAD`. User file `%APPDATA%\krdbg\settings.json`
(Windows) or `$XDG_CONFIG_HOME/krdbg/settings.json`; `<project>/.krdbg/settings.json`
is read-only. Key values: `cc.optimization`, `dbg.source_roots`, `dbg.stop_at_main`
(default true; = `--no-stop-at-main`), `dbg.instruction_limit` (0 = unlimited),
`cc.defines`/`cc.include_paths`, `ui.*`. Command-line/environment win;
`--settings`/`KRDBG_SETTINGS` select the user document; `--set` is harness-only;
`<vm> dbg` uses the dialog or `KRDBG_SETTINGS`. Schema/layers: [settings.md](settings.md).

## 8. DAP (Debug Adapter Protocol)

`<vm> dbg --dap` (also `krdbg_demo --dap`) serves DAP over **stdin/stdout** with
`Content-Length` framing; there is no TCP listener or port option. `--dap` owns stdout
(window/status suppressed; diagnostics on stderr) and is the same `DebugSession` as the
window. `--help`, `--dump-schema`, `cli-contract.md` §4.8 and [dap.md](dap.md) record
`--dap` as implemented on all three VMs. `krdbg_dap_kr32_vm`, `krdbg_dap_kr216_vm`
and `krdbg_dap_kr232_vm` drive the shipped `<vm> dbg --dap` spelling end to end;
`krdbg_dap_kr32` and `krdbg_dap_kr232` keep driving `krdbg_demo --dap`.

`launch` names `program` (image), `source` (build) or `project` (`.krproj`) plus optional
`target`, `sourceRoot`, `stopAtEntry` (builds need a toolchain); `attach` uses a
preloaded program (image, `--load` or `--project`). With none it fails. `args`/`cwd` are
ignored. The first `stopped` after `configurationDone` is `entry` (run-to-main, or entry
with `stopAtEntry: true`).

Supported: `initialize`, `launch`/`attach`, `configurationDone`, line-only
`setBreakpoints`, empty `setExceptionBreakpoints`/`setFunctionBreakpoints`, `threads`,
`stackTrace`, `scopes` (Locals, optionally Registers, Globals), `variables`, `source`,
`evaluate`, `readMemory`, `continue`/`next`/`stepIn`/`stepOut`, `disconnect`/`terminate`.
`continue` stops at a breakpoint, halt or 10,000,000-instruction budget (`pause` +
message; sleep continues). Steps use a line record when present, else instructions
(`granularity` forces instructions). `setBreakpoints` is verified only when the line
resolves; conditions, hit counts and log messages are unverified. `evaluate` takes
integer literals, register names, variable names and member paths only; `readMemory`
returns base64; `source` reads the sent path, then configured roots. Not supported:
`pause` during `continue`, conditional/hit-count/log breakpoints, `setVariable`,
`writeMemory`, `disassemble`, `restart`, `stepBack`, `loadedSources`, `modules`, unknown
requests. Disconnect ends the conversation; terminate sends `terminated` and ends it; a
halted target sends `exited` + `terminated`; the machine dies with the adapter.

**VS Code** needs an extension descriptor returning a `DebugAdapterExecutable` (sketch
in [dap.md](dap.md)); use `bin/kr32.exe` with `["dbg", "--dap"]`.

**Minimal verified client.** Run from the repo root with Node.js; it launches `m3.kr32`,
breaks at `m3.c:26` and prints the stops and frame (the synchronous server accepts
in-order writes, as the CTest transcript driver does).

```js
// dap-client.js — node dap-client.js from the repository root
const { spawn } = require("node:child_process");
const path = require("node:path");
const repo = process.cwd();
const child = spawn(path.join(repo, "bin", process.platform === "win32" ? "kr32.exe" : "kr32"),
  ["dbg", "--dap", "--source-root", repo], { cwd: repo, stdio: ["pipe", "pipe", "inherit"] });
const send = (seq, command, arguments) => {
  const body = JSON.stringify({ seq, type: "request", command, arguments });
  child.stdin.write(`Content-Length: ${Buffer.byteLength(body)}\r\n\r\n${body}`);
};
send(1, "initialize", { adapterID: "krdbg" });
send(2, "launch", { program: "debugger/tests/fixtures/kr32/m3.kr32" });
send(3, "setBreakpoints", { source: { path: "debugger/tests/fixtures/kr32/m3.c" }, breakpoints: [{ line: 26 }] });
send(4, "configurationDone", {});
send(5, "continue", { threadId: 1 });
send(6, "stackTrace", { threadId: 1 });
send(7, "disconnect", { terminateDebuggee: true });
let text = "";
child.stdout.on("data", (chunk) => { text += chunk; });
child.on("close", () => {
  const frames = text.split("Content-Length: ").filter((part) => part.includes('{"seq"'));
  for (const frame of frames) {
    const message = JSON.parse(frame.slice(frame.indexOf("{")));
    if (message.event === "stopped") {
      console.log("stopped:", message.body.reason, message.body.hitBreakpointIds ?? "");
    } else if (message.command === "stackTrace") {
      const top = message.body.stackFrames[0];
      console.log("frame:", top.name, top.line);
    }
  }
});
```

Output: `stopped: entry`, `stopped: breakpoint [ 1 ]`, `frame: main 26`. For `attach`,
start the adapter with an image (`kr32.exe dbg debugger\tests\fixtures\kr32\m3.kr32
--dap --source-root .`) and send `attach` (`{}`).

### HTTP debug API

`<vm> dbg --http <port>` (also `krdbg_demo --http <port>`) serves the loopback JSON API
on `127.0.0.1`; port `0` picks a free port. It is mutually exclusive with `--dap`.
Every request needs a bearer token from `KRDBG_HTTP_TOKEN`, or the generated token on
the stdout ready line printed when the server is listening. `--no-viewer` suppresses
the passive output-only display/framebuffer window; closing that window leaves the
server running. `--http-allow-writes` enables memory writes. See
[http-debug-api.md](http-debug-api.md) for the endpoint, I/O tee, skill and schema
contracts. DAP stdio behavior is unchanged.

## 9. Headless automation and verification

- `$vm dbg --headless --frames 1` renders one frame, prints `frame hash <hex> <w>x<h>`
  and exits 0; `scripts/verify-release.ps1`/`.sh` run this for all three VMs from the
  archive. CTest rows: `kr32_dbg_headless_image`, `kr216_dbg_headless`,
  `kr232_dbg_headless`.
- `--print-status` prints `status: …`; `--break-line N` + `--run N` reaches a breakpoint.
  A real-session hash includes live `instr/time/ips` stats and may vary; assert the
  line/status or use `--state` goldens.
- `krdbg_demo` (e.g. `build\windows-msvc-debug\debugger\Debug\krdbg_demo.exe`, from
  the repo root): images are flags (`--kr32/--kr216/--kr232 FILE`); `--state
  NAME` runs a synthetic scene for the goldens; `--screenshot FILE`, `--print-status`,
  `--dump memory`, `--ticks`, `--click`, `--run` drive headless renders; a source
  `--load` needs `--toolchain`/`KRDBG_KRC_PREFIX`; `--kr232-kernel` + `--kr232-program`
  is the direct harness kernel pair (a v2 project's Boot card is the normal kr232
  pair); `--project`/`--build`/`--target`/`--trust-external-build`/
  `--set`/`--settings` cover projects/settings; `--dap`. Example: `krdbg_demo --kr232
  debugger\tests\fixtures\kr232\symbols_cpp.kr232 --headless --print-status`.

## 10. Supported targets and limits

| | kr32 | kr216 | kr232 |
|---|---|---|---|
| `<vm> dbg` | `bin/kr32.exe` | `bin/kr216.exe` | `bin/kr232.exe` |
| Image / ISA | `.kr32`, 32-bit | `.kr216`, 16-bit, 64 KiB | `.kr232`, 32-bit |
| DISPLAY / COM1 | yes / yes | yes / yes | yes / yes |
| VIDEO | no (standalone) | no | yes, committed frame |
| KDBG source | C/C++ | C/C++ | C/C++ and `.s` |
| Kernel/OS | none (retired; no boot group) | none (no kernel/privilege split; no boot group) | catalog kernel + user pair (project Boot; harness flags remain) |

- **KR32OS/BIOS retired by owner decision.** `kr32` has no `os` command, no
  `--bios`/`--embedded`/`--kernel` and no `dbg os`; OS images are not built
  (`vm/kr32/kr32os/` remains unbuilt source). There is no BIOS debug info and no
  OS-aware path, and the kr32 catalog deliberately has no boot group. **KR216 has
  no boot group.** It has no kernel/privilege split, so its catalog deliberately
  declares no `section: "boot"` group and the editor shows it no Boot options.
  **kr232 kernel+user** is built by selecting the catalog
  `minimal` kernel in a v2 project's Boot card (or the direct harness flags
  `krdbg_demo --kr232-kernel K --kr232-program P`); with an empty project base the
  user image defaults to the catalog user region (0x08000000). `<vm> dbg` still has no
  direct kernel flags (`--kr232-kernel` is unknown there, exit 125). `KERNEL` reloads
  the pair.
- **Other limits:** assembly records differ (§5) and startup assembly is unrecorded; no
  conditional/hit-count/log breakpoints; DAP limits in §8; `dbg` does not forward
  execution options (§2); one machine per binary. Windows x64/Linux x64 (ARM64 per root
  docs); Linux needs SDL2; `-DKR_WITH_DEBUGGER=OFF` removes the debugger.

## 11. Troubleshooting

| Symptom | Cause and fix |
|---|---|
| `unknown option '--project'` (or `--build`, `--set`, `--settings`, `--target`, `--kr232-kernel`) | Harness-only; use `krdbg_demo` or the UI. `<vm> dbg` takes only the options in §2. |
| `this build has no kr232 adapter` / `bad container magic` / `bad magic, expected K216` | Wrong VM or cross-machine image; use the VM matching the image. |
| `(source not found: …)` or unresolved line breakpoints | Pass `--source-root <root>` (`--source-root .` from the repo root) or set `dbg.source_roots`, then reload; paths resolve at load. |
| kr232 stops at PC 0 with `fault: SYSCALL with no kernel handler (vector 9)` | The guest executed `SYSCALL`, but the image's vector-9 handler word is zero (for example a user image run without its kernel). Run it under its kernel or install a vector-9 handler; PC is the zero handler word. |
| `--screenshot`/`--dump display`/`--display-input` do nothing in `dbg` | Those are `vm`/harness controls, not forwarded by `dbg`. Use `krdbg_demo --headless --screenshot FILE` and `vm … --dump display --display-input …`. |
