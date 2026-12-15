# 0081 — Millisecond sleep host service

| | |
|---|---|
| Status | Accepted |
| Date | 2026-12-14 |
| Scope | Host-service ABI (SYS 64), guest C API, KR32/KR216/KR232 runtimes and host routing, KR232 kernel forwarding |
| Supersedes | — |

## Context

The three KR-family targets share one host-service table: KR32's `SYSCALL`
vectors and KR216/KR232's `SYS` numbers use the same numbers wherever the
machines have the same service (files at 35–39 and 52–57, the family memory
hypercall at 6, display at 5 on KR216). The family had no sleep call. A guest
that wanted to pause could only poll a clock in a guest loop, which burns guest
instructions and, on KR216, has no `time` wrapper at all; a teaching program or
a timed display demo had no uniform way to wait.

A uniform millisecond sleep was requested for all three VMs, with the host
releasing the CPU for the requested time. Two naming questions follow. POSIX
`sleep(unsigned int)` in `<unistd.h>` counts **seconds**, while this service
must express milliseconds, and this sysroot has no `<unistd.h>` sleep. Adding
a differently-behaved function under the POSIX name would make a program that
was written against POSIX silently wait a thousand times too long.

## Decision

1. **One host-service number on every VM: SYS 64.** The host releases the CPU
   for the requested number of milliseconds and answers `0`. The argument is an
   `unsigned long`, which is 32 bits on all three targets:
   - KR32 passes it in `R0` and receives `0` in `R0`.
   - KR216 passes the 32-bit long in the `R2:R3` pair (low word `R2`) and
     receives `0` in `R2:R3`.
   - KR232 passes it in `R2` and receives `0` in `R2`.
2. **The guest API is `void sleep(unsigned long milliseconds)` declared in
   `krc/sysroot/include/stdlib.h`.** It is a krc extension, documented at the
   declaration and in the user manual: the unit is milliseconds, not POSIX
   seconds. `<unistd.h>` and a POSIX `sleep` are not added; a POSIX-shaped
   seconds sleep remains a separate future decision. `milliseconds == 0`
   returns immediately.
3. **The host actually releases the CPU.** Windows uses `Sleep`; Unix uses
   `nanosleep`, looping on `EINTR` with the remaining time so an interrupted
   sleep runs to at least its requested duration. The host does not busy-wait
   and does not approximate milliseconds at second granularity.
4. **Every guest runtime ships a wrapper, and every runner routes the vector.**
   - KR32: `krc_sys_sleep` in `targets/kr32/runtime/fileio.s`, `sleep` in
     `libc.c`. `vm::Host` serves vector 64; the debugger `Session` and the
     `kr32 dbg` adapter route it through the same host sleep, so a loaded or
     debugged guest behaves like `kr32 vm`. The host handler answers vector 64
     before the guest vector table, so a KR32OS user program can issue it
     directly.
   - KR216: `__krc_sleep` in `targets/kr216/runtime/syscalls.s`, `sleep` in
     `libc.c`; `Machine::do_sys` case 64 combines `R2:R3` and blocks.
   - KR232: `sleep` in `libc_full.c` calls `krc_sys_sleep` in `fileio_full.s`;
     `sleep` in the minimal kernel runtime `libc.c` calls the weak
     `krc_sys_sleep` fallback in `crt0.s`, which `fileio_full.s`'s strong
     definition replaces when both are linked (the same weak/strong pattern as
     the memory hypercall); `sleep` in the user runtime `libc_user.c` calls
     `__krc_sleep` in `syscall.s`, which traps with `SYSCALL 64`. The guest
     kernel (`targets/kr232/kernel/kernel.s`) forwards SYS 64 unchanged to the
     host; `Machine` case 64 handles it. No pointer crosses the boundary, so
     the kernel has no user range to validate.
5. **Tests and evidence.** Per-target guest fixtures check that the call links,
   `sleep(0)` and `sleep(20)` return, and the wait did not spin (a
   retired-instruction budget). Host-side VM tests assert that a 60 ms request
   takes at least 40 ms of wall time and far less than half of it in process
   CPU time, proving the host blocked rather than busy-waited; a seconds
   interpretation, a busy-wait and a spin are each caught by a separate
   assertion. KR32's unit case runs the guest through the debugger `Session`
   and the adapter; the KR232 user-mode case runs through the guest kernel.
6. **Documentation.** The host-service lists (`host-services.md`, `kr32
   host.md`, `kr216-isa.md` §13, `kr232-devices.md` §15.3,
   `kr232-isa.md` §13), the target ABI docs, the user manual, the sysroot
   README and the declaration's comment state the number, the registers, the
   millisecond unit and the non-POSIX name.

## Consequences

- The host-service table gains one number on all three VMs; none of the
  existing numbers moves. Objects, images, symbol names and the ISA encoding
  are unchanged.
- Runtime objects gain a few bytes for the wrapper and stub; kernel-mode KR232
  images that link `crt0.s` gain the weak `krc_sys_sleep` fallback. Guest
  images built from the tree's runtimes are deterministic and rebuild cleanly.
- A guest can pause without burning guest or host CPU. The call is not
  interruptible and reports no errno; the declared return type is `void` and the
  host always answers 0. A very large value blocks the run for that long; there
  is no maximum or cancellation mechanism.
- POSIX code that expects `sleep(seconds)` from `<unistd.h>` does not compile;
  this is intentional, and the comment and user manual name the difference.
- The KR232 kernel's syscall table gains 64 alongside the file-call forwards;
  a call number it does not implement still answers -2.

## Alternatives considered

- **POSIX `sleep(unsigned int)` in `<unistd.h>`, seconds.** Rejected: the
  requested granularity is milliseconds, and the POSIX name would make a
  correct-looking POSIX program sleep a thousand times too long. A seconds
  `sleep` can be added later as a separate decision.
- **`usleep` / `nanosleep` names or a `struct timespec`.** Rejected: the
  targets have different `long`/64-bit shapes (KR232 has no 64-bit integer),
  and the family wants one scalar `unsigned long` argument and one simple
  register convention.
- **`msleep` or another krc-only name.** Rejected: the familiar `sleep` name
  with milliseconds and a header comment that says so was chosen; the user
  manual makes the non-POSIX contract explicit.
- **Busy-wait on the host or a guest polling loop.** Rejected: the task requires
  the host to release the CPU; a loop would burn host CPU or guest instructions
  and would fail the timing and retired-instruction assertions.
- **Per-VM numbers.** Rejected: the family serves the same host service with the
  same number wherever the number is free; 64 is free on all three.
- **Returning an `int` status or errno.** Rejected: with no interruptible sleep
  and no failure path, the result is always 0; the public API is `void`, while
  the host still writes 0 in the result register so the ABI is observable.
- **Putting the service in `unistd.h`.** Rejected: `<unistd.h>`'s `sleep` is
  POSIX seconds; the krc extension lives in `<stdlib.h>` so the header and unit
  agree.
