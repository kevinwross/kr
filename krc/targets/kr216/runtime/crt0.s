; kr216 startup: run .init_array, call main, run .fini_array and exit.
.text
.global _start
.extern main
.extern __krc_run_atexit
.extern __init_array_start
.extern __init_array_end
.extern __fini_array_start
.extern __fini_array_end
_start:
    ld r8, #__init_array_start
    ld r9, #__init_array_end
init_loop:
    cmp r8, r9
    bcs init_done
    ld r7, [r8]
    call r7
    add r8, #2
    bra init_loop
init_done:
    ld r2, #0
    ld r3, #0
    call main
    push r2
    ld r8, #__fini_array_end
    ld r9, #__fini_array_start
fini_loop:
    cmp r9, r8
    bcs fini_done
    sub r8, #2
    ld r7, [r8]
    call r7
    bra fini_loop
fini_done:
    ; A return from main is exit(status): run the atexit handlers while the
    ; status is still on the stack, then exit with it.
    call __krc_run_atexit
    pop r2
    ld r7, #0
    sys

; unsigned krc_cycles(void) -- R2 carries a C function's result.
.global krc_cycles
krc_cycles:
    rdcycle
    ret
