; kr232 C runtime entry. The ABI passes a function's first four arguments in
; R2-R5 and its result in R2, so the status `main` returns is already in R2 when
; it comes back. `sys` with R7 = 0 exits with that status. No stack setup is
; needed: reset SP is 0x08000000.
.globl _start
.text
_start:
  call main
  ld r7, #0
  sys

; unsigned krc_cycles(void) -- R2 carries a C function's result.
.globl krc_cycles
krc_cycles:
  rdcycle
  ret

; SYS 6, the family memory hypercall (krcm/docs/memory-abi.md), for a kernel-mode
; image whose libc.c includes the shared memory.inc. This is the fallback
; definition: fileio_full.s carries the full runtime's copy, and the linker
; prefers the strong one, so a link that has both uses one entry point. R2 = the
; request block, R3 = its byte length, R2 = byte count or a negative status.
.weak __krc_memory_request
__krc_memory_request:
  ld r7, #6
  sys
  ret

; SYS 64, the family millisecond sleep (ADR 0081), for a kernel-mode image that
; links libc.c without the full runtime. This is the fallback definition:
; fileio_full.s carries the full runtime's strong krc_sys_sleep, and the linker
; prefers the strong one, so a link that has both uses one entry point. R2 = the
; duration in milliseconds, R2 = 0 on return.
.weak krc_sys_sleep
krc_sys_sleep:
  ld r7, #64
  sys
  ret