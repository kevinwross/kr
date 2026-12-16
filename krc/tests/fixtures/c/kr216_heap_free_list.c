// The KR216 heap is the shared family heap, not a bump cursor: free(NULL) is
// harmless, fresh blocks are 2-byte aligned, a freed block serves the next
// request that fits it, a too-small freed block is skipped, and allocate/free
// churn reuses the same space instead of consuming the 64 KiB address space.
// The shared coalescing/splitting checks live in heap_family.c; this row keeps
// the original reuse and alignment contract. Returns 42 when every check holds.
#include <stdlib.h>

static int aligned(void *pointer) {
    return ((unsigned int)pointer & 1u) == 0;
}

int main(void) {
    // free(NULL) must be a no-op.
    free(0);

    // Every fresh block is 2-byte aligned, including odd request sizes, and
    // live allocations never alias each other.
    unsigned int sizes[8] = {1u, 2u, 3u, 5u, 7u, 9u, 15u, 33u};
    void *blocks[8];
    for (int index = 0; index < 8; index++) {
        blocks[index] = malloc(sizes[index]);
        if (blocks[index] == 0) {
            return 1;
        }
        if (!aligned(blocks[index])) {
            return 2;
        }
        for (int other = 0; other < index; other++) {
            if (blocks[other] == blocks[index]) {
                return 3;
            }
        }
    }

    // An exact-size request reuses the freed block.
    unsigned char *small = (unsigned char *)malloc(8);
    unsigned char *large = (unsigned char *)malloc(24);
    if (small == 0 || large == 0 || small == large) {
        return 4;
    }
    free(small);
    unsigned char *small_again = (unsigned char *)malloc(8);
    if (small_again != small) {
        return 5;
    }
    free(large);
    unsigned char *large_again = (unsigned char *)malloc(24);
    if (large_again != large) {
        return 6;
    }

    // First-fit skips a freed block too small for the request; it stays on the
    // list for a later request that does fit, and the larger block is carved
    // fresh from the cursor.
    free(small_again);
    unsigned char *bigger = (unsigned char *)malloc(16);
    if (bigger == 0 || bigger == small_again) {
        return 7;
    }
    unsigned char *small_third = (unsigned char *)malloc(8);
    if (small_third != small_again) {
        return 8;
    }

    // Interleaved allocation of two sizes must keep its data intact and fit in
    // the 64 KiB heap across 240 rounds: the old bump cursor would consume
    // roughly 65 KiB here, more than the roughly 54 KiB this image leaves.
    for (int round = 0; round < 240; round++) {
        unsigned char *first = (unsigned char *)malloc(8);
        unsigned char *second = (unsigned char *)malloc(256);
        if (first == 0 || second == 0) {
            return 9;
        }
        for (int index = 0; index < 8; index++) {
            first[index] = (unsigned char)((round + index) & 0xFF);
        }
        for (int index = 0; index < 256; index++) {
            second[index] = (unsigned char)((round * 3 + index) & 0xFF);
        }
        for (int index = 0; index < 8; index++) {
            if (first[index] != (unsigned char)((round + index) & 0xFF)) {
                return 10;
            }
        }
        for (int index = 0; index < 256; index++) {
            if (second[index] != (unsigned char)((round * 3 + index) & 0xFF)) {
                return 11;
            }
        }
        free(first);
        free(second);
    }

    free(small_third);
    free(bigger);
    free(large_again);
    for (int index = 0; index < 8; index++) {
        free(blocks[index]);
    }
    return 42;
}
