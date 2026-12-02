; asm_boom: the frame-less half of trap_frameless.c.
;
; It deliberately zeroes R13 first, so the caller's frame pointer is gone by the
; time the null read faults. The return address that `call` pushed at SP is still
; there, which is what the emulator's stack scan reports as a candidate.
.text
.global asm_boom
asm_boom:
    ld r13, #0
    ld r2, [r0]
    ret
