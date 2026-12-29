; KR32 bootstrap runtime: process entry and the minimum console services.
; SYSCALL #32 exits with R0; SYSCALL #33 writes R0 as a character.
        .text
        .global _start
        .extern main
        .extern __stack_limit
        .extern __init_array_start
        .extern __init_array_end
        .extern __fini_array_start
        .extern __fini_array_end
        .weak __krc_run_atexit
_start:
        ; Tile saves use the transform stack, which grows down from the stack
        ; limit into the 64 KiB between the program stack and the heap. TSP is
        ; zero at reset, and MPUSH faults below 64, so it must be set before any
        ; matrix code runs.
        LEA R1, [__stack_limit]
        WRSP R1
        LEA R2, [__init_array_start]
        LEA R3, [__init_array_end]
__krc_init_loop:
        CMP R2, R3
        JGE __krc_init_done
        LOAD R5, [R2]
        CALL R5
        ADD R2, R2, #4
        JMP __krc_init_loop
__krc_init_done:
        CALL main
        PUSH R0
        LEA R2, [__fini_array_end]
        LEA R3, [__fini_array_start]
__krc_fini_loop:
        CMP R2, R3
        JLE __krc_fini_done
        SUB R2, R2, #4
        LOAD R5, [R2]
        CALL R5
        JMP __krc_fini_loop
__krc_fini_done:
        CALL __krc_run_atexit
        POP R0
        HALT

; Fallback for images that link crt0 without the C runtime. libc.c supplies a
; strong putchar that routes through stdout; the linker prefers it when present.
        .weak putchar
putchar:
        PUSH R0
        SYSCALL #33
        POP R0
        RET

        .global exit
exit:
        PUSH R0
        CALL __krc_run_atexit
        POP R0
        SYSCALL #32
        HALT

; _Exit/abort path: stop without running the atexit handlers.
        .global __krc_exit_now
__krc_exit_now:
        SYSCALL #32
        HALT

; Weak default for programs linked without the C runtime.
__krc_run_atexit:
        RET
