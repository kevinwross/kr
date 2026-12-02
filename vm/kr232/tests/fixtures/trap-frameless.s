; trap-frameless.bin: a flat kernel image whose faulting function has no frame.
; `f` is hand-written without ENTER, so FP stays 0 and the frame chain cannot
; name the caller. The report's stack scan must still find the return address
; that `call r8` left at the top of the stack.
;
; Loaded flat at 0x104, like trap-null.bin: the loader places the file there and
; starts at the base.
.globl _start
.text
_start:
  ld r8, #f
  call r8
  ld r2, #0
  sys
f:
  ld r6, [r0]
  ret
