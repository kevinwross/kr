; user-readcount.s: read the queued display input and exit with the number of bytes
; that arrived. The echo program proves the bytes reached user memory by writing
; them back; this one proves it without writing anything to the display, so a run
; that compares two input spellings can compare stdout exactly. `--inputfile` also
; turns on the console echo of display output, which the canonical
; `--display-inputfile` does not; a program that writes nothing keeps both runs'
; stdout identical while the exit status still names the byte count.
;
; The kernel's read returns the byte count in R2 and the exit syscall takes R2 as
; the status, exactly as user-echo's read does.
.globl _start
.text
_start:
  ld r7, #2
  ld r2, #buffer
  ld r3, #8
  syscall
  ld r7, #0
  syscall
.data
buffer:
  .word 0
  .word 0
