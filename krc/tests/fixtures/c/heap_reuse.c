// Compaction-free reuse on the shared family heap: in-place `realloc`, split
// remainders, coalescing across holes and the documented external-fragmentation
// limit. Returns 42 when every check holds.
//
// A live block cannot be moved by a C allocator: the program may hold its
// address in a register, on the stack or in memory the runtime cannot see, so
// moving compaction would invalidate pointers. The allocator instead reclaims
// every adjacent free run on `free` and grows or shrinks a block in place when
// the adjacent free space allows. The last section pins the tradeoff: three
// non-adjacent 64-byte holes and a full top refuse a 128-byte request even
// though moving two blocks would make room; freeing the guards merges the holes
// and the request then succeeds at the lowest merged address.
#include <stdlib.h>

#if defined(__kr216__)
#define HEAP_HEADER 4u
#define HEAP_ALIGNMENT 2u
#elif defined(__kr32__) || defined(__kr232__)
#define HEAP_HEADER 8u
#define HEAP_ALIGNMENT 8u
#else
#error "heap_reuse.c runs on kr32, kr216 and kr232"
#endif

static int is_aligned(void *pointer) {
    return ((unsigned int)pointer & (HEAP_ALIGNMENT - 1u)) == 0u;
}

static int is_empty(const struct heap_info *info) {
    return info->free_blocks == 0u && info->free_bytes == 0u &&
           info->smallest_free == 0u && info->largest_free == 0u &&
           info->average_free == 0u;
}

static int holds(const unsigned char *bytes, unsigned int count,
                 unsigned char value) {
    unsigned int index;
    for (index = 0; index < count; index++) {
        if (bytes[index] != value) {
            return 0;
        }
    }
    return 1;
}

static void fill(unsigned char *bytes, unsigned int count, unsigned char value) {
    unsigned int index;
    for (index = 0; index < count; index++) {
        bytes[index] = value;
    }
}

