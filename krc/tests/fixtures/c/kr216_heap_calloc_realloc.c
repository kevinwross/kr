// calloc zeroes both fresh and reused blocks and refuses a 16-bit product
// overflow; realloc(NULL, n) allocates, growth and shrink preserve the prefix,
// and a failed realloc returns null without disturbing the original block.
// Returns 42 when every check holds.
#include <stdlib.h>

int main(void) {
    unsigned int index;

    // A fresh calloc is zeroed.
    unsigned char *fresh = (unsigned char *)calloc(16, 4);
    if (fresh == 0) {
        return 1;
    }
    for (index = 0; index < 64; index++) {
        if (fresh[index] != 0) {
            return 2;
        }
    }

    // A freed dirty block is reused for calloc and cleared on the way out.
    unsigned char *dirty = (unsigned char *)malloc(64);
    if (dirty == 0) {
        return 3;
    }
    for (index = 0; index < 64; index++) {
        dirty[index] = 0xAA;
    }
    free(dirty);
    unsigned char *reused = (unsigned char *)calloc(16, 4);
    if (reused == 0) {
        return 4;
    }
    if (reused != dirty) {
        return 5;
    }
    for (index = 0; index < 64; index++) {
        if (reused[index] != 0) {
            return 6;
        }
    }

    // count * size would wrap in 16 bits for both of these; calloc must return
    // null instead of allocating the wrapped (smaller) count.
    if (calloc(256, 256) != 0) {
        return 7;
    }
    if (calloc(0xFFFF, 2) != 0) {
        return 8;
    }
    if (calloc(0xFFFE, 0xFFFE) != 0) {
        return 9;
    }

    // realloc(NULL, n) allocates like malloc.
    unsigned char *grow = (unsigned char *)realloc(0, 8);
    if (grow == 0) {
        return 10;
    }
    for (index = 0; index < 8; index++) {
        grow[index] = (unsigned char)(0x10 + index);
    }

    // Growing moves the block and preserves the old bytes.
    unsigned char *grown = (unsigned char *)realloc(grow, 32);
    if (grown == 0) {
        return 11;
    }
    for (index = 0; index < 8; index++) {
        if (grown[index] != (unsigned char)(0x10 + index)) {
            return 12;
        }
    }
    for (index = 8; index < 32; index++) {
        grown[index] = (unsigned char)(0x20 + index);
    }

    // Shrinking preserves the kept prefix.
    unsigned char *shrunk = (unsigned char *)realloc(grown, 8);
    if (shrunk == 0) {
        return 13;
    }
    for (index = 0; index < 8; index++) {
        if (shrunk[index] != (unsigned char)(0x10 + index)) {
            return 14;
        }
    }

    // A realloc that cannot satisfy the request returns null and leaves the
    // original block allocated and intact; the 0xFFFF request is also the size
    // whose 2-byte rounding would wrap.
    if (realloc(shrunk, 0xFFFFu) != 0) {
        return 15;
    }
    for (index = 0; index < 8; index++) {
        if (shrunk[index] != (unsigned char)(0x10 + index)) {
            return 16;
        }
    }
    if (realloc(shrunk, 0xFFFEu) != 0) {
        return 17;
    }
    for (index = 0; index < 8; index++) {
        if (shrunk[index] != (unsigned char)(0x10 + index)) {
            return 18;
        }
    }

    // The original pointer is still live and frees normally; a same-size
    // request then takes that block back.
    free(shrunk);
    unsigned char *again = (unsigned char *)malloc(8);
    if (again != shrunk) {
        return 19;
    }

    // The family shape for realloc(pointer, 0): allocate a zero-size block,
    // copy nothing, free the old block, and return the new non-null pointer;
    // the freed old block is then available for a same-size request.
    unsigned char *empty = (unsigned char *)realloc(again, 0);
    if (empty == 0) {
        return 20;
    }
    unsigned char *reclaimed = (unsigned char *)malloc(8);
    if (reclaimed != again) {
        return 21;
    }
    free(reclaimed);
    free(empty);
    free(reused);
    free(fresh);
    return 42;
}
