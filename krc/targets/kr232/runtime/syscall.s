; The user-mode side of the kernel interface. The C ABI passes the first four
; arguments in R2-R5, so this stub moves them into the registers the kernel
; reads and leaves the result in R2. R8-R10 are callee-saved; the current
; kernel saves them too, but the stub keeps its own save/restore so the C ABI
; boundary does not depend on the kernel's internals.
.globl __kr232_syscall
.text
__kr232_syscall:
  push r8
  push r9
  push r10
  mov r7, r2             ; call number
  mov r2, r3             ; argument 0
  mov r3, r4             ; argument 1
  mov r4, r5             ; argument 2
  syscall
  pop r10
  pop r9
  pop r8
  ret

; SYS 6, the family memory hypercall (krcm/docs/memory-abi.md): R2 = request
; block, R3 = block byte length, R2 = byte count or a negative status on return.
; The C library's memcpy/memmove/memset build the block; the kernel validates the
; block and both guest ranges against user RAM before it forwards the call, and
; the host validates it again before it changes anything. The kernel preserves
; R8-R10, and the stub also saves them as the C boundary; R12 is saved by the
; trap frame.
.globl __krc_memory_request
__krc_memory_request:
  push r8
  push r9
  push r10
  ld r7, #6              ; the memory hypercall
  syscall
  pop r10
  pop r9
  pop r8
  ret

; SYS 64, the family millisecond sleep (krc/docs/decisions/0081-millisecond-sleep-host-service.md):
; R2 is the duration in milliseconds and the kernel forwards the call to the host,
; which answers 0 in R2 after releasing the CPU. The kernel preserves R8-R10; the
; stub also saves them as the C boundary, as __kr232_syscall and
; __krc_memory_request do.
.globl __krc_sleep
__krc_sleep:
  push r8
  push r9
  push r10
  ld r7, #64
  syscall
  pop r10
  pop r9
  pop r8
  ret