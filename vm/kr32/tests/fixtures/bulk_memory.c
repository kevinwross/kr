/*
 * Moves a frame-sized buffer through the host bulk-memory syscalls.
 *
 * This is the G-218 guest scenario: the copy and the fill are one host memmove
 * and one host memset, with the emulated MMU validating the whole range before
 * anything moves. The sparse checks keep the guest instruction count low, so
 * the test row can cap --max-steps far below what a guest byte loop needs.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kr32/sys.h>

#define FRAME_WIDTH 800
#define FRAME_HEIGHT 600
#define FRAME_BYTES (FRAME_WIDTH * FRAME_HEIGHT * 4)

static int frame_is_constant(const unsigned char *frame, unsigned char value) {
    unsigned int offset = 0;
    while (offset < FRAME_BYTES) {
        if (frame[offset] != value) {
            return 0;
        }
        offset += 4096U;
    }
    return frame[FRAME_BYTES - 1U] == value;
}

static int samples_are_constant(const unsigned char *memory,
                                unsigned int count, unsigned char value) {
    unsigned int index = 0;
    while (index < count) {
        if (memory[index] != value) {
            return 0;
        }
        index += 61U;
    }
    return 1;
}

int main(void) {
    unsigned char *source = (unsigned char *)malloc(FRAME_BYTES);
    unsigned char *destination = (unsigned char *)malloc(FRAME_BYTES);
    if (source == 0 || destination == 0) {
        puts("bulk: no memory");
        return 1;
    }

    /* memcpy and memset are the family memory shape (SYS 61): one host
       hypercall at every size, so these cost the guest almost nothing. The
       direct sys_mem_* calls below exercise the deprecated raw 77/78 services. */
    memset(source, 0xA5, FRAME_BYTES);
    memcpy(destination, source, FRAME_BYTES);
    if (!frame_is_constant(destination, 0xA5)) {
        puts("bulk: FAILED frame copy");
        return 1;
    }
    puts("bulk: frame moved 1920000");

    /* memmove through the same host call keeps overlap semantics. */
    {
        unsigned char overlap[128];
        int index = 0;
        while (index < 128) {
            overlap[index] = (unsigned char)index;
            ++index;
        }
        memmove(overlap + 16, overlap, 64);
        index = 0;
        while (index < 64) {
            if (overlap[16 + index] != (unsigned char)index) {
                puts("bulk: FAILED overlap");
                return 1;
            }
            ++index;
        }
    }
    puts("bulk: memmove ok");

    /* The deprecated raw fill service still repeats a 4-byte pattern. */
    memset(source, 0, 64);
    if (sys_mem_fill(source, 0x11223344U, 64, 4) != 64) {
        puts("bulk: FAILED word fill");
        return 1;
    }
    if (source[0] != 0x44 || source[1] != 0x33 || source[3] != 0x11) {
        puts("bulk: FAILED word fill content");
        return 1;
    }

    /* Rejected ranges return -EFAULT and change nothing. Address 0x1000 is in
       the guard region below RAM, so the host rejects it before moving. */
    memset(source, 0x3C, 256);
    if (sys_mem_copy((void *)0x00001000U, source, 256) != -14) {
        puts("bulk: FAILED bad-destination error");
        return 1;
    }
    if (sys_mem_copy(destination, (const void *)0x00001000U, 256) != -14) {
        puts("bulk: FAILED bad-source error");
        return 1;
    }
    if (sys_mem_fill((void *)0x00001000U, 0x5AU, 256, 1) != -14) {
        puts("bulk: FAILED bad-fill error");
        return 1;
    }
    if (!samples_are_constant(source, 256, 0x3C)) {
        puts("bulk: FAILED source changed on rejection");
        return 1;
    }
    if (!samples_are_constant(destination, 256, 0xA5)) {
        puts("bulk: FAILED destination changed on rejection");
        return 1;
    }
    puts("bulk: rejected unchanged");

    free(source);
    free(destination);
    puts("bulk: ok");
    return 0;
}
