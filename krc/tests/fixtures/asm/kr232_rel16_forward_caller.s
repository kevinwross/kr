; A direct call whose target is in another object. The assembler cannot widen a
; cross-object call, so the rel16 relocation is left to the linker; the callee
; places `far` more than 32 KiB ahead of this site (see
; kr232_rel16_forward_callee.s).
.globl _start
.text
_start:
    call far
