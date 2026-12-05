/* The kernel-mode kr232 C runtime's output path and its standard memory
   functions.
   Standard output is the host text display (kr232-devices.md §7); device
   registers are kernel-only, so this writes the terminal page's cell port at
   0xFFF08000 directly and the page maps the byte onto the shared display. The
   console page (0xFFF02000) is the debug serial stream and stdio does not use
   it. A user program cannot reach the page and uses the SYS write path in
   libc_user.c, which the kernel serves from the same display.

   A kernel-mode image runs without the kr232 kernel, so it cannot SYSCALL; its
   SYS 6 hypercall is issued directly. The trampoline comes from crt0.s, or from
   fileio_full.s when the full runtime is linked. The blitter page is a graphics
   device and no longer backs the memory functions. */
#define TERMINAL_CELL_OUT (*(volatile unsigned int*)0xFFF08000u)

#include "../../common/runtime/memory.inc"

int putchar_(int ch) {
    TERMINAL_CELL_OUT = (unsigned int)ch;
    return ch;
}

int puts_(const char* text) {
    while (*text != 0) {
        putchar_(*text);
        ++text;
    }
    return 0;
}
