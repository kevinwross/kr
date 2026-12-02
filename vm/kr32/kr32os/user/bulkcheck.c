/*
 * G-218 guest scenario under KR32OS: moves buffers through the host bulk-memory
 * syscalls from user mode and checks the rejected-range contract. The host
 * validates every page of the range before moving a byte, so an unmapped page
 * anywhere in the range fails the whole call with -EFAULT and changes nothing.
 */

#include <kr32/cons.h>
#include <kr32/sys.h>

#define BUFFER_BYTES 8192
#define FILL_VALUE 0xA6

/* The user stack window ends at 0x07F00000; the page at the top is unmapped, so
   a range that starts in the last mapped page and crosses into it must be
   rejected before the first byte moves. */
#define STACK_EDGE 0x07EFFF00U

static int samples_are(const unsigned char *memory, int count,
                       unsigned char value) {
    int index = 0;
    while (index < count) {
        if (memory[index] != value) {
            return 0;
        }
        index += 61;
    }
    return 1;
}

int main(void) {
    unsigned char source[BUFFER_BYTES];
    unsigned char destination[BUFFER_BYTES];

    if (sys_mem_fill(source, FILL_VALUE, BUFFER_BYTES, 1) != BUFFER_BYTES) {
        con_puts("bulkcheck: FAILED fill\n");
        return 1;
    }
    if (sys_mem_copy(destination, source, BUFFER_BYTES) != BUFFER_BYTES) {
        con_puts("bulkcheck: FAILED copy\n");
        return 1;
    }
    if (!samples_are(destination, BUFFER_BYTES, FILL_VALUE)) {
        con_puts("bulkcheck: FAILED copy content\n");
        return 1;
    }
    con_puts("bulkcheck: copy ok\n");

    /* memmove semantics for an overlapping range. */
    {
        int index = 0;
        while (index < 1024) {
            source[index] = (unsigned char)index;
            ++index;
        }
        if (sys_mem_copy(source + 64, source, 512) != 512) {
            con_puts("bulkcheck: FAILED overlap copy\n");
            return 1;
        }
        index = 0;
        while (index < 512) {
            if (source[64 + index] != (unsigned char)index) {
                con_puts("bulkcheck: FAILED overlap content\n");
                return 1;
            }
            ++index;
        }
    }
    con_puts("bulkcheck: overlap ok\n");

    /* A range crossing into the unmapped page at the top of the stack window
       must be rejected with no partial effect. */
    if (sys_mem_copy((void *)STACK_EDGE, source, 512) != -14) {
        con_puts("bulkcheck: FAILED edge copy error\n");
        return 1;
    }
    if (sys_mem_fill((void *)STACK_EDGE, 0x55, 512, 1) != -14) {
        con_puts("bulkcheck: FAILED edge fill error\n");
        return 1;
    }
    con_puts("bulkcheck: edge rejected\n");

    /* An unmapped source must leave the destination untouched. */
    if (sys_mem_copy(destination, (const void *)0x00000000, 256) != -14) {
        con_puts("bulkcheck: FAILED unmapped copy error\n");
        return 1;
    }
    if (!samples_are(destination, 256, FILL_VALUE)) {
        con_puts("bulkcheck: FAILED destination changed\n");
        return 1;
    }
    if (sys_mem_fill((void *)0x00000000, 0x55, 256, 1) != -14) {
        con_puts("bulkcheck: FAILED unmapped fill error\n");
        return 1;
    }
    con_puts("bulkcheck: unmapped rejected\n");

    /* A word pattern fill repeats the low four bytes. */
    if (sys_mem_fill(destination, 0x11223344, 64, 4) != 64) {
        con_puts("bulkcheck: FAILED word fill\n");
        return 1;
    }
    if (destination[0] != 0x44 || destination[1] != 0x33 ||
        destination[2] != 0x22 || destination[3] != 0x11) {
        con_puts("bulkcheck: FAILED word fill content\n");
        return 1;
    }
    if (sys_mem_fill(destination, 0xABCD, 6, 2) != 6) {
        con_puts("bulkcheck: FAILED short fill\n");
        return 1;
    }
    if (destination[0] != 0xCD || destination[1] != 0xAB ||
        destination[2] != 0xCD || destination[3] != 0xAB ||
        destination[4] != 0xCD || destination[5] != 0xAB) {
        con_puts("bulkcheck: FAILED short fill content\n");
        return 1;
    }
    con_puts("bulkcheck: patterns ok\n");

    con_puts("bulkcheck: ok\n");
    return 0;
}
