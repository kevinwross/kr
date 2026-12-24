# Host services

**Status:** KR32, KR216 and KR232 host services are implemented. The KR16 section records the removed target's surface: `targets/kr16/runtime/host.s` held the `SYS` wrappers and `fileio.c` the stream layer.

## KR32

The runtime reaches the host through the KR32 `SYSCALL` vectors. The C ABI
places arguments in `R0`–`R3`; the host result is returned in `R0`. Negative
results are host error codes.

### Wrapper layers

1. `targets/kr32/runtime/fileio.s` provides raw `krc_sys_*` stubs that execute
   the vector and return the host result unchanged.
2. `targets/kr32/runtime/libc.c` provides the public C wrappers. A negative host
   result becomes `-1`, and `errno` receives the negated code.
3. `sysroot/include/krc/host.h` declares the public wrappers and open flags.

### Services

| Wrapper | Vector | Arguments | Result |
|---|---:|---|---|
| `getchar` | 34 | — | byte or `-1` |
| `open` | 35 | path, flags | descriptor or `-1` |
| `close` | 36 | descriptor | `0` or `-1` |
| `read` | 37 | descriptor, buffer, count | bytes or `-1` |
| `write` | 38 | descriptor, buffer, count | bytes or `-1` |
| `seek` | 39 | descriptor, offset, whence | position or `-1` |
| `sys_time` | 40 | — | host seconds |
| `sys_argc` | 42 | — | argument count |
| `sys_arg` | 43 | index, buffer, size | copied length or `-1` |
| `unlink` | 52 | path | `0` or `-1` |
| `rename` | 53 | old path, new path | `0` or `-1` |
| `stat` | 54 | path, buffer, capacity | `0` or `-1` |
| `truncate` | 55 | path, length | `0` or `-1` |
| `getcwd` | 56 | buffer, capacity | length or `-1` |
| `chdir` | 57 | path | `0` or `-1` |
| `dup` | 58 | descriptor | descriptor or `-1` |
| `dup2` | 59 | source, target | target or `-1` |
| `__krc_display` | 60 | command, block address, block length | status or result |
| `sleep` | 64 | milliseconds (`R0`) | `0` after the host releases the CPU |

`sleep` (vector 64, ADR 0081) is a krc extension: the value is `unsigned long`
milliseconds, not POSIX seconds. `void sleep(unsigned long milliseconds)` is
declared in `<stdlib.h>`; `<unistd.h>` has no `sleep`. The host blocks on the
operating system's sleep (`Sleep` on Windows, `nanosleep` on Unix, retrying
`EINTR` with the remaining time), so the guest retires no instructions while it
waits; `0` returns immediately. `machine.SYSCALL` handlers in the `kr32 dbg`
Session and adapter also route vector 64, so a loaded or debugged guest blocks
the same way as under `kr32 vm`. `targets/kr32/runtime/fileio.s` holds the
stub and `libc.c` the C wrapper.

`putchar` (vector 33) and `exit` (vector 32) remain in `crt0.s`.

Vector 60 is the kr32 binding of the common display family
(`docs/display-abi.md`): one reserved vector for every command, R0 = command then
the status or result, R1 = the canonical 32-bit argument block and R2 = its byte
length. `targets/kr32/runtime/display.c` holds the `<krc/display.h>` wrappers and
`targets/kr32/runtime/display_call.s` the trampoline; both are staged in
`kr32/lib` with the runtime. The host owns the screen and the input queues, and a
guest buffer the host cannot address is `DISPLAY_BAD_ARGUMENT`, never a fault.
The binding is documented in `../../vm/kr32/docs/display-abi.md`.

### Open flags

| Flag | Value |
|---|---:|
| `KRC_OPEN_READ` | 0 |
| `KRC_OPEN_WRITE` | 1 |
| `KRC_OPEN_READ_WRITE` | 2 |
| `KRC_OPEN_CREATE` | 4 |
| `KRC_OPEN_TRUNCATE` | 8 |
| `KRC_OPEN_APPEND` | 16 |

### errno

`errno` is a macro expanding to `*__krc_errno_location()`. The runtime stores
the code in `krc_errno`. Codes are the positive host error values; the current
`errno.h` names `EDOM`, `ERANGE`, `EINVAL`, `ENOMEM`, and `ENOENT`.

### Sandbox

The KR32 VM roots file services at the host's current directory. Paths outside
that root are rejected unless obtained through a host dialog. Guest paths are
UTF-8 and are passed through unchanged.

## KR16

