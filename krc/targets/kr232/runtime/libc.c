/* The kernel-mode kr232 C runtime's output path and its bulk memory path.
   Standard output is the host text display (kr232-devices.md §7); device
   registers are kernel-only, so this writes the terminal page's cell port at
   0xFFF08000 directly and the page maps the byte onto the shared display. The
   console page (0xFFF02000) is the debug serial stream and stdio does not use
   it. A user program cannot reach the page and uses the SYS write path in
   libc_user.c, which the kernel serves from the same display.

   A kernel-mode image runs without the kr232 kernel, so it cannot SYSCALL; the
   blitter page is kernel-only and always present, so this runtime programs it
   directly. The user-mode runtime reaches the same engine through SYSCALL 25/26
   (kr232-devices.md §10). At or below the threshold the byte loop is cheaper than
   the descriptor in either mode. */
#define TERMINAL_CELL_OUT (*(volatile unsigned int*)0xFFF08000u)

#define BLIT_SRC (*(volatile unsigned int*)0xFFF0B000u)
#define BLIT_DST (*(volatile unsigned int*)0xFFF0B004u)
#define BLIT_LEN (*(volatile unsigned int*)0xFFF0B008u)
#define BLIT_VALUE (*(volatile unsigned int*)0xFFF0B00Cu)
#define BLIT_CONTROL (*(volatile unsigned int*)0xFFF0B010u)

/* kr232-devices.md §10: moves of this many bytes or fewer stay a byte loop. */
#define KR232_BLIT_THRESHOLD 32u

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

/* One command completes before the CONTROL store does, so no status poll. */
static void blit_copy(unsigned destination, unsigned source, unsigned count) {
    BLIT_SRC = source;
    BLIT_DST = destination;
    BLIT_LEN = count;
    BLIT_CONTROL = 1u;  /* start, copy, 1-byte units: memmove semantics */
}

static void blit_fill(unsigned destination, unsigned char value, unsigned count) {
    BLIT_DST = destination;
    BLIT_LEN = count;
    BLIT_VALUE = value;
    BLIT_CONTROL = 3u;  /* start, fill, 1-byte units */
}

void* memcpy(void* destination, const void* source, unsigned count) {
    if (count > KR232_BLIT_THRESHOLD) {
        blit_copy((unsigned)destination, (unsigned)source, count);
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
        blit_copy((unsigned)destination, (unsigned)source, count);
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
        blit_fill((unsigned)destination, (unsigned char)value, count);
        return destination;
    }
    unsigned char* to = (unsigned char*)destination;
    for (unsigned i = 0; i < count; ++i) {
        to[i] = (unsigned char)value;
    }
    return destination;
}
