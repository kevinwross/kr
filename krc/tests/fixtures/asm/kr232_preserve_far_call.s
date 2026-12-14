; Register-preservation audit for kr232: far-call relaxation.
;
; A direct call is `call rel16`, which touches no general register. When the
; target does not fit that reach -- and for every call in an object assembled
; with --far-calls -- the assembler relaxes it to
;
;     ld r7, #target
;     call r7
;
; so the veneer owns R7. R7 is the address/relaxation scratch; R8-R10 and R12
; are the callee-saved homes the allocator uses, so they must survive the veneer
; and the callee.
;
; `far_leaf` below is a bare `ret`, so nothing after the veneer can change R7:
; comparing R7 with the callee's address proves the veneer wrote it, while the
; R8/R9/R10/R12 sentinels prove the far form does not disturb callee-saved homes.
.globl main
.text
main:
  enter #0, #0

  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  ld r12, #0xdeadbeef
  call far_leaf

  ld r6, #far_leaf
  cmp r7, r6
  bne fail_r7
  ld r6, #0x11223344
  cmp r8, r6
  bne fail_r8
  ld r6, #0x55667788
  cmp r9, r6
  bne fail_r9
  ld r6, #0x99aabbcc
  cmp r10, r6
  bne fail_r10
  ld r6, #0xdeadbeef
  cmp r12, r6
  bne fail_r12

  ld r2, #42
  ld r7, #0
  sys

fail_r7:
  ld r2, #61
  ld r7, #0
  sys
fail_r8:
  ld r2, #61
  ld r7, #0
  sys
fail_r9:
  ld r2, #61
  ld r7, #0
  sys
fail_r9:
  ld r2, #62
  ld r7, #0
  sys
fail_r10:
  ld r2, #63
  ld r7, #0
  sys
fail_r12:
  ld r2, #64
  ld r7, #0
  sys

far_leaf:
  ret
