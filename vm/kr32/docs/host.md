# Host services and sandbox

The guest reaches the host through `SYSCALL` vectors 32..60 and the bulk-memory
vectors 77/78. Vectors 32..43 and 51..59 are host services; 44..50 are the thread
and futex services, provided by `vm::ClusterHost` rather than by `vm::Host`;
vector 60 is the common display family (`docs/display-abi.md`).
Arguments are in `R0..R3`; the result is in `R0`. Errors are small negative
values (`0xFFFFFFFF` for an unsupported or failed operation, `0xFFFFFFFC` for a
bad argument or buffer).

| Vector | Name | Arguments | Result |
| --- | --- | --- | --- |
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
| 77 | mem_copy | destination, source, count | count or `-errno` |
| 78 | mem_fill | destination, pattern, count, element_size | count or `-errno` |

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

## Bulk guest memory

Vectors 77 and 78 move guest memory in the host, so a frame-sized copy or fill
costs one `SYSCALL` instead of a guest byte loop. `vm::Host` services them for
`vm`, `run` and `os`, and the debugger session's handler does the same, so a
program built against the krc runtime reaches them under every runner. KR32OS
user programs use the same vectors: the host services them through the emulated
MMU before the kernel vector table is consulted, which is why
`kr32os/kernel/syscall.c` does not dispatch them.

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
`getchar`, `open`, `close`, `read`, `write`, `seek`, `sys_time`, `sys_random`,
`sys_argc`, and `sys_arg` — together with the standard headers that declare
them. This repository ships only the guest device and syscall headers under
`include/kr32/`; [libc.md](libc.md) lists them.

The krc runtime's `memcpy`, `memmove`, and `memset` route sizes of 64 bytes or
more through `mem_copy`/`mem_fill`; smaller sizes stay an inline byte loop. The
guest headers declare the vector 77/78 wrappers as `sys_mem_copy` and
`sys_mem_fill` for callers that need the error result.

The standalone debugger `Session` installs its own handler for vectors 32..43,
46, 50, and 51, and delegates 35..41 and 51 to a `vm::Host` rooted at the current
directory, so a file selected through the dialog can be opened by the guest.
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
