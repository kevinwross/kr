; kr232 kernel: install the vectors, enter the user program, and serve its calls.
;
; The table is the one kr232-devices.md ?14 records: 0 exit, 1 write, 2 read,
; 6 memory, 16 fill_rect, 17 flip, 18 copy_rect, 19 draw_line, 20 draw_text,
; 21 upload, 25 blit_copy, 26 blit_fill, 35-39 and 52-57 file calls, and 64
; sleep (milliseconds, host SYS 64). Calls that need more than four arguments
; take a pointer to a word block in user memory -- one command block through
; SYSCALL, as ?11.1 says; blit_copy and blit_fill take their arguments directly
; because they are three and four words, and SYS 6 passes a six-word request
; block with its exact byte length.
;
; Standard input and output are the host text display (kr232-devices.md ?7): write
; stores characters on the terminal page and read asks the emulator for display
; input. The console page is the debug serial stream; a kernel debug writer uses
; it directly and stdio never touches it.
.globl _start
.text
_start:
  ld r8, #0x0100
  ld r9, #syscall_handler
  st [r8+36], r9         ; vector 9, system call
  sub sp, #24
  ld r10, #0
  st [sp], r10           ; no previous trap frame
  st [sp+4], r10         ; initial user R12
  st [sp+8], r2          ; user entry from --user
  st [sp+12], r10        ; flags: K clear
  ld r10, #0x0FFFFFF0
  st [sp+16], r10        ; initial user SP
  st [sp+20], r10        ; padding
  ld r8, #0x140
  st [r8], sp            ; kTrapFrameCell
  iret

syscall_handler:
  ; Current C ABI: R8-R10 are callee-saved (R12 is saved by the hardware trap
  ; frame; FP/SP are untouched by this handler). Save them here so a raw
  ; SYSCALL preserves them as well as the C stubs, which also save them.
  push r8
  push r9
  push r10
  cmp r7, #0
  beq exit_call
  cmp r7, #1
  beq write_call
  cmp r7, #2
  beq read_call
  ; SYS 3 (time) and SYS 5 (display hypercall) are host services in kernel
  ; mode; forward the unchanged arguments for user-mode callers.
  cmp r7, #3
  beq forward_call
  cmp r7, #5
  beq forward_call
  cmp r7, #6
  beq memory_call
  cmp r7, #16
  beq fill_call
  cmp r7, #17
  beq flip_call
  cmp r7, #18
  beq copy_call
  cmp r7, #19
  beq line_call
  cmp r7, #20
  beq text_call
  cmp r7, #21
  beq upload_call
  cmp r7, #22
  beq fb_info_call
  cmp r7, #23
  beq input_next_call
  cmp r7, #24
  beq input_pending_call
  cmp r7, #25
  beq blit_copy_call
  cmp r7, #26
  beq blit_fill_call
  ; File calls: the guest side of the host sandbox (kr232-devices.md ?11). The
  ; kernel forwards the call unchanged: SYS 35/36/37/38/39 open/close/read/write/
  ; seek and SYS 52-57 unlink/rename/stat/truncate/getcwd/chdir, the same numbers
  ; kr32 uses, with the arguments already in R2-R5 and the result in R2.
  cmp r7, #35
  beq forward_call
  cmp r7, #36
  beq forward_call
  cmp r7, #37
  beq forward_call
  cmp r7, #38
  beq forward_call
  cmp r7, #39
  beq forward_call
  cmp r7, #52
  beq forward_call
  cmp r7, #53
  beq forward_call
  cmp r7, #54
  beq forward_call
  cmp r7, #55
  beq forward_call
  cmp r7, #56
  beq forward_call
  cmp r7, #57
  beq forward_call
  ; SYS 64, the family millisecond sleep (ADR 0081): R2 is the duration and the
  ; host sleeps with the CPU released. No pointer crosses the boundary, so the
  ; kernel forwards it unchanged like the file calls.
  cmp r7, #64
  beq forward_call
  jmp bad_call

forward_call:
  sys
  jmp syscall_return

bad_call:
  ; An unimplemented number is -2 and the caller resumes (ISA ?18).
  ld r2, #0
  sub r2, #2
  jmp syscall_return

