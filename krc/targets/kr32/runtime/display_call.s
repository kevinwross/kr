; The common display hypercall trampoline for kr32: the family's one reserved
; software-interrupt vector, SYS 60 (docs/display-abi.md, vm/kr32/docs/display-abi.md).
; The kr32 C ABI already passes the three arguments in R0/R1/R2 and takes the
; result from R0, so the trampoline only has to name the vector:
;   R0 = command -> status or result, R1 = argument block, R2 = block byte length.
        .global __krc_display
        .text
__krc_display:
        SYSCALL #60
        RET
