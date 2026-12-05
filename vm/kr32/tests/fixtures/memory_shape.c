/*
 * The family memory hypercall (SYS 61, krcm/docs/memory-abi.md) as a guest sees
 * it: memcpy, memmove and memset build the same six-word request and make one
 * host call, at every size. The row's step cap is far below the guest byte loop
 * the frame-sized and repeated small calls would need, so a runtime that falls
 * back to a guest loop fails even though the data would still be correct.
 *
 * Ranges covered: large (a frame), zero, small (below the retired inline
 * threshold), and overlapping in both directions.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_WIDTH 800
#define FRAME_HEIGHT 600
#define FRAME_BYTES (FRAME_WIDTH * FRAME_HEIGHT * 4)

/* A frame is checked sparsely so the guest's own verification does not dominate
   the step count; the last byte is always checked. */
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

/* True when memory[0..count) holds first, first + 1, ... so a moved block is
   distinguishable from one left in place. */
static int bytes_are(const unsigned char *memory, unsigned int count,
                     unsigned char first) {
    unsigned int index = 0;
    while (index < count) {
        if (memory[index] != (unsigned char)(first + index)) {
            return 0;
        }
        ++index;
    }
    return 1;
}

static int small_ranges_are_host_calls(unsigned char *window) {
    unsigned int iteration = 0;
    /* Each trip is three calls of at most 32 bytes. A guest byte loop would
       retire at least half a million instructions for the 81,920 bytes here
       (about eight per moved byte, more in practice), which is why the
       repeated small ranges in the row prove the host path as much as the
       frame copy does. */
    while (iteration < 1280U) {
        if (memcpy(window + 32, window, 32) != window + 32) {
            return 0;
        }
        if (memmove(window, window + 8, 24) != window) {
            return 0;
        }
        if (memset(window + 56, 0x5A, 8) != window + 56) {
            return 0;
        }
        ++iteration;
    }
    return 1;
}

int main(void) {
    unsigned char *source = (unsigned char *)malloc(FRAME_BYTES);
    unsigned char *destination = (unsigned char *)malloc(FRAME_BYTES);
    unsigned char window[96];
    unsigned int index = 0;

    if (source == 0 || destination == 0) {
        puts("memory: no memory");
        return 1;
    }

    /* Large: one host memset and one host memcpy for the whole frame. */
    if (memset(source, 0xA5, FRAME_BYTES) != source) {
        puts("memory: FAILED large memset result");
        return 1;
    }
    if (memcpy(destination, source, FRAME_BYTES) != destination) {
        puts("memory: FAILED large memcpy result");
        return 1;
    }
    if (!frame_is_constant(destination, 0xA5)) {
        puts("memory: FAILED large copy content");
        return 1;
    }

    /* Zero: the call succeeds, returns the destination and changes nothing. */
    (void)memset(destination, 0x3C, 8);
    if (memcpy(destination, source, 0) != destination) {
        puts("memory: FAILED zero memcpy result");
        return 1;
    }
    if (memset(destination, 0x11, 0) != destination) {
        puts("memory: FAILED zero memset result");
        return 1;
    }
    if (destination[0] != 0x3C || destination[7] != 0x3C) {
        puts("memory: FAILED zero count wrote bytes");
        return 1;
    }

    /* Small: sizes below the retired inline threshold are host calls too. */
    while (index < 16U) {
        window[index] = (unsigned char)index;
        ++index;
    }
    if (memcpy(window + 16, window, 12) != window + 16) {
        puts("memory: FAILED small memcpy result");
        return 1;
    }
    if (!bytes_are(window + 16, 12, 0)) {
        puts("memory: FAILED small copy content");
        return 1;
    }
    if (memset(window, 0x77, 3) != window) {
        puts("memory: FAILED small memset result");
        return 1;
    }
    if (window[0] != 0x77 || window[1] != 0x77 || window[2] != 0x77 ||
        window[3] != 3) {
        puts("memory: FAILED small fill content");
        return 1;
    }

    /* Overlap, destination above source: a forward loop would corrupt the tail. */
    index = 0;
    while (index < 32U) {
        window[index] = (unsigned char)index;
        ++index;
    }
    if (memmove(window + 4, window, 16) != window + 4) {
        puts("memory: FAILED overlap memmove result");
        return 1;
    }
    if (!bytes_are(window + 4, 16, 0)) {
        puts("memory: FAILED overlap above content");
        return 1;
    }

    /* Overlap, destination below source: a backward loop would corrupt the head. */
    index = 0;
    while (index < 32U) {
        window[index] = (unsigned char)index;
        ++index;
    }
    if (memmove(window, window + 4, 16) != window) {
        puts("memory: FAILED overlap-back memmove result");
        return 1;
    }
    if (!bytes_are(window, 16, 4)) {
        puts("memory: FAILED overlap below content");
        return 1;
    }

    if (!small_ranges_are_host_calls(window)) {
        puts("memory: FAILED repeated small ranges");
        return 1;
    }

    free(source);
    free(destination);
    puts("memory: ok");
    return 0;
}
