; User-mode display binding: the same three-argument display hypercall, issued
; as SYSCALL 5 so the minimal kernel can forward it to the host. The C side is
; the shared display.c wrapper.
.globl __krc_display
.text
__krc_display:
  ld r7, #5
  syscall
  ret
