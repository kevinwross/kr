; Register-preservation audit for kr232: exception/landing-pad boundaries.
;
; The unwinder is not a call the ABI can preserve registers for: `__cxa_throw`
; and the walk own R8, R9 and R10 as their state, and a landing pad is entered by
; a jump, not by a return from the throw. What makes that safe for the caller is
; that a function containing a landing pad saves the full callee-saved set in its
; prologue and restores it at every return, so the throw path's clobbers cannot
; leak out of the function.
;
; `main` puts sentinels in R9/R10 and calls a C++ function that throws and catches
; a class-type exception internally. R8 is not checked: it is address scratch and
; the throw path uses it as state. The exit status is 42 only when the caller's R9
; and R10 came back unchanged.
.globl main
.text
main:
  enter #0, #0

  ld r8, #0x11223344
  ld r9, #0x55667788
  ld r10, #0x99aabbcc
  call throw_and_catch

  ; The callee's result proves the throw/catch path ran: four iterations add the
  ; two even indexes (0 and 2) and the two caught codes (1+1 and 3+1), so the
  ; total is 8. A row that skipped the throw would total 6.
  ld r6, #8
  cmp r2, r6
  bne fail_61
  ld r6, #0x55667788
  cmp r9, r6
  bne fail_62
  ld r6, #0x99aabbcc
  cmp r10, r6
  bne fail_63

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
