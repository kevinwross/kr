; trap-null.bin: a flat kernel image that dereferences the null page, so the CLI
; trap report has a deterministic address error to describe. The first
; instruction reads a word from address 0 (R0 is the zero register); the read is
; the fault, so the two instructions after it never run.
;
; The image is flat and based at 0x104, like kernel-draw.bin: the loader places
; the file there and starts at the base, so the trap's PC is 0x104.
.globl _start
.text
_start:
  ld r6, [r0]
  ld r2, #0
  sys
