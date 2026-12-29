; Host services for the C runtime, kernel mode. Standard input and output are the
; host text display (kr232-devices.md §7): SYS 1 writes characters to the terminal
; page and SYS 2 reads display input. The console page is the debug serial stream and
; nothing here touches it; a program that wants COM calls the console registers
; directly. File calls (descriptors other than 0/1) go to the host sandbox through
; SYS 35-39 and 52-57, the same numbers kr32 uses; the block device page 1 is the
; register-level face of the same sandbox (kr232-devices.md §11).
;
; Register use matches the SYS convention: R2, R3, R4 carry the arguments and R2
; brings the answer back, which is the same order the C side passes them in.

; SYS 6, the family memory hypercall (krcm/docs/memory-abi.md): R2 = request
; block, R3 = block byte length, R2 = byte count or a negative status. The full
; C runtime's memcpy/memmove/memset build the six-word block and call here; a
; kernel-mode image issues SYS directly, so the host validates the request and
; performs the operation.
.globl __krc_memory_request
__krc_memory_request:
  ld r7, #6
  sys
  ret

.globl krc_sys_write
krc_sys_write:
  ld r5, #1
  cmp r2, r5
  beq display_write
  ld r5, #2
  cmp r2, r5
  bne write_file
display_write:
  ld r7, #1              ; display write: R2 descriptor, R3 address, R4 count
  sys
  ret
write_file:
  ld r7, #38             ; sandbox write: fd, buffer, count
  sys
  ret

.globl krc_sys_read
krc_sys_read:
  ld r5, #0
  cmp r2, r5
  bne read_file
  ld r7, #2              ; display read: the same three registers
  sys
  ret
read_file:
  ld r7, #37             ; sandbox read: fd, buffer, count
  sys
  ret

; One byte of display input. The host answers 1 with the byte in sys_char, 0 at end
; of input, and -1 while the source is open and nothing has been typed yet; the
; library polls that case until the host delivers a byte or closes the source.
.globl krc_sys_getchar
krc_sys_getchar:
sys_char_poll:
  ld r7, #2
  ld r2, #0              ; the display input stream
  ld r3, #sys_char
  ld r4, #1
  sys
  cmp r2, #1
  beq sys_char_ready
  cmp r2, #0
  beq sys_char_eof
  bmi sys_char_poll
sys_char_eof:
  ld r2, #-1
  ret
sys_char_ready:
  ld r5, #sys_char
  ldbu r2, [r5]
  ret

.globl krc_sys_time
krc_sys_time:
  ld r7, #3              ; R2 = low word, R3 = high word; the profile has no 64-bit
  sys                        ; integer, so the low word is the answer
  ret

; SYS 64, the family millisecond sleep (krc/docs/decisions/0081-millisecond-sleep-host-service.md):
; R2 is the duration in milliseconds and the host answers 0 in R2 after releasing
; the CPU for that long. A kernel-mode image runs without the kr232 kernel, so the
; call reaches the emulator directly; the user-mode path reaches the same SYS
; through the kernel's forwarding.
.globl krc_sys_sleep
krc_sys_sleep:
  ld r7, #64
  sys
  ret

; No kr232 device is a file. Each of these answers -1, which the C library turns
; into a failed call rather than a missing symbol.
.globl krc_sys_open
krc_sys_open:
  ld r7, #35
  sys
  ret

.globl krc_sys_close
krc_sys_close:
  ld r7, #36
  sys
  ret

.globl krc_sys_seek
krc_sys_seek:
  ld r7, #39
  sys
  ret

.globl krc_sys_unlink
krc_sys_unlink:
  ld r7, #52
  sys
  ret

.globl krc_sys_argc
krc_sys_argc:
  ld r2, #0              ; no command line: nothing can pass one
  ret

.globl krc_sys_arg
krc_sys_arg:
  ld r2, #-1
  ret

; _Exit and abort stop without running the atexit handlers. exit() itself lives
; in libc_full.c so a program that never calls exit also prunes the atexit
; registry (and the heap data in the same section) from a GC link.
.globl __krc_exit_now
__krc_exit_now:
  ld r7, #0
  sys
  ret

; Fallback for a program that links fileio_full without libc_full. The C
; runtime supplies a strong putchar that routes through stdout; the linker
; prefers it when present.
.weak putchar
putchar:
  ld r3, #sys_char
  stb [r3], r2
  ld r7, #1
  ld r2, #1
  ld r4, #1
  sys
  ret

.data
sys_char:
  .byte 0

; The exception runtime lives in eh.s. The C library references these two names
; unconditionally, so they must resolve even in a program that never throws: both
; are weak here and strong in eh.s, and the linker prefers the strong definition.
; A program that links only libc_full gets this zero word and the trap stub; a
; program that links eh.s gets the unwinder (ADR 0065).
.weak __krc_current_exception
__krc_current_exception:
  .word 0

.text
; The weak stub: a throw that reaches here stops with status 1 rather than
; walking an absent table. A program that actually uses exceptions links eh.s,
; whose strong definition overrides this one.
.weak _Unwind_Resume
_Unwind_Resume:
  ld r2, #1
  ld r7, #0
  sys

; A destructor or copy constructor call is an invoke into a terminate pad even
; in a program that never throws (ADR 0068), so its runtime entry has to resolve
; without the exception runtime linked. Reaching it needs a throw, which needs
; eh.s, whose strong definition replaces this one; the status is the
; uncaught-exception status the real entry uses.
.weak __krc_eh_terminate
__krc_eh_terminate:
  ld r2, #134
  ld r7, #0
  sys

.globl krc_sys_rename
krc_sys_rename:
  ld r7, #53
  sys
  ret

.globl krc_sys_stat
krc_sys_stat:
  ld r7, #54
  sys
  ret
.text
; The remaining host services have no kr232 device behind them, so each answers -1
; rather than leaving the library with a name no object defines.
.globl krc_sys_chdir
krc_sys_chdir:
  ld r7, #57
  sys
  ret

.globl krc_sys_dup
krc_sys_dup:
  ld r2, #-1
  ret

.globl krc_sys_getcwd
krc_sys_getcwd:
  ld r7, #56
  sys
  ret

.globl krc_sys_truncate
krc_sys_truncate:
  ld r7, #55
  sys
  ret


.globl krc_sys_dup2
krc_sys_dup2:
  ld r2, #-1
  ret

.globl krc_sys_isatty
krc_sys_isatty:
  ld r2, #-1
  ret

.globl krc_sys_pipe
krc_sys_pipe:
  ld r2, #-1
  ret

.globl krc_sys_fcntl
krc_sys_fcntl:
  ld r2, #-1
  ret
