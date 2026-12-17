.globl _start
.text
; A raw SYSCALL must preserve the C ABI's callee-saved registers. This fixture
; bypasses the C stubs (which also save R8-R10) and checks R8, R9, R10, R12 and
; FP across the kernel's WRITE call, whose handler uses R8-R10 internally.
_start:
  ld r8, #0x1234
  ld r9, #0x2345
  ld r10, #0x3456
  ld r12, #0x4567
  ld r13, #0x5678
  ld r7, #1
  ld r2, #1
  ld r3, #buf
  ld r4, #1
  syscall
  ld r5, #0x1234
  cmp r8, r5
  bne fail1
  ld r5, #0x2345
  cmp r9, r5
  bne fail2
  ld r5, #0x3456
  cmp r10, r5
  bne fail3
  ld r5, #0x4567
  cmp r12, r5
  bne fail4
  ld r5, #0x5678
  cmp r13, r5
  bne fail5
  ld r7, #0
  ld r2, #0
  syscall
fail1:
  ld r2, #1
  ld r7, #0
  syscall
fail2:
  ld r2, #2
  ld r7, #0
  syscall
fail3:
  ld r2, #3
  ld r7, #0
  syscall
fail4:
  ld r2, #4
  ld r7, #0
  syscall
fail5:
  ld r2, #5
  ld r7, #0
  syscall
.data
buf:
  .byte 0x58
