; Register-preservation audit for kr232: the SYS hypercall, the trap frame, and
; the user-mode trampoline that fronts the kernel interface.
;
; A kernel-mode image issues `sys` directly; the trap saves only {EFP, PC, flags,
; SP} in its 16-byte frame (ISA §11.3), so SYS must leave every general register
; alone except the documented result registers R2/R3 and the call number R7.
;
; The SYS/hypercall half of that is the `sys` instruction. The SYSCALL half is
; `targets/kr232/runtime/syscall.s` (`__kr232_syscall`), which moves the C
; arguments into R7/R2-R4, wraps the trap in push/pop of R8-R10, and relies on
; the trap frame not carrying them. This image installs its own trap-9 handler
; (the reset table is at 0x0100, so vector 9 is 0x0124) whose only job is `iret`,
; which lets the real trampoline run in an executable row with no guest kernel.
;
; `main` puts sentinels in R4/R5/R6/R8/R9/R10 and checks them after every probe.
; Exit 42 only when each probe preserved them; a failure names the probe and
; register in decimal: 61..66 SYS 3 (R4,R5,R6,R8,R9,R10), 67..72 the refused SYS 6,
; 73 if SYS 6 did not refuse, 74..76 the __kr232_syscall trampoline (R8,R9,R10).
.globl main
.text
main:
  enter #0, #0

  ; Trap vector 9 (SYSCALL) at the reset table: the trampoline's `syscall`
  ; enters this handler, which only restores the frame.
  ld r6, #0x124
  ld r3, #test_syscall_handler
  st [r6], r3

  ; SYS 3, time: the result arrives in R2 and R3; everything else must not move.
  ld r4, #0x10203040
  ld r5, #0x50607080
  ld r6, #0x90a0b0c0
  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  ld r7, #3
  sys
  ld r3, #0x10203040
  cmp r4, r3
  bne fail_61
  ld r3, #0x50607080
  cmp r5, r3
  bne fail_62
  ld r3, #0x90a0b0c0
  cmp r6, r3
  bne fail_63
  ld r3, #0x11223344
  cmp r8, r3
  bne fail_64
  ld r3, #0x55667788
  cmp r9, r3
  bne fail_65
  ld r3, #0x99aabbcc
  cmp r10, r3
  bne fail_66

  ; SYS 6 with a refused request shape: the host answers an error status and
  ; leaves memory untouched, so this checks only the trap's register behaviour.
  ld r4, #0x10203040
  ld r5, #0x50607080
  ld r6, #0x90a0b0c0
  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  mov r2, r0
  mov r3, r0
  ld r7, #6
  sys
  ; A refused request answers a negative status; a zero or positive value means
  ; the hypercall took a different path than this row describes.
  cmp r2, r0
  bge fail_73
  ld r3, #0x10203040
  cmp r4, r3
  bne fail_67
  ld r3, #0x50607080
  cmp r5, r3
  bne fail_68
  ld r3, #0x90a0b0c0
  cmp r6, r3
  bne fail_69
  ld r3, #0x11223344
  cmp r8, r3
  bne fail_70
  ld r3, #0x55667788
  cmp r9, r3
  bne fail_71
  ld r3, #0x99aabbcc
  cmp r10, r3
  bne fail_72

  ; The user-mode trampoline: C arguments in R2-R4, the trap underneath. Its own
  ; push/pop of R8-R10 is what this probe exercises.
  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  ld r2, #3
  mov r3, r0
  mov r4, r0
  call __kr232_syscall
  ld r6, #0x11223344
  cmp r8, r6
  bne fail_74
  ld r6, #0x55667788
  cmp r9, r6
  bne fail_75
  ld r6, #0x99aabbcc
  cmp r10, r6
  bne fail_76

  ld r2, #42
  ld r7, #0
  sys

; The audit's trap-9 handler. enter_trap pushed {EFP, PC, flags, SP}; IRET
; restores exactly those and no general register is part of the frame. A real
; kernel uses R8-R10, so this handler deliberately writes them: the trampoline's
; own push/pop is then the only thing that can preserve the caller's values, and
; the R8/R9/R10 checks after the call prove it does.
test_syscall_handler:
  ld r8, #0xdeadbeef
  ld r9, #0xfeedface
  ld r10, #0xcafebabe
  iret

fail_61:
  ld r2, #61
  ld r7, #0
  sys
fail_62:
  ld r2, #62
  ld r7, #0
  sys
fail_63:
  ld r2, #63
  ld r7, #0
  sys
fail_64:
  ld r2, #64
  ld r7, #0
  sys
fail_65:
  ld r2, #65
  ld r7, #0
  sys
fail_66:
  ld r2, #66
  ld r7, #0
  sys
fail_67:
  ld r2, #67
  ld r7, #0
  sys
fail_68:
  ld r2, #68
  ld r7, #0
  sys
fail_69:
  ld r2, #69
  ld r7, #0
  sys
fail_70:
  ld r2, #70
  ld r7, #0
  sys
fail_71:
  ld r2, #71
  ld r7, #0
  sys
fail_72:
  ld r2, #72
  ld r7, #0
  sys
fail_73:
  ld r2, #73
  ld r7, #0
  sys
fail_74:
  ld r2, #74
  ld r7, #0
  sys
fail_75:
  ld r2, #75
  ld r7, #0
  sys
fail_76:
  ld r2, #76
  ld r7, #0
  sys
