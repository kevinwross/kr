; `far` sits 32768 bytes past the start of this object's `.text`. Its 32768-byte
; alignment places the whole section another 32768 bytes into the merged `.text`,
; so the plain rel16 call from the caller is 0xFFFD from the next instruction:
; inside the 32768..65535 band the old unsigned width check accepted and
; truncated into a negative displacement.
.globl far
.text
.byte 0
.align 32768
far:
