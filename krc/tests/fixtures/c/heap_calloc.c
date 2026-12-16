// The family `calloc` and `realloc` paths on KR32, KR216 and KR232.
//
// `calloc` zeroes fresh and reused blocks on both sides of the 32-byte
// threshold (the byte loop at or below 32, the family `memset` above it) and
// refuses a `count * size` product that would wrap the target's unsigned int.
// `realloc` keeps the family shape: NULL allocates, growth/shrink preserve the
// prefix, a failed request leaves the original intact, and `realloc(p, 0)`
// returns a non-null zero-size block and frees `p`. Returns 42 when every check
// holds.
#include <stdlib.h>

#if defined(__kr216__)
#define HEAP_ALIGNMENT 2u
#elif defined(__kr32__) || defined(__kr232__)
#define HEAP_ALIGNMENT 8u
#else
#error "heap_calloc.c runs on kr32, kr216 and kr232"
#endif

static int is_aligned(void *pointer) {
    return ((unsigned int)pointer & (HEAP_ALIGNMENT - 1u)) == 0u;
}

static int is_zero(const unsigned char *bytes, unsigned int count) {
    unsigned int index;
    for (index = 0; index < count; index++) {
        if (bytes[index] != 0) {
            return 0;
        }
    }
    return 1;
}

/* Fill a block with a dirty pattern, free it behind a guard so it stays on the
   free list, then take it back with calloc and require the same address and a
   cleared payload. The guard is freed afterwards so the heap returns to empty. */
static int reused_zeroed(unsigned int count, unsigned int size,
                         unsigned int total) {
    unsigned char *dirty = (unsigned char *)malloc(total);
    if (dirty == 0 || !is_aligned(dirty)) {
        return 0;
    }
    unsigned char *guard = (unsigned char *)malloc(16);
    if (guard == 0) {
        return 0;
    }
    unsigned int index;
    for (index = 0; index < total; index++) {
        dirty[index] = 0xAA;
    }
    free(dirty);
    unsigned char *cleared = (unsigned char *)calloc(count, size);
    if (cleared != dirty) {
        return 0;
    }
    if (!is_zero(cleared, total)) {
        return 0;
    }
    free(cleared);
    free(guard);
    return 1;
}

int main(void) {
    struct heap_info info;
    unsigned int index;
    if (_heapwalk(&info) != 0 || info.total_bytes == 0) {
        return 1;
    }
    const unsigned int total_bytes = info.total_bytes;
    const unsigned int empty_top = info.top_bytes;

    // Fresh calloc blocks of every shape are zeroed and aligned. 32 bytes and
    // below take the loop; 33 and above take the memset path.
    const unsigned int sizes[5] = {1u, 16u, 32u, 33u, 256u};
    for (index = 0; index < 5u; index++) {
        const unsigned int size = sizes[index];
        unsigned char *block = (unsigned char *)calloc(1, size);
        if (block == 0 || !is_aligned(block) || !is_zero(block, size)) {
            return 10;
        }
        free(block);
    }
    unsigned char *pair = (unsigned char *)calloc(8, 4);
    if (pair == 0 || !is_zero(pair, 32u)) {
        return 11;
    }
    free(pair);
    pair = (unsigned char *)calloc(4, 8);
    if (pair == 0 || !is_zero(pair, 32u)) {
        return 12;
    }
    free(pair);

    // A dirty freed block is reused and cleared on both sides of the threshold.
    if (!reused_zeroed(8u, 4u, 32u)) {
        return 13;
    }
    if (!reused_zeroed(1u, 33u, 33u)) {
        return 14;
    }
    if (!reused_zeroed(8u, 8u, 64u)) {
        return 15;
    }
    if (!reused_zeroed(16u, 16u, 256u)) {
        return 16;
    }

    // The product must be refused rather than wrapped: 0x10000 * 0x10000 is the
    // 32-bit wrap to zero, and the other pairs overflow too. On KR216 the
    // 16-bit word wraps at 0x10000, so those pairs are refused there as well.
#if defined(__kr216__)
    if (calloc(256u, 256u) != 0 || calloc(0xFFFFu, 2u) != 0 ||
        calloc(0xFFFEu, 0xFFFEu) != 0) {
        return 17;
    }
#else
    if (calloc(0x10000u, 0x10000u) != 0 ||
        calloc(0xFFFFFFFFu, 2u) != 0 || calloc(2u, 0x80000000u) != 0 ||
        calloc(0x80000000u, 2u) != 0) {
        return 17;
    }
#endif
    if (_heapwalk(&info) != 0 || info.free_blocks != 0 ||
        info.free_bytes != 0 || info.top_bytes != empty_top) {
        return 18;
    }

    // realloc(NULL, n) allocates; growth and shrink preserve the prefix.
    unsigned char *grow = (unsigned char *)realloc(0, 8);
    if (grow == 0 || !is_aligned(grow)) {
        return 20;
    }
    for (index = 0; index < 8u; index++) {
        grow[index] = (unsigned char)(0x10u + index);
    }
    unsigned char *grown = (unsigned char *)realloc(grow, 32);
    if (grown == 0) {
        return 21;
    }
    for (index = 0; index < 8u; index++) {
        if (grown[index] != (unsigned char)(0x10u + index)) {
            return 22;
        }
    }
    for (index = 8u; index < 32u; index++) {
        grown[index] = (unsigned char)(0x20u + index);
    }
    unsigned char *shrunk = (unsigned char *)realloc(grown, 8);
    if (shrunk == 0) {
        return 23;
    }
    for (index = 0; index < 8u; index++) {
        if (shrunk[index] != (unsigned char)(0x10u + index)) {
            return 24;
        }
    }

    // A request larger than the heap fails and leaves the original allocated
    // and intact. On KR216 the 0xFFFF request is also the size whose 2-byte
    // rounding would wrap.
    if (realloc(shrunk, total_bytes) != 0) {
        return 25;
    }
#if defined(__kr216__)
    if (realloc(shrunk, 0xFFFFu) != 0) {
        return 26;
    }
#endif
    for (index = 0; index < 8u; index++) {
        if (shrunk[index] != (unsigned char)(0x10u + index)) {
            return 27;
        }
    }

    // The family shape for realloc(p, 0): a non-null zero-size replacement, with
    // the old block freed and available to the next same-size request.
    unsigned char *empty = (unsigned char *)realloc(shrunk, 0);
    if (empty == 0) {
        return 28;
    }
    unsigned char *reclaimed = (unsigned char *)malloc(8);
    if (reclaimed != shrunk) {
        return 29;
    }
    free(reclaimed);
    free(empty);

    if (_heapwalk(&info) != 0 || info.free_blocks != 0 ||
        info.free_bytes != 0 || info.top_bytes != empty_top) {
        return 30;
    }
    return 42;
}
