# Host services and sandbox

The guest reaches the host through `SYSCALL` vectors 32..43, 46, 50, 51..60,
61, 64 and the deprecated bulk-memory vectors 77/78. Vectors 32..43, 51..59, 60,
61 and 64 are host services; 44, 45, 47, 48 and 49 are the thread/futex group and
are not served by a raw `kr32 vm` run (they fall through to the guest vector table
and need a kernel); 46 (`thread_yield`) and 50 (`thread_self`) are answered by
the raw VM. Vector 60 is the common display family ([display-abi.md](display-abi.md));
vector 61 is the family memory hypercall ([memory-abi.md](../../../krcm/docs/memory-abi.md));
vector 64 is the family millisecond sleep. Arguments are in `R0..R3`; the result
is in `R0`. Errors are small negative 32-bit values:

| Value | Code | Meaning |
| --- | --- | --- |
| `0xFFFF'FFFF` | `-1` | unsupported operation, generic I/O failure, or failed call |
| `0xFFFF'FFFE` | `-2` (`ENOENT`) | missing path on `open`/`unlink`/`rename`/`stat`/`truncate`/`chdir` |
| `0xFFFF'FFFC` | `-4` | bad descriptor, argument or guest buffer |
| `0xFFFF'FFFB` | `-5` | file quota exceeded |
| `0xFFFF'FFF3` | `-13` (`EACCES`) | permission failure: OS denied, read-only sandbox, or read-only file system |
| `0xFFFF'FFF2` | `-14` (`EFAULT`) | guest range fault (memory services) |
| `0xFFFF'FFEA` | `-22` (`EINVAL`) | bad argument (memory services) |
| `0xFFFF'FF9C` | `-100` | sandbox refusal: absolute path, `..` component, or a path escaping the root |

`-2` and `-13` are the POSIX `ENOENT`/`EACCES` numbers. `-100` is a kr32
host-ABI code with no POSIX errno name; it is kept clear of `-1`, which this
ABI already uses for generic I/O failure. The path is resolved before a file
is touched, so a sandbox refusal is not reported as a missing file. The file
dialog (SYS 51) has its own status table below; its `-2` (backend unavailable)
is a service-local status, separate from the path `ENOENT` value on the file
services. `read` (37) and `write` (38) validate the whole guest buffer range
before moving a byte; an unmapped or overflowing range is `0xFFFFFFFC`. `arg`
(43) checks every guest store too: a failed write reports `0xFFFFFFFC` rather
than a copied length.

`SYSCALL` and `INT` share one dispatch path: the machine enforces the vector in
`32..255` before consulting anything, and a vector outside that range raises
`#GP`. Both instructions ask the host handler first; if it declines, the vector is
delivered as a software interrupt through the guest vector table. A handler
therefore cannot claim a vector below 32 on this machine: the family memory
hypercall is SYS 61 rather than SYS 6 for that reason, and `INT #33` with `R0`
holding a character prints through SYS 33 exactly as `SYSCALL #33` does.
`isa-v1.md` §10 and the KR32 Programmer's Reference §13 record this rule.

| Vector | Name | Arguments | Result |
| --- | --- | --- | --- |
| 61 | memory | block address, block length | count or `-errno` |
| 32 | exit | code | halts the machine |
| 33 | putchar | character | 0 |
| 34 | getchar | — | character or `-1` |
| 35 | open | path, flags | fd or negative error (`-2`, `-13`, `-100`, `-4`, `-1`) |
| 36 | close | fd | 0 or error |
| 37 | read | fd, buffer, count | bytes or error |
| 38 | write | fd, buffer, count | bytes or error |
| 39 | seek | fd, offset, whence | position or error |
| 40 | time | — | host seconds |
| 41 | random | — | deterministic xorshift value |
| 42 | argc | — | guest argument count |
| 43 | arg | index, buffer, size | copied length |
| 44 | thread_create | entry, arg, stack_size | not served by a raw `kr32 vm`; needs a kernel |
| 45 | thread_join | handle | not served by a raw `kr32 vm`; needs a kernel |
| 46 | thread_yield | — | 0 |
| 47 | thread_exit | code | not served by a raw `kr32 vm`; needs a kernel |
| 48 | futex_wait | address, expected | not served by a raw `kr32 vm`; needs a kernel |
| 49 | futex_wake | address, count | not served by a raw `kr32 vm`; needs a kernel |
| 50 | thread_self | — | 1 (the single context) |
| 51 | file_dialog | mode, flags, path, capacity | path length or error; `-2` when no dialog backend is installed (`kr32 vm` installs none) |
| 52 | unlink | path | 0 or error |
| 53 | rename | old_path, new_path | 0 or error |
| 54 | stat | path, buffer, capacity | 0 or error |
| 55 | truncate | path, length | 0 or error |
| 56 | getcwd | buffer, capacity | path length or error |
| 57 | chdir | path | 0 or error |
| 58 | dup | descriptor | new descriptor or error |
| 59 | dup2 | source, target | target or error |
| 60 | display | command, block address, block length | status or result |
| 64 | sleep | milliseconds | 0 |
| 77 | mem_copy | destination, source, count | count or `-errno` |
| 78 | mem_fill | destination, pattern, count, element_size | count or `-errno` |

