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

/* SYS 64, the family millisecond sleep (ADR 0081). A kernel-mode image has no
   kernel to SYSCALL, so the call is `sys` directly. fileio_full.s carries the
   strong krc_sys_sleep; crt0.s carries a weak fallback so a minimal-runtime
   link resolves the same entry point, and the linker prefers the strong one. */
extern int krc_sys_sleep(unsigned long milliseconds);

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

/* krc extension (ADR 0081): milliseconds, not the POSIX seconds of <unistd.h>'s
   sleep; the host releases the CPU for the duration and answers 0 in R2. */
void sleep(unsigned long milliseconds) {
    (void)krc_sys_sleep(milliseconds);
}