The KR16 VM exposes `SYS #n` with the service block in `R0`. The block holds
four 16-bit arguments followed by four 16-bit results. Service 0 is the version
call, which reports the ABI version and a capability mask; services 1–13 are
`OPEN`, `CLOSE`, `READ`, `WRITE`, `SEEK`, `STAT`, `UNLINK`, `RENAME`,
`MKDIR`, `READDIR`, `TIME`, `RANDOM`, and `FSINFO`. Open flags are
`0` read-only, `1` write-only, `2` read-write, or optionally `0x0100` create,
`0x0200` truncate, `0x0400` append, `0x0800` exclusive. A single transfer is
limited to 4096 bytes, a guest path to 255 bytes, sixteen files may be open at
once, and a directory entry is 64 bytes with a name of at most 59. The KR16
runtime provides string, memory, allocation, console output, and — through
`targets/kr16/runtime/fileio.c` over `host.s` — the standard stream functions.
`<stdio.h>` declares a KR16 branch because the stream record is sixteen-bit: the
profile gets `FILE`, `fopen`, `fclose`, `fread`, `fwrite`, `fgetc`,
`fputc`, `putc`, `fgets`, `fputs`, `ungetc`, `ftell`,
`fseek`, `feof`, `ferror`, `clearerr`, `remove`, `rename`, and
`stdout`/`stderr` as lazily initialised streams over descriptors 1 and 2. A seek
is absolute or relative to the stream's own position; `SEEK_END` is refused
because the host offers no size query through the seek service. A data pointer
whose initialiser needs a relocation is not emitted on this profile, which is why
`stdout` is a call rather than a global.

## KR216

The KR216 runtime reaches the host through the `SYS` instruction (`targets/kr216/runtime/syscalls.s`):
R7 carries the call number, the arguments are in R2-R5, and the result comes back in R2. The
staged header `<krc/display.h>` and `targets/kr216/runtime/display.c` wrap the display family;
`targets/kr216/runtime/libc.c` wraps the file calls (`open`, `close`, `read`, `write`, `seek`)
over the `__krc_file_*` trampolines in `syscalls.s`; the same runtime builds the unbuffered
`FILE` streams, `fprintf`/`vfprintf` and `dprintf`/`vdprintf` on those wrappers.

| Call | Runtime wrapper | Arguments | Result |
|---:|---|---|---|
| 0 | `__krc_exit` | status | — |
| 1 | `__krc_write`, `__krc_debug_write` | fd, address, length | bytes written |
| 2 | — (the host implements it; no runtime wrapper) | fd, address, length | bytes read |
| 3 | — | — | seconds in R2:R3 |
| 4 | — | address, length | debug bytes appended to the diagnostics |
| 5 | `__krc_display` | command, block address, block length | status or result |
| 6 | — (the family memory hypercall; `memory.inc` calls `__krc_memory_request`) | request block, block length | byte count or negative status |
| 35-39 | `open`, `close`, `read`, `write`, `seek` | per `kr216-isa.md` §13.1 | result or negative error |
| 64 | `sleep` | `R2:R3` = 32-bit milliseconds (low word R2) | `0` in R2:R3 after the host releases the CPU |

Call 64 (ADR 0081) is the krc extension `void sleep(unsigned long milliseconds)`
declared in `<stdlib.h>`: milliseconds, not POSIX seconds. The host blocks on
the operating system's sleep, so the guest retires no instructions while it
waits; `0` returns immediately. The trampoline is `__krc_sleep` in
`targets/kr216/runtime/syscalls.s`; the C ABI already passes the 32-bit long in
the R2:R3 pair the machine reads.

**The console (calls 1 and 2, and the `0xFF00`/`0xFF02`/`0xFF04` registers) is the debug
serial port.** Standard input and output are the text display: `putchar`, `puts` and `printf`
write through the SYS 5 `PUT_CHAR`/`PUT_STRING` commands, and `getchar`/`getc` read the host
line editor through `READ_LINE`. `__krc_debug_write(buffer, count)` is the explicit serial
path; nothing in stdio uses calls 1 or 2. The display ABI, its statuses (including
`DISPLAY_END_OF_INPUT`) and the close rule are in `display-abi.md`; the kr216 binding is
`../kr216/kr216-display.md`.

## KR232

The KR232 runtime reaches the host through `SYS` (`kr232-isa.md` §13): R7 is the
call number, R2-R5 carry the arguments and R2 returns the result. A kernel-mode
image, which runs without the guest kernel, issues `SYS` directly; a user-mode
program traps with `SYSCALL` and the guest kernel
(`targets/kr232/kernel/kernel.s`) forwards the host numbers unchanged. The
host-service numbers are kr32's: SYS 6 (family memory hypercall), 35-39 and
52-57 (host filesystem) and 64 (millisecond sleep); `kr232-devices.md` §15.3
lists the SYS surface and §13 of the ISA covers the original 0-4 host calls.

SYS 64 (ADR 0081) is the krc extension `void sleep(unsigned long milliseconds)`
declared in `<stdlib.h>`: R2 is milliseconds and R2 returns 0 after the host
releases the CPU; 0 returns immediately. The full kernel-mode runtime
(`libc_full.c`) calls `krc_sys_sleep` in `fileio_full.s`; the minimal kernel
runtime (`libc.c`) calls the weak `krc_sys_sleep` fallback in `crt0.s`; the
user runtime (`libc_user.c`) calls `__krc_sleep` in `syscall.s`, which traps to
the kernel and is forwarded. No pointer crosses the boundary for this call, so
the kernel forwards it like the file calls.

## Linking

`cmake/LinkRuntime.cmake` adds the KR32 host stubs to every runtime link by
default. `krc` and `krld` do not inject host services themselves; a target image
that calls a host wrapper must link the runtime objects.
