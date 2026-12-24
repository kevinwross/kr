; A user-mode startup: the kernel enters `main` with K = 0, where the kernel-only
; hypercall `sys` would fault, so the status goes back through `SYSCALL` call 0.
; The kernel-mode crt0.s stays as it is for programs that run without a kernel.
.globl _start
.text
_start:
  ld r8, #__init_array_start
  ld r9, #__init_array_end
init_loop:
  cmp r8, r9
  bcs init_done
  ld r7, [r8]
  call r7
  add r8, #4
  jmp init_loop
init_done:
  call main
  push r2
  ld r8, #__fini_array_end
  ld r9, #__fini_array_start
fini_loop:
  cmp r9, r8
  bcs fini_done
  sub r8, #4
  ld r7, [r8]
  call r7
  jmp fini_loop
fini_done:
  pop r2
  ld r7, #0
  syscall

; unsigned krc_cycles(void) -- R2 carries a C function's result.
.globl krc_cycles
krc_cycles:
  rdcycle
  ret
