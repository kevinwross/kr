# The DAP endpoint

`krdbg_demo --dap` and `<vm> dbg --dap` speak the
[Debug Adapter Protocol](https://microsoft.github.io/debug-adapter-protocol/)
over stdio: `Content-Length` framed JSON on stdin/stdout. It is a front end over
the same `DebugSession` the GUI renders, so a client sees exactly what the
surface sees — the same call stack, locals, registers, breakpoints and source
mapping — and no VM type appears anywhere in the protocol layer
(`PLAN.md` M6.6.1, `docs/working-debugger-plan.md` P3.1 and §6.6).

**Status:** implemented 2026-12-05 (see `implementation.md`). Launch/attach,
line breakpoints, continue, line/instruction stepping, threads, stack frames,
scopes, variables, `source`, `evaluate`, `readMemory`, and disconnect/terminate
are covered, exercised against the real binary on the kr32 and kr232 fixtures.
The VM front ends declare and forward the option: `<vm> dbg --dap` is accepted
by `kr32`, `kr216` and `kr232` (see [VM spelling](#vm-dbg---dap-spelling)).

## Invocation

```text
krdbg_demo --dap [--kr32 <image>] [--kr216 <image>] [--kr232 <image>]
           [--kr232-kernel <k> --kr232-program <p>] [--load <path>]
           [--project <folder>] [--toolchain <prefix>] [--source-root <dir>]
```

`--dap` owns stdout: no window opens, no frame is rendered and no demo status
line is printed, so the stream is pure protocol. Diagnostics go to stderr. The
session is built by the ordinary command-line/project load path before the
protocol starts; a DAP `launch` request that names `program`, `source` or
`project` reuses that same loader (`apps/demo/main.cpp` `load_any`), so an image,
a source build and a project build load exactly as they do in the GUI. If the
command line loaded a program, `launch`/`attach` may name none and attach to it.

`krdbg_demo --dap` is driven by the `krdbg_dap_kr32` and `krdbg_dap_kr232` CTest
rows. In a VM executable the same switch is spelled `<vm> dbg --dap`; the front
ends declare and forward it, so the shipped spelling works on all three VMs and
has its own rows (`krdbg_dap_kr32_vm`, `krdbg_dap_kr216_vm`,
`krdbg_dap_kr232_vm`; see [VM `dbg --dap` spelling](#vm-dbg---dap-spelling)
below).

## VS Code

VS Code cannot spawn a stdio adapter from `launch.json` alone: it needs a debug
extension (a `DebugAdapterDescriptorFactory` returning
`new vscode.DebugAdapterExecutable(...)`) or a `debugServer` address for a
TCP adapter, and this endpoint is stdio-only. The minimal descriptor is:

```ts
// extension.ts — the whole extension
vscode.debug.registerDebugAdapterDescriptorFactory('krdbg', {
  createDebugAdapterDescriptor() {
    return new vscode.DebugAdapterExecutable(
      /* executable: */ `${workspaceFolder}/build/team-dap/debugger/Debug/krdbg_demo.exe`,
      /* args: */ ['--dap']);
  }
});
```

The executable is your krdbg build (`krdbg_demo` in the tree, or `kr32`/`kr216`/
`kr232` with `dbg --dap`). The launch request then carries the program; this
endpoint's `launch` arguments are `program`, `source`, `project`, `target`,
`sourceRoot`, `cwd`, `args` and `stopAtEntry`:

```jsonc
// .vscode/launch.json
{
  "version": "0.2.0",
  "configurations": [
    {
      "type": "krdbg",
      "request": "launch",
      "name": "KR232 image",
      "program": "${workspaceFolder}/debugger/tests/fixtures/kr232/symbols_cpp.kr232",
      "sourceRoot": "${workspaceFolder}",
      "stopAtEntry": true,
      "cwd": "${workspaceFolder}"
    },
    {
      "type": "krdbg",
      "request": "launch",
      "name": "KR32 source (builds with krc)",
      "source": "${workspaceFolder}/debugger/tests/fixtures/kr32/m3.c",
      "target": "kr32",
      "sourceRoot": "${workspaceFolder}"
    }
  ]
}
```

An `attach` request attaches to whatever the adapter process loaded on its
command line (the executable args above can include `--kr32 <image>` etc.). With
no program anywhere, `launch` fails with a diagnostic instead of inventing one.

Arguments this endpoint does not use are ignored rather than refused: the
machines have no guest argument block or working-directory concept, so `args`
and `cwd` are accepted and have no effect. `stopAtEntry` suppresses the
run-to-main the debugger otherwise does at `configurationDone`.

## Requests

| Request | Behaviour |
|---|---|
| `initialize` | Returns the capabilities below, then sends the `initialized` event. |
| `launch` / `attach` | Loads the named program through the debugger's loader when one is named; responds `success` and records the launch. The first `stopped` event comes after `configurationDone`. |
| `configurationDone` | Applies the initial stop (run to `main` unless `stopAtEntry`/`--no-stop-at-main`) and sends a `stopped` event with reason `entry`. |
| `setBreakpoints` | Line breakpoints only. Replaces all breakpoints for that source. `verified` is true when the line resolves to an address in the loaded image; conditions, hit counts and log points are reported unverified with a message. |
| `setExceptionBreakpoints`, `setFunctionBreakpoints` | Successful empty lists (the capabilities say neither is supported). |
| `threads` | One entry per target context. |
| `stackTrace` | Frames from `DebugSession::call_stack` with source, line, column 1 and `instructionPointerReference`. |
| `scopes` | `Locals`, optionally `Registers` (the selected context's register groups), and `Globals`. |
| `variables` | Locals/globals as `VariableView` rows, members/arrays expanded through `DebugSession::members`, register values formatted by the target's `RegisterDef`. |
| `source` | Reads the source file from the path the client sends, then from the configured source roots. The returned content is LF on every host and checkout (CRLF and lone CR are folded to LF). Embedded `sourceReference` text is not served (none is ever emitted). |
| `evaluate` | Integer literals (`42`, `-4`, `0x10`, `0b101`), register names (`$pc`, `pc`, `PC`), variable names and member paths (`point.x`, `g_values[0]` is not a path: array elements are exposed by `variables`). |
| `readMemory` | Reads guest memory at a `memoryReference` and returns base64 data. |
| `continue` | Runs to a breakpoint, a halt or the 10,000,000-instruction budget. |
| `next`, `stepIn`, `stepOut` | Line stepping when a line record exists at the PC, instruction stepping otherwise; `granularity: "instruction"` forces instruction stepping. |
| `pause` | Fails with a diagnostic: the transport is synchronous (see Gaps). |
| `disconnect` | Responds and ends the conversation. The in-process machine dies with the server. |
| `terminate` | Responds, sends `terminated`, ends the conversation. |

Anything else gets a failed response (`unsupported request '<name>'`), never a
silent success. A halted target produces an `exited` event (with the exit status
parsed from the stop message when present) followed by `terminated`.

## Capabilities

```text
supportsConfigurationDoneRequest   true
supportsTerminateRequest           true
supportsEvaluateForHovers          true
supportsSteppingGranularity        true
supportsReadMemoryRequest          true
supportTerminateDebuggee           true
supportsSetVariable, Conditional/Hit/Function breakpoints, log points,
restart, step back, disassemble, write memory, loaded sources, sourceReference
                                   false
```

`exceptionBreakpointFilters` is empty.

## Ids

* A DAP thread id is a 1-based index over the target's context list (the first
  context is thread 1), not the target's own context id: kr32 numbers its single
  context 1 and kr232 numbers it 0, and a client sees the same ids either way.
  Mapping an id that is not in the target's context list is an internal
  invariant breach: the server writes a diagnostic to stderr and aborts rather
  than silently reusing thread 1.
* Frame ids and scope/variables references are allocated by the server in
  request order; a client must use the ids from the response, not assume values.
  The first frame of the first `stackTrace` is frame id 1 and the first Locals
  scope is variablesReference 100, which is what the scripted CTest transcript
  relies on. References are valid only while the stop that produced them is
  current: `continue`/`next`/`stepIn`/`stepOut` clear them, and each table keeps
  at most 1,024 entries, evicting the oldest first. A client that receives
  `scopes needs a frameId from stackTrace` or `unknown variablesReference`
  re-requests `stackTrace`/`scopes`/`variables`.
* A breakpoint id is the `DebugSession` breakpoint id.

## Gaps

* **`pause` cannot interrupt `continue`.** The server reads a request, executes
  it and writes the response on the calling thread; `continue` is one
  `DebugSession::run` call. A pause request is therefore only seen once the run
  has stopped, and it is answered with a failure instead of pretending. A
  future asynchronous reader thread could fix this without changing the session
  API.
* `args`/`cwd` are accepted but ignored (no guest argument block or per-session
  working directory in the machine model).
* No conditional/hit-count/log breakpoints, no variable or memory writes, no
  restart, no modules/loaded-sources/disassemble requests.
* A halted program keeps answering inspection requests (source, variables,
  memory) but `continue`/steps fail until the session is restarted — the
  protocol currently has no restart, matching the session model.

### VM `dbg --dap` spelling

The flag is part of the shared surface-2 `dbg` option set and is forwarded by
each VM front end: `krcm`'s spec declares it (help, schema and the schema golden
include it), each `vm/krN/src/app.cpp` reads it into
`krdbg::embed::DebugOptions::dap`, and `cli-contract.md` §4.8 records it as
supported on all three VMs. `--dap` owns stdout in every host, so a VM session
with `--dap` opens no window and prints no status line.

Each VM now has its own CTest row, `krdbg_dap_kr32_vm`, `krdbg_dap_kr216_vm`
and `krdbg_dap_kr232_vm`, driving the shipped `<vm> dbg --dap` spelling through
the VM's surface parser and embedded debugger. They cover `initialize`, launch
(kr232) or attach (kr32, kr216), line breakpoints, breakpoint hit, `stackTrace`,
scopes/variables, `evaluate`, `source`, a line step and `disconnect`. The older
`krdbg_dap_kr32` / `krdbg_dap_kr232` rows continue to drive `krdbg_demo --dap`
and cover the same session through the standalone harness.

## Tests

* `tests/test_dap.cpp` (part of `krdbg_unit`): JSON round trips and malformed
  input, frame validation of the wire output, initialize/initialized,
  breakpoint → continue → stop, stack/scopes/variables, evaluate (literal,
  register, variable, member path), launch-handler dispatch and failure,
  step in/out, halt/terminate events with the post-termination refusals,
  unknown requests, source from a configured root, and malformed framing.
* `krdbg_dap_kr232` / `krdbg_dap_kr32` (CTest): `tests/check_dap.cmake` writes
  one Content-Length framed transcript, runs the real `krdbg_demo --dap` binary
  with it, and asserts the responses and events. The kr232 row launches the
  fixture from the `launch` request and runs to a clean halt; the kr32 row
  attaches to a command-line-loaded image. The breakpoint line is found from a
  token in the fixture source at test time, not hard-coded.
* `krdbg_dap_kr32_vm` / `krdbg_dap_kr216_vm` / `krdbg_dap_kr232_vm` (CTest): the
  same script with `-DFRONTEND=<vm>` runs the shipped `<vm> dbg --dap` binary
  instead of krdbg_demo, taking the attach image positionally and isolating
  settings through `KRDBG_SETTINGS`.

```powershell
ctest --test-dir build/team-dap -R "krdbg_dap_kr32|krdbg_dap_kr232|krdbg_unit" --output-on-failure
```

## Files

| File | Role |
|---|---|
| `include/krdbg/dap.h` | The public surface: `Server`, `ServerConfig`, `LaunchRequest`, `serve_stdio`. |
| `src/dap/dap_json.h/.cpp` | The small JSON reader/writer for the wire payloads. |
| `src/dap/dap_server.cpp` | Framing, dispatch, the DebugSession mapping, ids and events. |
| `apps/demo/main.cpp` | `--dap` option, the `launch` loader (the demo's load path) and `serve_stdio`. |
| `tests/test_dap.cpp`, `tests/check_dap.cmake` | Unit and end-to-end coverage. |

The protocol code is registered on `krdbg_host` rather than a new library
because every embedded entry that compiles `apps/demo/main.cpp` (the demo and
each `krN_embed`) links `krdbg_ui` + `krdbg_host`; one registration keeps the
`--dap` entry point linked everywhere without a per-VM link list.
