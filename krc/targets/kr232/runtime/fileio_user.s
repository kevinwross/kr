; Host services for the full C/C++ runtime in user mode. The C side is the same
; libc_full.c as the kernel runtime; these wrappers reach the minimal kernel
; through SYSCALL instead of the kernel-mode SYS hypercall. The kernel handles
; display read/write itself and forwards the file, time, memory and sleep calls
; to the host. __kr232_syscall and __krc_memory_request come from syscall.s.

.text
.globl krc_sys_write
krc_sys_write:
  ld r6, #1
  cmp r2, r6
  beq krc_sys_write_display
  ld r6, #2
  cmp r2, r6
  bne krc_sys_write_file
krc_sys_write_display:
  mov r5, r2             ; stream tag: 1 stdout, 2 stderr
  ld r2, #1
  jmp __kr232_syscall
krc_sys_write_file:
  mov r5, r4
  mov r4, r3
  mov r3, r2
  ld r2, #38
  jmp __kr232_syscall

.globl krc_sys_read
krc_sys_read:
  ld r6, #0
  cmp r2, r6
  bne krc_sys_read_file
  ld r5, #0
  ld r2, #2
  jmp __kr232_syscall
krc_sys_read_file:
  mov r5, r4
  mov r4, r3
  mov r3, r2
  ld r2, #37
  jmp __kr232_syscall

.globl krc_sys_getchar
krc_sys_getchar:
  push r8
  push r9
  push r10
krc_sys_getchar_poll:
  ld r2, #2
  ld r3, #sys_char
  ld r4, #1
  ld r5, #0
  call __kr232_syscall
  ld r6, #1
  cmp r2, r6
  beq krc_sys_getchar_ready
  cmp r2, #0
  beq krc_sys_getchar_eof
  jmp krc_sys_getchar_poll
krc_sys_getchar_ready:
  ld r8, #sys_char
  ldbu r2, [r8]
  jmp krc_sys_getchar_done
krc_sys_getchar_eof:
  ld r2, #-1
krc_sys_getchar_done:
  pop r10
  pop r9
  pop r8
  ret

.globl krc_sys_time
krc_sys_time:
  ld r5, #0
  ld r4, #0
  ld r3, #0
  ld r2, #3
  jmp __kr232_syscall

.globl krc_sys_sleep
krc_sys_sleep:
  jmp __krc_sleep

.globl krc_sys_open
krc_sys_open:
  ld r5, #0
  mov r4, r3
  mov r3, r2
  ld r2, #35
  jmp __kr232_syscall

.globl krc_sys_close
krc_sys_close:
  ld r5, #0
  ld r4, #0
  mov r3, r2
  ld r2, #36
  jmp __kr232_syscall

.globl krc_sys_seek
krc_sys_seek:
  mov r5, r4
  mov r4, r3
  mov r3, r2
  ld r2, #39
  jmp __kr232_syscall

.globl krc_sys_unlink
krc_sys_unlink:
  ld r5, #0
  ld r4, #0
  mov r3, r2
  ld r2, #52
  jmp __kr232_syscall

.globl krc_sys_rename
krc_sys_rename:
  ld r5, #0
  mov r4, r3
  mov r3, r2
  ld r2, #53
  jmp __kr232_syscall

.globl krc_sys_stat
krc_sys_stat:
  mov r5, r4
  mov r4, r3
  mov r3, r2
  ld r2, #54
  jmp __kr232_syscall

.globl krc_sys_truncate
krc_sys_truncate:
  ld r5, #0
  mov r4, r3
  mov r3, r2
  ld r2, #55
  jmp __kr232_syscall

.globl krc_sys_getcwd
krc_sys_getcwd:
  ld r5, #0
  mov r4, r3
  mov r3, r2
  ld r2, #56
  jmp __kr232_syscall

.globl krc_sys_chdir
krc_sys_chdir:
  ld r5, #0
  ld r4, #0
  mov r3, r2
  ld r2, #57
  jmp __kr232_syscall

.globl krc_sys_argc
krc_sys_argc:
  ld r2, #0
  ret

.globl krc_sys_arg
krc_sys_arg:
  ld r2, #-1
  ret

.globl krc_sys_dup
krc_sys_dup:
  ld r2, #-1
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

; _Exit and abort stop without running the atexit handlers. exit() itself lives
; in libc_full.c so an unused exit prunes the atexit registry from a GC link.
.globl __krc_exit_now
__krc_exit_now:
  mov r3, r2
  ld r5, #0
  ld r4, #0
  ld r2, #0
  jmp __kr232_syscall

.weak putchar
putchar:
  push r8
  push r9
  push r10
  mov r9, r2
  ld r3, #sys_char
  stb [r3], r2
  ld r2, #1
  ld r4, #1
  ld r5, #0
  call __kr232_syscall
  mov r2, r9
  pop r10
  pop r9
  pop r8
  ret

.data
sys_char:
  .byte 0

.weak __krc_current_exception
__krc_current_exception:
  .word 0

.text
.weak _Unwind_Resume
_Unwind_Resume:
  ld r3, #1
  ld r5, #0
  ld r4, #0
  ld r2, #0
  jmp __kr232_syscall

.weak __krc_eh_terminate
__krc_eh_terminate:
  ld r3, #134
  ld r5, #0
  ld r4, #0
  ld r2, #0
  jmp __kr232_syscall