bad_argument:
  ; A refused argument is -1.
  ld r2, #0
  sub r2, #1
  jmp syscall_return

exit_call:
  ld r7, #0
  sys

write_call:
  ; R2 user pointer, R3 length, R4 stream tag: 2 is standard error; 0/1 name
  ; standard output for legacy callers. Refuse a range that leaves user RAM
  ; before touching it, so a long length is an argument error and not a trap
  ; halfway.
  mov r6, r4
  ld r9, #user_low
  ld r9, [r9]
  cmp r2, r9
  bcc bad_argument
  mov r5, r2
  add r5, r3
  cmp r5, r2             ; a wrapped sum lands below the pointer
  bcc bad_argument
  ld r10, #user_high
  ld r10, [r10]
  cmp r5, r10
  bhi bad_argument
  ; Forward the validated user range to host SYS 1 with the stream tag. The
  ; host writes the same display terminal page and mirrors the stream only in
  ; the normal `vm` runner.
  mov r4, r3             ; length
  mov r3, r2             ; validated user buffer
  ld r2, #1              ; standard output
  ld r5, #2
  cmp r6, r5
  bne write_host
  mov r2, r5             ; standard error
write_host:
  ld r7, #1
  sys
  jmp syscall_return

read_call:
  ; R2 user pointer, R3 length: validate the whole range before the host writes it,
  ; so a bad pointer is an argument error and never a partial read.
  ld r9, #user_low
  ld r9, [r9]
  cmp r2, r9
  bcc bad_argument
  mov r5, r2
  add r5, r3
  cmp r5, r2
  bcc bad_argument
  ld r10, #user_high
  ld r10, [r10]
  cmp r5, r10
  bhi bad_argument
  ; Standard input is the display: the emulator serves the line editor and the key
  ; queue. R2 answers the byte count, 0 at end of input, or -1 while nothing has
  ; been typed yet, which the C library polls until input arrives or input closes.
  mov r4, r3             ; length
  mov r3, r2             ; validated user buffer
  ld r2, #0              ; descriptor 0, the display input
  ld r7, #2
  sys
  jmp syscall_return

memory_call:
  ; SYS 6, the family memory hypercall (krcm/docs/memory-abi.md): R2 points at
  ; the six-word request block and R3 is its byte length. The host performs the
  ; operation, but it acts with kernel privilege, so every user pointer is
  ; validated here first: the block and both ranges must be user RAM, and a fill
  ; unit must be 1, 2 or 4 bytes. A refused call answers -1 and moves nothing.
  ld r8, #24
  cmp r3, r8
  bne bad_argument
  ld r8, #user_low
  ld r8, [r8]
  cmp r2, r8
  bcc bad_argument
  mov r8, r2
  add r8, #24
  cmp r8, r2             ; a wrapped sum lands below the block
  bcc bad_argument
  ld r10, #user_high
  ld r10, [r10]
  cmp r8, r10
  bhi bad_argument
  ; The block is readable user memory; the operation decides which ranges matter.
  ld r8, [r2]            ; operation: 0 copy, 1 move, 2 fill
  ld r9, #3
  cmp r8, r9
  bcs bad_argument
  ld r6, [r2+12]         ; count
  ld r8, [r2+4]          ; destination
  call user_range_valid
  cmp r9, #0
  beq bad_argument
  ld r8, [r2]            ; operation again: copy/move also check the source
  cmp r8, #2
  beq memory_element_size
  ld r8, [r2+8]          ; source
  call user_range_valid
  cmp r9, #0
  beq bad_argument
  jmp memory_forward
memory_element_size:
  ld r8, [r2+20]         ; fill unit: 1, 2 or 4 bytes
  ld r9, #1
  cmp r8, r9
  beq memory_forward
  ld r9, #2
  cmp r8, r9
  beq memory_forward
  ld r9, #4
  cmp r8, r9
  bne bad_argument
memory_forward:
  ; The host validates the request again in its own address model.
  sys
  jmp syscall_return

fill_call:
  ; R2 x, R3 y, R4 w, R5 h, R6 colour.
  ld r8, #gfx
  ld r8, [r8]
  ld r9, #3
  st [r8], r9            ; COMMAND = FILL_RECT
  st [r8+4], r2
  st [r8+8], r3
  st [r8+12], r4
  st [r8+16], r5
  st [r8+20], r6
  jmp submit