**Current stdio (ADR 0091).** The C runtime's `stdin`/`stdout`/`stderr` are real
`FILE` objects with descriptors 0/1/2; `printf` is `fprintf(stdout)`. Default
stdout and stderr both write the common DISPLAY text grid as separate streams,
and a normal `vm` run mirrors display-bound stdout to host stdout and stderr to
host stderr. A guest-level `freopen` redirects that stream away from the
display and suppresses its host mirror; the logical stdout/stderr tee still
records it in HTTP mode. `dbg`, DAP and HTTP never host-mirror guest stdio, and
direct display calls never use stdout/stderr. The legacy `SYS 33` putchar entry
still writes the DISPLAY (and the normal `vm` host stdout mirror), while the C
`putchar` runtime now goes through the stdout `FILE`. The MMIO terminal page 8
is a separate device: the debug serial COM page does not carry stdio output; it
is a separate stream. This is the kr216/kr232 family behaviour too.

`getchar` likewise reads the DISPLAY line editor through SYS 60
(`READ_LINE_PREFILL`): scripted input comes from `--display-input` /
`--display-inputfile` or the window's line editor, and a line is served with its
terminating newline, followed by `-1` at end of input. `SYSCALL #34` remains
the host-console input service; the `--console-input` options feed that console,
not stdio. This matches kr216 and kr232.

## Common display and the kernel's display entry

Vector 60 is the common display family ([display-abi.md](display-abi.md)): the host owns the
`krcm::display::TextDisplay` and serves the canonical block. KR32OS user programs
reach it through the kernel. The kernel reserves the kernel-owned user vector 79
(`SYSCALL_DISPLAY`), validates the block and every guest buffer against the user
page tables, and then issues SYS 60 from kernel mode; 60 itself is a host-owned
vector, so the host handler answers it before the kernel's vector table is
consulted. The kernel entry takes `R0` command, `R1` block address, `R2` byte
length and returns the family status/result in `R0` — the same registers as the
direct binding. Vector 79 is not a host service; the host handler declines it and
the software interrupt delivers to the kernel.

The thread group (44, 45, 47, 48, 49) is a kernel service in this tree; a raw
`kr32 vm` run answers only 46 (`thread_yield`, returns 0) and 50 (`thread_self`,
returns 1) and lets the rest fall through to the guest vector table. The
pre-merge design routed the group through a `vm::ClusterHost` mapping guest
threads onto `core::Cluster` cores; no such class is in this tree.
`<kr32/thread.hpp>` documents the raw-VM behaviour and the kernel-service
contract, and [abi.md](abi.md) owns the guest TCB at `R11`.

Open flags: bits 0..1 select read/write (`0` read, `1` write, `2` both),
bit 2 creates, bit 3 truncates, bit 4 appends.

## Millisecond sleep (SYS 64)

Vector 64 is the family sleep service (ADR 0081): the guest passes a duration
in `R0` and the host releases the CPU for that many milliseconds, then answers
`0` in `R0`.

```text
R0  milliseconds  unsigned long on the guest; 0 returns immediately
returns 0
```

The guest API is `void sleep(unsigned long milliseconds)`, declared in
`<stdlib.h>` as a krc extension. It is milliseconds, not the POSIX seconds of
`sleep(unsigned int)` in `<unistd.h>`; that header and function are not
provided. `krc/targets/kr32/runtime/fileio.s` holds the `krc_sys_sleep` stub and
`libc.c` the C wrapper.

The host blocks on the operating system's sleep — `Sleep` on Windows,
`nanosleep` on Unix, retrying `EINTR` with the remaining time — so the guest
retires no instructions while it waits; the host does not busy-wait either.
`vm::Host` serves the vector for `kr32 vm`; the `kr32 dbg` adapter routes it
through the same service, so a loaded or debugged guest blocks identically.
Because the host handler answers vector 64
before the guest vector table is consulted, a KR32OS user program can issue it
directly as well.

