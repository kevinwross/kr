; The frame-less half of trap_frameless: no prologue, no saved R7, so the frame
; chain stops at the faulting frame. The return address that CALL left on the
; stack points back into the compiled main, whose symbol range labels it.
        .text
        .global helper
helper:
        LOAD R2, [R0]
        RET
