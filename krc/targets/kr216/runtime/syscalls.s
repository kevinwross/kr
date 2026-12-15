; kr216 host-service trampolines. The call number is in R7, arguments in R2-R5.
.text
.global __krc_write
__krc_write:
    push fp
    mov fp, sp
    ld r7, #1
    sys
    pop fp
    ret

.global __krc_exit
__krc_exit:
    push fp
    mov fp, sp
    ld r7, #0
    sys
    pop fp
    ret

; SYS 5, the text display (kr216-display.md). R2 = command, R3 = argument block,
; R4 = block length; the result or status comes back in R2.
.global __krc_display
__krc_display:
    push fp
    mov fp, sp
    ld r7, #5
    sys
    pop fp
    ret

; SYS 6, the family memory hypercall (krcm/docs/memory-abi.md): R2 = request block,
; R3 = block byte length, R2 = byte count or a negative status on return. The block
; is six 16-bit words on kr216; the target side only marshals the call, the host
; validates it and performs the copy, move or fill.
.global __krc_memory_request
__krc_memory_request:
    push fp
    mov fp, sp
    ld r7, #6
    sys
    pop fp
    ret

; File host services (gaps.md G-021): kr32's host-service numbers so a guest
; runtime source reads the same. R2..R5 are the C argument registers and R2 the
; return register, so the trampolines need no shuffling.
        .global __krc_file_open
__krc_file_open:
        push fp
        mov fp, sp
        ld r7, #35
        sys
        pop fp
        ret

        .global __krc_file_close
__krc_file_close:
        push fp
        mov fp, sp
        ld r7, #36
        sys
        pop fp
        ret

        .global __krc_file_read
__krc_file_read:
        push fp
        mov fp, sp
        ld r7, #37
        sys
        pop fp
        ret

        .global __krc_file_write
__krc_file_write:
        push fp
        mov fp, sp
        ld r7, #38
        sys
        pop fp
        ret

        .global __krc_file_seek
__krc_file_seek:
        push fp
        mov fp, sp
        ld r7, #39
        sys
        pop fp
        ret

; SYS 64, the family millisecond sleep (krc/docs/decisions/0081-millisecond-sleep-host-service.md):
; R2:R3 carries the 32-bit long argument (low word R2) and the emulator answers 0
; in R2:R3 after releasing the host CPU for that many milliseconds. The trampoline
; only selects the call: the C ABI already put the long pair where the machine reads it.
        .global __krc_sleep
__krc_sleep:
        push fp
        mov fp, sp
        ld r7, #64
        sys
        pop fp
        ret