## Family memory hypercall (SYS 61)

Vector 61 is the kr32 binding of the family memory hypercall
([memory-abi.md](../../../krcm/docs/memory-abi.md)). The guest passes a six-word
request block and
its exact byte length; the host validates the shape and both guest ranges and
performs the whole move with its own optimized C library. The guest C library's
`memcpy`, `memmove` and `memset` use it at every size, so no memory function
loops in the guest.

```text
R0  block         guest address of the six-word request block
R1  length        24 (the exact block byte length)

block word 0  operation     0 copy, 1 move, 2 fill
block word 1  destination   guest address
block word 2  source        guest address; unused by fill
block word 3  count         bytes
block word 4  value         fill pattern; unused by copy/move
block word 5  element_size  fill unit: 1, 2 or 4

returns  count      on success
         -14 EFAULT a guest range is not accessible to the caller
         -22 EINVAL the block length, operation or element size is invalid, or
                    a range overflows 2^32
```

- The block and both ranges are read and validated through the emulated MMU for
  the mode the `SYSCALL` was issued in, so user mode cannot write a read-only
  page or reach another process's memory, and a kernel-mode call validates
  kernel memory.
- Validation completes before the first byte moves, so a rejected request
  changes nothing.
- Copy and move are the same operation on the host: the move keeps `memmove`
  semantics, so overlapping ranges produce the source's original bytes.
- Fill repeats the low `element_size` bytes of the pattern; a trailing partial
  element writes its low bytes, so a 2-byte `0xABCD` pattern over five bytes
  writes `CD AB CD AB CD`.
- A count of zero succeeds without touching memory, and returns zero.
- Identity-mapped RAM is moved by one host `memmove`/`memset` through the shared
  `krcm::memory` helpers. A paged range that is not physically contiguous falls
  back to the machine's validated per-byte access; the behaviour and statuses
  are the same.

The `kr32 dbg` adapter serves vector 61 through the same
`kr32::vm::dispatch_memory` bridge, so a debug session and `kr32 vm` answer
identical requests.

## Bulk guest memory (deprecated raw services)

Vectors 77 and 78 are the raw bulk-memory services, kept for a caller that wants
the direct destination/source form and the error result. The C library uses
SYS 61 above instead. `vm::Host` services them for `kr32 vm`, and the `kr32 dbg`
adapter does the same, so a program built against the krc runtime reaches them
under either runner. KR32OS user programs can use the same
vectors: the host services them through the emulated MMU before the kernel
vector table is consulted, which is why `kr32os/kernel/syscall.c` does not
dispatch them.

```text
R0  destination   guest virtual address in the caller's address space
R1  source        (mem_copy) guest virtual address
    pattern       (mem_fill) repeated element, low element_size bytes
R2  count         bytes
R3  element_size  (mem_fill only) 1, 2, or 4

returns  count      on success
         -14 EFAULT a page of either range is not accessible to the caller
         -22 EINVAL element_size is not 1, 2, or 4, or a range overflows 2^32
```

- Copy has `memmove` semantics: an overlapping source and destination produce
  the source's original bytes.
- Fill repeats the low `element_size` bytes of `pattern`. A trailing partial
  element writes its low bytes, so a 2-byte `0xABCD` pattern over five bytes
  writes `CD AB CD AB CD`.
- The whole destination and source range is validated page by page through the
  emulated MMU before the first byte moves. Validation uses the caller's current
  mode and page tables, so user mode cannot write a read-only page or reach an
  unmapped page, and a rejected range changes nothing.
- A count of zero succeeds without touching memory.

## Runtime wrappers

The krc sysroot (`krc/sysroot/`, staged to `share/krc/sysroot/`) and the guest
runtime under `krc/targets/kr32/runtime/` supply the C wrappers over these
vectors — `getchar`, `open`, `close`, `read`, `write`, `seek`, `sys_time`,
`sleep`, `sys_random`, `sys_argc`, and `sys_arg` — together with the standard
headers that declare them. The machine headers under `include/kr32/` are the
host-facing and guest device headers; [libc.md](libc.md) is an imported
pre-merge list, and [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md)
owns the current build and runtime layout.

The krc runtime's `memcpy`, `memmove`, and `memset` build the SYS 61 request
block and make one host call, at every size; the guest never runs a byte loop.
The guest headers still declare the vector 77/78 wrappers as `sys_mem_copy` and
`sys_mem_fill`, the deprecated raw services, for callers that need the error
result.