flip_call:
  ld r8, #gfx
  ld r8, [r8]
  ld r9, #7
  st [r8], r9            ; COMMAND = FLIP
  jmp submit

copy_call:
  ; R2 points at source offset, x, y, w, h (five words). Validate the whole
  ; block as user RAM before reading any word: a low-bound-only test let a
  ; pointer above user_high, or a block whose end wraps, reach the device or
  ; trap in the kernel.
  mov r8, r2
  ld r6, #20
  call user_range_valid
  cmp r9, #0
  beq bad_argument
  ld r8, #gfx
  ld r8, [r8]
  ld r9, #4
  st [r8], r9            ; COMMAND = COPY_RECT
  ld r5, [r2]
  st [r8+4], r5
  ld r5, [r2+4]
  st [r8+8], r5
  ld r5, [r2+8]
  st [r8+12], r5
  ld r5, [r2+12]
  st [r8+16], r5
  ld r5, [r2+16]
  st [r8+20], r5
  jmp submit

line_call:
  ; R2 points at x0, y0, x1, y1, colour (five words); validate the whole block.
  mov r8, r2
  ld r6, #20
  call user_range_valid
  cmp r9, #0
  beq bad_argument
  ld r8, #gfx
  ld r8, [r8]
  ld r9, #5
  st [r8], r9            ; COMMAND = DRAW_LINE
  ld r5, [r2]
  st [r8+4], r5
  ld r5, [r2+4]
  st [r8+8], r5
  ld r5, [r2+8]
  st [r8+12], r5
  ld r5, [r2+12]
  st [r8+16], r5
  ld r5, [r2+16]
  st [r8+20], r5
  jmp submit

text_call:
  ; R2 points at x, y, pointer, length, fg, bg (six words); validate the whole
  ; block.
  mov r8, r2
  ld r6, #24
  call user_range_valid
  cmp r9, #0
  beq bad_argument
  ld r8, #gfx
  ld r8, [r8]
  ld r9, #6
  st [r8], r9            ; COMMAND = DRAW_TEXT
  ld r5, [r2]
  st [r8+4], r5
  ld r5, [r2+4]
  st [r8+8], r5
  ld r5, [r2+8]
  st [r8+12], r5
  ld r5, [r2+12]
  st [r8+16], r5
  ld r5, [r2+16]
  st [r8+20], r5
  ld r5, [r2+20]
  st [r8+24], r5
  jmp submit

upload_call:
  ; R2 points at source address, surface offset, w, h, source stride (five
  ; words); validate the whole block before reading it.
  mov r8, r2
  ld r6, #20
  call user_range_valid
  cmp r9, #0
  beq bad_argument
  ld r8, #gfx
  ld r8, [r8]
  ld r9, #10
  st [r8], r9            ; COMMAND = UPLOAD
  ld r5, [r2]
  st [r8+4], r5
  ld r5, [r2+4]
  st [r8+8], r5
  ld r5, [r2+8]
  st [r8+12], r5
  ld r5, [r2+12]
  st [r8+16], r5
  ld r5, [r2+16]
  st [r8+20], r5
  jmp submit

fb_info_call:
  ; R2 points at three words that receive width, height and stride. Validate
  ; the block before writing any of them.
  mov r8, r2
  ld r6, #12
  call user_range_valid
  cmp r9, #0
  beq bad_argument
  ld r8, #fb
  ld r8, [r8]
  ld r5, [r8+4]          ; WIDTH: +0 is CONTROL
  st [r2], r5
  ld r5, [r8+8]          ; HEIGHT
  st [r2+4], r5
  ld r5, [r8+12]         ; STRIDE
  st [r2+8], r5
  ld r2, #0
  jmp syscall_return

input_next_call:
  ; One keyboard event, or 0xFFFFFFFF when the queue is empty.
  ld r8, #keyboard
  ld r8, [r8]
  ld r5, [r8]
  mov r2, r5
  jmp syscall_return

input_pending_call:
  ; The queue length is the low byte of the status word's upper half.
  ld r8, #keyboard
  ld r8, [r8]
  ld r5, [r8+4]
  shr r5, #8
  ld r9, #0xFF
  and r5, r9
  mov r2, r5
  jmp syscall_return