int main(void) {
    struct heap_info info;
    const unsigned int header = HEAP_HEADER;
    if (_heapwalk(&info) != 0 || info.heap_start >= info.heap_limit) {
        return 1;
    }
    const unsigned int empty_top = info.top_bytes;
    const unsigned int aligned_start = info.heap_limit - empty_top;
    if (!is_empty(&info)) {
        return 2;
    }

    // --- grow in place into a free successor, then shrink, then grow back ---
    unsigned char *a = (unsigned char *)malloc(32);
    unsigned char *b = (unsigned char *)malloc(32);
    unsigned char *c = (unsigned char *)malloc(32);
    if (a == 0 || b == 0 || c == 0) {
        return 10;
    }
    if ((unsigned int)b - (unsigned int)a != 32u + header ||
        (unsigned int)c - (unsigned int)b != 32u + header) {
        return 11;
    }
    fill(a, 32, 0xA1);
    fill(b, 32, 0xA2);
    fill(c, 32, 0xA3);
    free(b);
    if (_heapwalk(&info) != 0 || info.free_blocks != 1u ||
        info.free_bytes != 32u ||
        info.top_bytes != empty_top - 3u * (32u + header)) {
        return 12;
    }
    // a and b together hold 32 + header + 32 payload: the exact merged size.
    const unsigned int grow = 2u * 32u + header;
    unsigned char *a2 = (unsigned char *)realloc(a, grow);
    if (a2 == 0 || a2 != a) {
        return 13;
    }
    if (!holds(a, 32, 0xA1) || !holds(c, 32, 0xA3)) {
        return 14;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 0u ||
        info.free_bytes != 0u ||
        info.top_bytes != empty_top - 3u * (32u + header)) {
        return 15;
    }
    fill(a, grow, 0xB1);
    unsigned char *a3 = (unsigned char *)realloc(a, 32);
    if (a3 == 0 || a3 != a) {
        return 16;
    }
    if (!holds(a, 32, 0xB1) || !holds(c, 32, 0xA3)) {
        return 17;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 1u ||
        info.free_bytes != 32u ||
        info.top_bytes != empty_top - 3u * (32u + header)) {
        return 18;
    }
    fill(a, 32, 0xC1);
    unsigned char *a4 = (unsigned char *)realloc(a, grow);
    if (a4 == 0 || a4 != a) {
        return 19;
    }
    if (!holds(a, 32, 0xC1) || !holds(c, 32, 0xA3)) {
        return 20;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 0u ||
        info.free_bytes != 0u ||
        info.top_bytes != empty_top - 3u * (32u + header)) {
        return 21;
    }
    fill(a + 32, 32, 0xC2);
    free(a);
    free(c);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 22;
    }

    // --- grow in place into the top region, then shrink the tail away ---
    unsigned char *x = (unsigned char *)malloc(32);
    if (x == 0 || (unsigned int)x != aligned_start + header) {
        return 30;
    }
    fill(x, 32, 0xD1);
    if (_heapwalk(&info) != 0 ||
        info.top_bytes != empty_top - (32u + header)) {
        return 31;
    }
    unsigned char *x2 = (unsigned char *)realloc(x, 96);
    if (x2 == 0 || x2 != x) {
        return 32;
    }
    if (!holds(x, 32, 0xD1)) {
        return 33;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 0u ||
        info.top_bytes != empty_top - (96u + header)) {
        return 34;
    }
    fill(x + 32, 64, 0xD2);
    unsigned char *x3 = (unsigned char *)realloc(x, 16);
    if (x3 == 0 || x3 != x) {
        return 35;
    }
    if (!holds(x, 16, 0xD1)) {
        return 36;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 0u ||
        info.free_bytes != 0u ||
        info.top_bytes != empty_top - (16u + header)) {
        return 37;
    }
    free(x);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 38;
    }

    // --- shrink before an allocated guard: the remainder is reusable ---
    unsigned char *big = (unsigned char *)malloc(128);
    unsigned char *guard = (unsigned char *)malloc(64);
    if (big == 0 || guard == 0) {
        return 40;
    }
    if ((unsigned int)big != aligned_start + header ||
        (unsigned int)guard - (unsigned int)big != 128u + header) {
        return 41;
    }
    fill(big, 128, 0xE1);
    fill(guard, 64, 0xE2);
    const unsigned int split_top =
        empty_top - (128u + header) - (64u + header);
    if (_heapwalk(&info) != 0 || info.top_bytes != split_top) {
        return 42;
    }
    unsigned char *big2 = (unsigned char *)realloc(big, 32);
    if (big2 == 0 || big2 != big) {
        return 43;
    }
    const unsigned int rest_payload = 128u - 32u - header;
    if (!holds(big, 32, 0xE1) || !holds(guard, 64, 0xE2)) {
        return 44;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 1u ||
        info.free_bytes != rest_payload || info.top_bytes != split_top) {
        return 45;
    }
    unsigned char *hole = (unsigned char *)malloc(rest_payload);
    if (hole == 0 || hole != big + header + 32u) {
        return 46;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 0u ||
        info.free_bytes != 0u || info.top_bytes != split_top) {
        return 47;
    }
    fill(hole, rest_payload, 0xE3);
    free(hole);
    if (_heapwalk(&info) != 0 || info.free_blocks != 1u ||
        info.free_bytes != rest_payload) {
        return 48;
    }
    free(guard);
    free(big);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 49;
    }

    // --- external fragmentation: non-adjacent holes and a full top ---
    // h1 g1 h2 g2 h3 g3 are contiguous, then the filler consumes the top down
    // to a remaining top smaller than a 128-byte request plus its header.
    unsigned char *h1 = (unsigned char *)malloc(64);
    unsigned char *g1 = (unsigned char *)malloc(16);
    unsigned char *h2 = (unsigned char *)malloc(64);
    unsigned char *g2 = (unsigned char *)malloc(16);
    unsigned char *h3 = (unsigned char *)malloc(64);
    unsigned char *g3 = (unsigned char *)malloc(16);
    if (h1 == 0 || g1 == 0 || h2 == 0 || g2 == 0 || h3 == 0 || g3 == 0) {
        return 50;
    }
    if ((unsigned int)g1 - (unsigned int)h1 != 64u + header ||
        (unsigned int)h2 - (unsigned int)g1 != 16u + header ||
        (unsigned int)g2 - (unsigned int)h2 != 64u + header ||
        (unsigned int)h3 - (unsigned int)g2 != 16u + header ||
        (unsigned int)g3 - (unsigned int)h3 != 64u + header) {
        return 51;
    }
    fill(h1, 64, 0xF1);
    fill(g1, 16, 0xF2);
    fill(h2, 64, 0xF3);
    fill(g2, 16, 0xF4);
    fill(h3, 64, 0xF5);
    fill(g3, 16, 0xF6);
    if (_heapwalk(&info) != 0) {
        return 52;
    }
    const unsigned int top_after_pattern = info.top_bytes;
    if (top_after_pattern <= 64u + 2u * header) {
        return 53;
    }
    unsigned int fill_request = top_after_pattern - header - 64u;
    fill_request &= ~(HEAP_ALIGNMENT - 1u);
    if (fill_request < HEAP_ALIGNMENT) {
        return 54;
    }
    unsigned char *filler = (unsigned char *)malloc(fill_request);
    if (filler == 0) {
        return 55;
    }
    fill(filler, 16, 0xF7);
    const unsigned int remaining_top =
        top_after_pattern - header - fill_request;
    if (remaining_top >= 128u + header) {
        return 56;
    }
    if (_heapwalk(&info) != 0 || info.top_bytes != remaining_top) {
        return 57;
    }
    // Three 64-byte holes, none adjacent: the free list has 3 blocks.
    free(h1);
    free(h2);
    free(h3);
    if (_heapwalk(&info) != 0 || info.free_blocks != 3u ||
        info.free_bytes != 192u || info.smallest_free != 64u ||
        info.largest_free != 64u || info.average_free != 64u) {
        return 58;
    }
    // A 128-byte request fits no hole and not the top: it is refused without
    // moving live blocks, and every live block keeps its contents.
    if (malloc(128) != 0) {
        return 59;
    }
    if (!holds(g1, 16, 0xF2) || !holds(g2, 16, 0xF4) ||
        !holds(g3, 16, 0xF6) || !holds(filler, 16, 0xF7)) {
        return 60;
    }
    // A fitting request takes the lowest-address hole.
    unsigned char *reuse = (unsigned char *)malloc(64);
    if (reuse == 0 || reuse != h1) {
        return 61;
    }
    fill(reuse, 64, 0xF8);
    if (_heapwalk(&info) != 0 || info.free_blocks != 2u ||
        info.free_bytes != 128u) {
        return 62;
    }
    // Freeing g1 (16) merges it with the free h2 (64): an 80-byte run at h2's
    // successor; h3 stays a separate 64-byte block.
    free(g1);
    if (_heapwalk(&info) != 0 || info.free_blocks != 2u ||
        info.free_bytes != 64u + 16u + header + 64u) {
        return 63;
    }
    // Freeing g2 merges that run with the free h3: one block holding g1, h2, g2
    // and h3 (160 payload bytes plus three headers).
    const unsigned int merged_payload =
        16u + header + 64u + header + 16u + header + 64u;
    free(g2);
    if (_heapwalk(&info) != 0 || info.free_blocks != 1u ||
        info.free_bytes != merged_payload) {
        return 64;
    }
    unsigned char *merged_alloc = (unsigned char *)malloc(128);
    if (merged_alloc == 0 || merged_alloc != g1) {
        return 65;
    }
    fill(merged_alloc, 128, 0xF9);
    // The request splits the merged run: the remainder stays free at g1 + header
    // + 128 and is the allocated successor's (g3's) free predecessor.
    const unsigned int tail_payload = merged_payload - 128u - header;
    if (_heapwalk(&info) != 0 || info.free_blocks != 1u ||
        info.free_bytes != tail_payload || info.top_bytes != remaining_top) {
        return 66;
    }
    if (!holds(reuse, 64, 0xF8) || !holds(g3, 16, 0xF6) ||
        !holds(filler, 16, 0xF7)) {
        return 67;
    }
    free(merged_alloc);
    free(reuse);
    free(g3);
    free(filler);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 68;
    }
    return 42;
}
