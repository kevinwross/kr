/* The user-mode half of the kr232 C runtime. A user program cannot reach a device
   register, so it asks the kernel through SYSCALL: number 1 writes a buffer to
   standard output, number 0 exits with a status (kr232-isa.md §13), and numbers
   25/26 move a bulk range on the host blitter (kr232-devices.md §10). Standard
   input and output are the host text display: the kernel writes the validated bytes
   to the terminal page and reads display input for the user. The console page is the
   debug serial stream and stdio does not use it.

   The bulk calls take their arguments directly: 25 is destination, source, length
   and 26 is destination, value, length, unit. Both validate the whole range in the
   kernel before the blitter starts, so a bad pointer is a refused call and never a
   partial move. Below the threshold the byte loop is cheaper than a trap. */
extern int __kr232_syscall(int number, int argument0, int argument1, int argument2);
extern int __kr232_syscall6(int number, ...);

#define KR232_CALL_EXIT 0
#define KR232_CALL_WRITE 1
#define KR232_CALL_BLIT_COPY 25
#define KR232_CALL_BLIT_FILL 26

/* kr232-devices.md §10: moves of this many bytes or fewer stay a byte loop. */
#define KR232_BLIT_THRESHOLD 32u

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

void* memcpy(void* destination, const void* source, unsigned count) {
    if (count > KR232_BLIT_THRESHOLD) {
        (void)__kr232_syscall6(KR232_CALL_BLIT_COPY, (int)destination, (int)source,
                               (int)count, 0, 0);
        return destination;
    }
    unsigned char* to = (unsigned char*)destination;
    const unsigned char* from = (const unsigned char*)source;
    for (unsigned i = 0; i < count; ++i) {
        to[i] = from[i];
    }
    return destination;
}

void* memmove(void* destination, const void* source, unsigned count) {
    if (count > KR232_BLIT_THRESHOLD) {
        /* The blitter copies with memmove semantics, so the overlapping case is
           the same call. */
        (void)__kr232_syscall6(KR232_CALL_BLIT_COPY, (int)destination, (int)source,
                               (int)count, 0, 0);
        return destination;
    }
    unsigned char* to = (unsigned char*)destination;
    const unsigned char* from = (const unsigned char*)source;
    if (to < from) {
        for (unsigned i = 0; i < count; ++i) {
            to[i] = from[i];
        }
    } else if (to > from) {
        for (unsigned i = count; i > 0; --i) {
            to[i - 1] = from[i - 1];
        }
    }
    return destination;
}

void* memset(void* destination, int value, unsigned count) {
    if (count > KR232_BLIT_THRESHOLD) {
        (void)__kr232_syscall6(KR232_CALL_BLIT_FILL, (int)destination, value,
                               (int)count, 1, 0);
        return destination;
    }
    unsigned char* to = (unsigned char*)destination;
    for (unsigned i = 0; i < count; ++i) {
        to[i] = (unsigned char)value;
    }
    return destination;
}
