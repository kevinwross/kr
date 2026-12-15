# Host services and sandbox

The guest reaches the host through `SYSCALL` vectors 6 and 32..60, vector 64
and the bulk-memory vectors 77/78. Vectors 32..43, 51..59 and 64 are host
services; 44..50 are the thread
and futex services, provided by `vm::ClusterHost` rather than by `vm::Host`;
vector 60 is the common display family (`docs/display-abi.md`); vector 6 is the
family memory hypercall; vector 64 is the family millisecond sleep. Arguments
are in `R0..R3`; the result is in `R0`. Errors
are small negative values (`0xFFFFFFFF` for an unsupported or failed operation,
`0xFFFFFFFC` for a bad argument or buffer).

The ISA gives `SYSCALL #vec` the range 32..255, so the host hypercall handler is
consulted before that floor is applied: the emulator binds host services to
syscall vectors, and a handler that claims an 8-bit vector below 32 serves it. A
machine without a host handler, or one that declines the vector, still raises
`#GP` for a low vector as the ISA specifies. This is how the family memory
hypercall is SYS 61 on kr32 even though its immediate is below 32. `INT` is not a
host hypercall and keeps the ISA rule unchanged.

| Vector | Name | Arguments | Result |
| --- | --- | --- | --- |
| 6 | memory | block address, block length | count or `-errno` |
| 32 | exit | code | halts the machine |
| 33 | putchar | character | 0 |
| 34 | getchar | — | character or `-1` |
| 35 | open | path, flags | fd or `-1` |
| 36 | close | fd | 0 or error |
| 37 | read | fd, buffer, count | bytes or error |
| 38 | write | fd, buffer, count | bytes or error |
| 39 | seek | fd, offset, whence | position or error |
| 40 | time | — | host seconds |
| 41 | random | — | deterministic xorshift value |
| 42 | argc | — | guest argument count |
| 43 | arg | index, buffer, size | copied length |
| 44 | thread_create | entry, arg, stack_size | handle or `-1` |
| 45 | thread_join | handle | exit code |
| 46 | thread_yield | — | 0 |
| 47 | thread_exit | code | halts the thread |
| 48 | futex_wait | address, expected | 0 blocked, 1 value mismatch |
| 49 | futex_wake | address, count | woken count |
| 50 | thread_self | — | current thread handle |
| 51 | file_dialog | mode, flags, path, capacity | path length or error |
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

`putchar`/`printf` (SYS 33) write the character to the common DISPLAY terminal
page, the same `TextDisplay` SYS 60 serves, and the CLI host additionally
echoes it to stdout. The debug serial COM page does not carry stdio output;
it is a separate stream. This is the kr216/kr232 family behaviour: their
runtime `putchar` writes their machine text display too.

`getchar` likewise reads the DISPLAY line editor through SYS 60
(`READ_LINE_PREFILL`): scripted input comes from `--display-input` /
`--display-inputfile` or the window's line editor, and a line is served with its
terminating newline, followed by `-1` at end of input. `SYSCALL #34` remains
the host-console input service; the `--console-input` options feed that console,
not stdio. This matches kr216 and kr232.

## Common display and the kernel's display entry

Vector 60 is the common display family (`docs/display-abi.md`): the host owns the
`krcm::display::TextDisplay` and serves the canonical block. KR32OS user programs
reach it through the kernel. The kernel reserves the kernel-owned user vector 79
(`SYSCALL_DISPLAY`), validates the block and every guest buffer against the user
page tables, and then issues SYS 60 from kernel mode; 60 itself is a host-owned
vector, so the host handler answers it before the kernel's vector table is
consulted. The kernel entry takes `R0` command, `R1` block address, `R2` byte
length and returns the family status/result in `R0` — the same registers as the
direct binding. Vector 79 is not a host service; the host handler declines it and
the software interrupt delivers to the kernel.

Thread services are provided by `vm::ClusterHost`, which maps one guest thread
per `core::Cluster` core and advances one core turn at a time. A thread handle
is `core + 1`; a mismatch in `futex_wait` returns immediately with `1`, and a
matching wait suspends the thread until `futex_wake`. Guest `thread_join` blocks
by servicing other runnable cores until the target exits and returns its exit
code. Each thread receives a TCB at `R11` with the offsets in
`include/kr32/vm/threads.h`: a 160-byte header (self, id, stack bounds, transform
stack pointer, FPR save pointer, current exception, TLS block) followed by a
128-byte FPR save area. The guest ABI that fixes those offsets is
[abi.md](abi.md), which KRCompiler inherits for KR32.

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
provided. `targets/kr32/runtime/fileio.s` holds the `krc_sys_sleep` stub and
`libc.c` the C wrapper.