The `kr32 dbg` adapter installs its own handler and answers vectors 32 (exit),
33 (putchar, into the debugger's DISPLAY), 34 (console input from the debugger
queue), 60 (display), 61 (memory), 64 (sleep) and 77/78 (raw bulk memory). It
does not claim the file and descriptor services 35..59, `time` (40), the dialog
(51), or the thread group; those reach the guest vector table, which a plain C
image does not install. Run a program that needs file I/O, `time()` or threads
under `kr32 vm`. The KR32 Programmer's Reference §10.5 owns the service list.

## File dialogs

Vector `51` shows a native open/save dialog:

```text
R0  mode       0 = open, 1 = save
R1  flags      bit 0 = must exist, bit 1 = overwrite prompt
R2  path       guest buffer
R3  capacity   buffer bytes, including the trailing NUL

returns >= 0   UTF-8 path length, excluding NUL
        -1     canceled
        -2     dialog backend unavailable
        -5     dialog/host error
        -14    guest path buffer fault
        -22    invalid mode/flags/buffer
        -28    buffer too small; R1 returns the required capacity
```

`sys_open_dialog(path, capacity)` and `sys_save_dialog(path, capacity)` are
runtime wrappers. The C and C++ `<stdlib.h>` surfaces expose all three
functions.

The host callback is `HostOptions::file_dialog`. A `kr32 vm` run installs none,
so vector 51 returns `-2` (dialog backend unavailable); the `kr32 dbg` adapter
does not claim the vector either. Host tests inject a fake callback, and a host
that installs one serves the native dialog. A selected absolute path is recorded
by the host as an authorized path, so a guest `open(path, ...)` can use the
returned path without weakening the normal sandbox rule for other paths. Save
does not create the file: the guest still calls `open` with the desired
write/create/truncate flags.

`stat` writes a 16-byte guest structure: `st_size`, `st_mode`, `st_mtime`, and
a reserved word. `st_mode` uses `0x8000` for regular files and `0x4000` for
directories; `st_mtime` is the host file timestamp in seconds. `unlink` and
`rename` use the same path authorization and read-only rules as `open`.

## Sandbox

`HostOptions` controls:

- `fs_root`: root directory for guest paths, `.` by default.
- `read_only`: rejects every write/open-for-write.
- `quota`: maximum bytes written through the host, 1 MiB by default.
- `args`: strings returned by `argc`/`arg`.
- `input`: text for the DISPLAY line editor; the CLI spells it `--display-input`
  or `--display-inputfile`.
- `console`: read a line from stdin when the console input is exhausted, so a
  session stays interactive after a `--console-inputfile` script.

Guest paths must be relative. Absolute paths and any `..` component are
rejected before the path is resolved. The resolved path must remain below the
canonical root. A path refusal is `-100`; a missing path is `-2`; a write to a
read-only sandbox is `-13`. The host checks this on every open and on every
other path-taking service (`unlink`, `rename`, `stat`, `truncate`, `chdir`).

CLI:

```text
kr32 vm fileio.kr32 --fs-root sandbox --fs-read-only --fs-quota 4096 -- hello
```

Build the image first with `krc` and `krld`;
[KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md) gives the link line
and the runtime objects it needs.

## Shell

CLI surface 2 has no `shell` command. The surface-1 `kr32 shell` (`debug`, `dis`,
`run`, `size`, `vm`, `version`, `history`, `clear`, `exit`) is retired; use the
`kr32` commands directly, and `<vm> dbg` for the debugger.

## DAP

`kr32 dbg --dap [<image>]` speaks DAP over stdio (`Content-Length`-framed JSON on
stdin/stdout); `--dap` owns stdout, so no window opens and no status line is
printed. There is no TCP listener and no port option. Implemented requests are
`initialize`, `launch`, `attach`, `setBreakpoints`, `configurationDone`,
`threads`, `stackTrace`, `scopes`, `variables`, `source`, `evaluate`,
`readMemory`, `continue`, `next`, `stepIn`, `stepOut`, `disconnect`, and
`terminate`; `pause` is refused because the transport is synchronous. Events
include `initialized`, `stopped`, `exited`, and `terminated`. The server shares
`DebugSession` with the debugger window; see
[`debugger/docs/dap.md`](../../../debugger/docs/dap.md). The surface-1
`kr32 dap --stdio` / `--port` forms are retired.
