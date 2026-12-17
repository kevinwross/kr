/* The user-mode half of the kr232 C runtime. A user program cannot reach a device
   register, so it asks the kernel through SYSCALL: number 1 writes a buffer to
   standard output and number 0 exits with a status (kr232-isa.md §13). Bulk
   memory is SYS 6 (krcm/docs/memory-abi.md): the family libc shape in
   ../../common/runtime/memory.inc builds one request block and the trampoline in
   syscall.s makes the call. Standard input and output are the host text display:
   the kernel writes the validated bytes to the terminal page and reads display
   input for the user. The console page is the debug serial stream and stdio does
   not use it.

   The graphics blitter stays reachable through SYSCALL 25/26 for programs that
   draw; the memory functions no longer touch it. */
extern int __kr232_syscall(int number, int argument0, int argument1, int argument2);
/* SYS 64, the family millisecond sleep (ADR 0081): the user-mode trampoline in
   syscall.s traps to the kernel, which forwards the call to the host. */
extern int __krc_sleep(unsigned long milliseconds);

#define KR232_CALL_EXIT 0
#define KR232_CALL_WRITE 1

#include "../../common/runtime/memory.inc"

/* The family heap in user mode. The linker places a user image at 0x08000000
   and its heap between the end of the image and the 64 KiB user stack
   reservation below the top of user RAM (0x10000000); `__heap_start` and
   `__heap_end` carry those bounds, so the allocator never reaches kernel RAM or
   the user stack. `calloc` clears through the SYS 6 memory hypercall above 32
   bytes, exactly as the kernel-mode runtimes do. */
#define KRC_HEAP_ALIGNMENT 8u
#define KRC_HEAP_SIZE_TYPE unsigned int
#define KRC_HEAP_START_SYMBOL __heap_start
#define KRC_HEAP_END_SYMBOL __heap_end
#include "../../common/runtime/heap.inc"

int putchar_(int ch) {
    char byte = (char)ch;
    (void)__kr232_syscall(KR232_CALL_WRITE, (int)&byte, 1, 0);
    return ch;
}

int puts_(const char* text) {
    while (*text != 0) {
        putchar_(*text);
        ++text;
    }
    return 0;
}

void kr232_exit(int status) {
    (void)__kr232_syscall(KR232_CALL_EXIT, status, 0, 0);
}

/* krc extension (ADR 0081): milliseconds, not the POSIX seconds of <unistd.h>'s
   sleep. The kernel forwards SYS 64 to the host, which releases the CPU for the
   duration and answers 0 in R2. */
void sleep(unsigned long milliseconds) {
    (void)__krc_sleep(milliseconds);
}
