; Register-preservation audit for kr232: generated direct calls and the
; external/leaf boundary.
;
; `main` puts the compiler's callee-saved homes (R9, R10) into recognizable
; sentinels and calls two functions from another translation unit, compiled by
; krc at its default level: a leaf and a function that itself makes calls. Each
; compiled callee that writes a callee-saved home must save and restore it, so
; the sentinels must come back unchanged. The callees count their own calls in
; globals that `main` reads back, so the row cannot pass on a call that never
; ran.
;
; R8 is deliberately not checked: the backend keeps it as the address scratch and
; the ABI records it as caller-saved, so a generated callee may overwrite it.
; R2-R7 are caller-saved for the same reason. The exit status is 42 only when
; every call ran and both callee-saved sentinels came back; a failure names the
; check in decimal.
.globl main
.text
main:
  enter #0, #0

  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  ld r2, #5
  call preserve_leaf
  ld r2, #5
  call preserve_nested

  ; Both callees ran exactly once.
  ld r6, #preserve_leaf_calls
  ld r6, [r6]
  cmp r6, r1
  bne fail_61
  ld r6, #preserve_nested_calls
  ld r6, [r6]
  cmp r6, r1
  bne fail_62

  ld r6, #0x55667788
  cmp r9, r6
  bne fail_63
  ld r6, #0x99aabbcc
  cmp r10, r6
  bne fail_64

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