blit_copy_call:
  ; R2 destination, R3 source, R4 length. Both ranges are checked against user
  ; RAM before the blitter is programmed, so a refused call moves nothing. The
  ; blitter copies with memmove semantics.
  ld r9, #user_low
  ld r9, [r9]
  cmp r2, r9
  bcc bad_argument
  mov r5, r2
  add r5, r4
  cmp r5, r2             ; a wrapped sum lands below the address
  bcc bad_argument
  ld r10, #user_high
  ld r10, [r10]
  cmp r5, r10
  bhi bad_argument
  ld r9, #user_low
  ld r9, [r9]
  cmp r3, r9
  bcc bad_argument
  mov r5, r3
  add r5, r4
  cmp r5, r3
  bcc bad_argument
  ld r10, #user_high
  ld r10, [r10]
  cmp r5, r10
  bhi bad_argument
  ld r8, #blitter
  ld r8, [r8]
  st [r8+4], r2          ; DST
  st [r8], r3            ; SRC
  st [r8+8], r4          ; LEN
  ld r9, #1
  st [r8+16], r9         ; CONTROL: start, copy, 1-byte units
  ld r2, [r8+20]         ; STATUS
  jmp syscall_return

blit_fill_call:
  ; R2 destination, R3 value, R4 length, R5 unit (1, 2 or 4 bytes). A unit the
  ; device does not define is refused before anything is programmed.
  ld r9, #1
  cmp r5, r9
  beq fill_unit_1
  ld r9, #2
  cmp r5, r9
  beq fill_unit_2
  ld r9, #4
  cmp r5, r9
  beq fill_unit_4
  jmp bad_argument
fill_unit_1:
  ld r6, #3              ; start | fill | 1-byte units
  jmp fill_unit_set
fill_unit_2:
  ld r6, #7              ; start | fill | 2-byte units
  jmp fill_unit_set
fill_unit_4:
  ld r6, #11             ; start | fill | 4-byte units
fill_unit_set:
  ; The whole destination range is checked before the blitter is programmed.
  ld r9, #user_low
  ld r9, [r9]
  cmp r2, r9
  bcc bad_argument
  mov r5, r2
  add r5, r4
  cmp r5, r2
  bcc bad_argument
  ld r10, #user_high
  ld r10, [r10]
  cmp r5, r10
  bhi bad_argument
  ld r8, #blitter
  ld r8, [r8]
  st [r8+4], r2          ; DST
  st [r8+8], r4          ; LEN
  st [r8+12], r3         ; VALUE
  st [r8+16], r6         ; CONTROL
  ld r2, [r8+20]         ; STATUS
  jmp syscall_return

submit:
  ; Ring the doorbell and answer the device's own verdict.
  ld r9, #1
  st [r8+36], r9
  ld r2, [r8+40]         ; STATUS
  jmp syscall_return

syscall_return:
  pop r10
  pop r9
  pop r8
  iret

user_range_valid:
  ; R8 = base address, R6 = byte count; answers R9 = 1 when the whole range is
  ; user RAM and 0 when it is not. A zero count touches nothing, so it is always
  ; in range and the base may be an arbitrary address. Clobbers R5, R9 and R10;
  ; the caller's base and count survive.
  ld r9, #0
  cmp r6, #0
  beq user_range_ok
  mov r5, r8
  add r5, r6
  cmp r5, r8             ; a wrapped sum lands below the base
  bcc user_range_done
  ld r10, #user_low
  ld r10, [r10]
  cmp r8, r10
  bcc user_range_done
  ld r10, #user_high
  ld r10, [r10]
  cmp r5, r10
  bhi user_range_done
user_range_ok:
  ld r9, #1
user_range_done:
  ret

.data
user_low:
  .word 0x08000000
user_high:
  .word 0x10000000       ; one past the last user byte (ADR 0083: 0x0FFFFFFF)
terminal:
  .word 0xFFF08000       ; the display: DATA is standard output
gfx:
  .word 0xFFF09000
blitter:
  .word 0xFFF0B000
fb:
  .word 0xFFF04000
keyboard:
  .word 0xFFF06000
