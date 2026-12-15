; KR32 host-service syscall stubs. The C runtime wraps these to map negative
; host results to -1 and errno. Arguments follow the C ABI in R0..R3.
        .text

        .global krc_sys_getchar
krc_sys_getchar:
        SYSCALL #34
        RET

        .global krc_sys_open
krc_sys_open:
        SYSCALL #35
        RET

        .global krc_sys_close
krc_sys_close:
        SYSCALL #36
        RET

        .global krc_sys_read
krc_sys_read:
        SYSCALL #37
        RET

        .global krc_sys_write
krc_sys_write:
        SYSCALL #38
        RET

        .global krc_sys_seek
krc_sys_seek:
        SYSCALL #39
        RET

        .global krc_sys_time
krc_sys_time:
        SYSCALL #40
        RET

; SYS 64, the family millisecond sleep (krc/docs/decisions/0081-millisecond-sleep-host-service.md):
; R0 is the duration in milliseconds and the host answers 0 in R0 after releasing
; the CPU for that long. A zero duration returns immediately.
        .global krc_sys_sleep
krc_sys_sleep:
        SYSCALL #64
        RET

        .global krc_sys_argc
krc_sys_argc:
        SYSCALL #42
        RET

        .global krc_sys_arg
krc_sys_arg:
        SYSCALL #43
        RET

        .global krc_sys_unlink
krc_sys_unlink:
        SYSCALL #52
        RET

        .global krc_sys_rename
krc_sys_rename:
        SYSCALL #53
        RET

        .global krc_sys_stat
krc_sys_stat:
        SYSCALL #54
        RET

        .global krc_sys_truncate
krc_sys_truncate:
        SYSCALL #55
        RET

        .global krc_sys_getcwd
krc_sys_getcwd:
        SYSCALL #56
        RET

        .global krc_sys_chdir
krc_sys_chdir:
        SYSCALL #57
        RET

        .global krc_sys_dup
krc_sys_dup:
        SYSCALL #58
        RET

        .global krc_sys_dup2
krc_sys_dup2:
        SYSCALL #59
        RET

; The family memory hypercall (SYS 61 on kr32, krcm/docs/memory-abi.md): R0 is the
; address of a six-word request block and R1 its exact byte length. The host
; validates the block, its operation and element size, and both guest ranges
; before it moves a byte; copy has memmove semantics and fill repeats the low
; element_size bytes of the pattern. The result is the byte count, or a
; negative status. This is the only entry the shared libc memory shape
; (../common/runtime/memory.inc) uses.
        .global __krc_memory_request
__krc_memory_request:
        SYSCALL #61
        RET

; Bulk guest memory (host vectors 77/78). These are the raw services, kept for
; callers that need the error result; the C memory functions use SYS 61.
; See <kr32/sys.h> for the contract: the host validates the entire range
; through the emulated MMU before moving any byte, copy has memmove semantics,
; and fill repeats the low element_size bytes of the pattern. Success returns
; the byte count; a rejected range returns -EFAULT and a bad element size
; returns -EINVAL.
        .global sys_mem_copy
sys_mem_copy:
        SYSCALL #77
        RET

        .global sys_mem_fill
sys_mem_fill:
        SYSCALL #78
        RET

; The host's native open-file dialog. Narrower than the C ABI: the host takes
; a kind in R0, a buffer in R1, its size in R2, and the result returns in R0.
        .global sys_open_dialog
sys_open_dialog:
        MOV R3, R1
        MOV R2, R0
        MOV R1, #1
        MOV R0, #0
        SYSCALL #51
        RET
