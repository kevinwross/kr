; kr232 exception runtime: throw, resume and the FP-chain walk (ADR 0065).
;
; A `.cpp_except` descriptor is 32-bit little-endian and 4-byte aligned:
;   u32 magic 0x48453233, func_start, func_end, region_count,
;   then region_count * { start_pc, end_pc, landing_pad }.
; Every address is absolute, patched by the linker, and a region's end_pc is
; inclusive: the lookup matches start_pc <= pc <= end_pc. There is no
; frame_size word, because the frame chain is fixed -- [FP] holds the saved FP
; and [FP + 4] the return address -- so stepping a frame needs no metadata.
;
; The walk keeps its state in R8 (a frame) and R9 (a pc in that frame); both are
; the unwinder's own registers, not ABI inputs or outputs. On a hit it sets FP
; to the frame that owns the landing pad and enters the pad with the thrown
; object in R2 and its typeinfo in R3; the pad's prologue restores SP from FP.
; Reaching a zero FP means no frame handles the exception: exit status 134.
;
; `__krc_current_exception` and `_Unwind_Resume` are weak in fileio_full.s so a
; program that never throws links the stub, and strong here so a program that
; links eh.s gets the unwinder.
        .text

; void __cxa_throw(void *object, void *typeinfo, void *destructor)
; Naked: R2 is the thrown object (header + 16), R3 its typeinfo, R4 the
; destructor. R13 is the throwing function's frame and [SP] the return address
; the call leaves, which is the protected region's inclusive end_pc.
        .globl __cxa_throw
__cxa_throw:
        ld r6, #__krc_current_exception
        ld r5, [r6]                    ; header: previous exception
        ld r7, #-16
        add r7, r2                     ; header = object - 16
        st [r7], r3                    ; header: typeinfo
        st [r7+4], r4                ; header: destructor
        st [r7+8], r5                ; header: previous exception
        st [r6], r7                    ; publish the header
        ld r9, [sp]                    ; return address in the throwing function
        mov r8, r13                    ; and the frame that owns it
        jmp __krc_eh_walk

; void _Unwind_Resume(void *exception)
; Continue from the resume call site. The resume call is not itself a protected
; region, so the lookup steps to the caller; a pad that resumes toward a catch
; in the same frame finds that catch's region directly.
        .globl _Unwind_Resume
_Unwind_Resume:
        ld r9, [sp]                    ; return address in the resuming function
        mov r8, r13                    ; and its frame
        jmp __krc_eh_walk

; Walk state: R8 = frame, R9 = pc in that frame. The lookup may clobber
; R2-R7 and R10, so the state lives in R8/R9 and survives the call.
__krc_eh_walk:
        mov r2, r9
        call __krc_eh_lookup
        cmp r2, #0
        bne __krc_eh_found
        ld r9, [r8+4]                ; return address in the caller
        ld r8, [r8]                    ; saved caller FP
        cmp r8, #0
        beq __krc_eh_terminate
        jmp __krc_eh_walk

__krc_eh_found:
        mov r10, r2                    ; landing pad
        mov r13, r8                    ; FP = the frame that owns the pad
        ld r2, #__krc_current_exception
        ld r2, [r2]                    ; exception header
        ld r3, [r2]                    ; header: typeinfo
        add r2, #16                    ; the thrown object
        jmp r10

__krc_eh_terminate:
        ld r2, #134                    ; uncaught exception
        ld r7, #0
        syscall
        halt

; void *__krc_eh_lookup(u32 pc)
; Returns the landing pad whose region covers pc, or 0. Every descriptor is
; checked for the KR232 magic first, so a KR32 or KR216 record shape linked
; into a kr232 image fails the lookup instead of being walked as if its fields
; were this one's.
; Clobbers R2-R7; the walk keeps its state in R8/R9.
        .globl __krc_eh_lookup
__krc_eh_lookup:
        ld r3, #__krc_eh_start
        ld r4, #__krc_eh_end
__krc_eh_block_loop:
        cmp r3, r4
        bcs __krc_eh_no_block          ; r3 >= r4: the table is exhausted
        ld r6, [r3]                    ; magic
        cmp r6, #0x48453233
        bne __krc_eh_no_block          ; not a kr232 descriptor: stop
        ld r5, [r3+4]                ; func_start
        cmp r2, r5
        bcc __krc_eh_block_next        ; pc < func_start
        ld r5, [r3+8]                ; func_end
        cmp r2, r5
        bcs __krc_eh_block_next        ; pc >= func_end
        ld r5, [r3+12]               ; region_count
        add r3, #16
__krc_eh_region_loop:
        cmp r5, #0
        beq __krc_eh_no_region
        ld r6, [r3]                    ; start_pc
        cmp r2, r6
        bcc __krc_eh_region_next
        ld r6, [r3+4]                ; end_pc, inclusive
        cmp r2, r6
        bhi __krc_eh_region_next
        ld r2, [r3+8]                ; landing pad
        ret
__krc_eh_region_next:
        add r3, #12
        sub r5, #1
        jmp __krc_eh_region_loop
__krc_eh_no_region:
        ld r2, #0
        ret
__krc_eh_block_next:
        ld r5, [r3+12]               ; skip 16 + 12 * region_count
        mov r6, r5
        shl r6, #2                     ; 4 * region_count
        mov r7, r5
        shl r7, #3                     ; 8 * region_count
        add r6, r7                     ; 12 * region_count
        add r3, r6
        add r3, #16
        jmp __krc_eh_block_loop
__krc_eh_no_block:
        ld r2, #0
        ret

        .data
.globl __krc_current_exception
__krc_current_exception:
        .word 0
