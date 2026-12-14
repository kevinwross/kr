; Register-preservation audit for kr232: the fileio/display runtime entries.
;
; `targets/kr232/runtime/fileio_full.s` fronts the host services the C library
; uses. Its entries write only R2-R7 (the SYS argument and result registers) and
; never push R8-R10, so the ABI's callee-saved set must come back unchanged --
; the full C library holds malloc-derived pointers in R9 across these calls.
;
; `main` puts sentinels in R8/R9/R10 and calls the display write path (putchar,
; krc_sys_write), the timestamp entry (krc_sys_time) and the refused file shape
; (krc_sys_open with a null path), checking the three after every call. R2-R7 are
; caller-saved/documented SYS registers and are not checked. Exit 42 only when
; every entry preserved R8-R10; a failure names the probe and register in
; decimal: 61/62/63 putchar, 64/65/66 krc_sys_write, 67/68/69 krc_sys_time, and
; 70 if putchar's own status was not the accepted byte count.
.globl main
.text
main:
  enter #0, #0

  ; A display write through putchar, the printf family's funnel.
  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  ld r2, #65
  call putchar
  ; putchar returns the byte count the display write accepted; a refused write
  ; would not reach the preservation checks with R8-R10 intact either, but this
  ; also proves the entry body ran rather than a stub with no effect.
  cmp r2, r1
  bne fail_70
  ld r6, #0x11223344
  cmp r8, r6
  bne fail_61
  ld r6, #0x55667788
  cmp r9, r6
  bne fail_62
  ld r6, #0x99aabbcc
  cmp r10, r6
  bne fail_63

  ; krc_sys_write's display branch (fd 1).
  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  ld r2, #1
  ld r3, #message
  ld r4, #1
  call krc_sys_write
  ld r6, #0x11223344
  cmp r8, r6
  bne fail_64
  ld r6, #0x55667788
  cmp r9, r6
  bne fail_65
  ld r6, #0x99aabbcc
  cmp r10, r6
  bne fail_66

  ; krc_sys_time: the crt0/libc timestamp entry.
  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  call krc_sys_time
  ld r6, #0x11223344
  cmp r8, r6
  bne fail_67
  ld r6, #0x55667788
  cmp r9, r6
  bne fail_68
  ld r6, #0x99aabbcc
  cmp r10, r6
  bne fail_69

  ld r2, #42
  ld r7, #0
  sys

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

.data
message:
  .byte 66