The host blocks on the operating system's sleep — `Sleep` on Windows,
`nanosleep` on Unix, retrying `EINTR` with the remaining time — so the guest
retires no instructions while it waits; the host does not busy-wait either.
`vm::Host` serves the vector for `vm`, `run` and `os`; the debugger `Session`
and the `kr32 dbg` adapter route it through the same service, so a loaded or
debugged guest blocks identically. Because the host handler answers vector 64
before the guest vector table is consulted, a KR32OS user program can issue it
directly as well.

## Family memory hypercall (SYS 61)

Vector 6 is the kr32 binding of the family memory hypercall
(`../../krcm/docs/memory-abi.md`). The guest passes a six-word request block and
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

The `kr32 dbg` adapter serves vector 6 through the same
`kr32::vm::dispatch_memory` bridge, so a debug session and `kr32 vm` answer
identical requests.

## Bulk guest memory (deprecated raw services)

Vectors 77 and 78 are the raw bulk-memory services, kept for a caller that wants
the direct destination/source form and the error result. The C library uses
SYS 61 above instead. `vm::Host` services them for `vm`, `run` and `os`, and the
debugger session's handler does the same, so a program built against the krc
runtime reaches them under every runner. KR32OS user programs can use the same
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

The krc sysroot and KR32 runtime supply the C wrappers over these vectors —
`getchar`, `open`, `close`, `read`, `write`, `seek`, `sys_time`, `sleep`,
`sys_random`, `sys_argc`, and `sys_arg` — together with the standard headers that declare
them. This repository ships only the guest device and syscall headers under
`include/kr32/`; [libc.md](libc.md) lists them.

The krc runtime's `memcpy`, `memmove`, and `memset` build the SYS 61 request
block and make one host call, at every size; the guest never runs a byte loop.
The guest headers still declare the vector 77/78 wrappers as `sys_mem_copy` and
`sys_mem_fill`, the deprecated raw services, for callers that need the error
result.

The standalone debugger `Session` installs its own handler for vectors 32..43,
46, 50, and 51, and delegates 6, 35..41, 51, 60, 64, 77 and 78 to a `vm::Host`
rooted at the current directory, so a file selected through the dialog can be
opened by the guest and a sleeping guest blocks identically to `kr32 vm`.
Vectors 44, 45, 47..49, and 52..59 are not served there: a guest that needs
threads, futexes, or the extra file calls runs under `kr32 vm`.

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

The host callback is `HostOptions::file_dialog`. The command-line `kr32`
wrappers and the GUI debugger install the platform dialog when the UI is built;
tests inject a fake callback. A selected absolute path is recorded by the host
as an authorized path, so a guest `open(path, ...)` can use the returned path
without weakening the normal sandbox rule for other paths. Save does not create
the file: the guest still calls `open` with the desired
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
- `input`: text consumed by `getchar` before stdin.
- `console`: read a line from stdin when `input` is exhausted, so a session stays
  interactive after an `--inputfile` script.

Guest paths must be relative. Absolute paths and any `..` component are
rejected before the path is resolved. The resolved path must remain below the
canonical root. The host checks this on every open.

CLI:

```text
kr32 vm fileio.kr32 --fs-root sandbox --read-only --quota 4096 --arg hello
```

Build the image first with `krc` and `krld`; KRCompiler
`docs/krc-user-manual.md` gives the exact link line and the runtime objects it
needs.

## Shell

`kr32 shell` accepts `debug`, `dis`, `run`, `size`, `vm`, `version`, `history`,
`clear`, and `exit`; `run` is the `vm` alias. It keeps history and works from
piped input for scripted tests.

## DAP

`kr32 dap --stdio <image.kr32>` speaks DAP over stdio; `kr32 dap --port 4711
<image.kr32>` listens on loopback TCP. Implemented requests are `initialize`,
`launch`, `setBreakpoints`, `configurationDone`, `threads`, `stackTrace`,
`scopes`, `variables`, `continue`, `next`, `stepIn`, `stepOut`, `evaluate`,
`readMemory`, `disconnect`, and `terminate`. Events include `initialized`,
`stopped`, `exited`, and `terminated`. The server shares `DebugSession` with
the GUI and CLI.
