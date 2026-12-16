// The shared family heap on KR32, KR216 and KR232: address-ordered free list,
// first-fit, split with a reusable remainder, left/right/both coalescing, top
// absorption, `_heapwalk` stats (including the separate top region), and a long
// alloc/free stress over a small slot table. Returns 42 when every check holds.
//
// The expected alignment and header size come from the target profile: KR216 is
// a 16-bit target with 2-byte requests and a 4-byte header; KR32 and KR232 round
// requests to 8 bytes over an 8-byte header. Every check below is written in
// terms of those two constants, so the same fixture proves all three targets.
#include <stdlib.h>

#if defined(__kr216__)
#define HEAP_ALIGNMENT 2u
#define HEAP_HEADER 4u
#elif defined(__kr32__) || defined(__kr232__)
#define HEAP_ALIGNMENT 8u
#define HEAP_HEADER 8u
#else
#error "heap_family.c runs on kr32, kr216 and kr232"
#endif

#define BLOCK 64u

extern char __heap_start[];
extern char __heap_end[];

static int is_aligned(void *pointer) {
    return ((unsigned int)pointer & (HEAP_ALIGNMENT - 1u)) == 0u;
}

static int free_list_is(const struct heap_info *info, unsigned int blocks,
                        unsigned int bytes, unsigned int smallest,
                        unsigned int largest, unsigned int average) {
    return info->free_blocks == blocks && info->free_bytes == bytes &&
           info->smallest_free == smallest && info->largest_free == largest &&
           info->average_free == average;
}

/* Every free block that coalesces into the bump cursor leaves the free list, so
   "nothing allocated" is an empty free list plus the whole top region. */
static int is_empty(const struct heap_info *info) {
    return free_list_is(info, 0u, 0u, 0u, 0u, 0u);
}

int main(void) {
    struct heap_info info;
    unsigned int index;
    unsigned int index2;
    const unsigned int header = HEAP_HEADER;
    const unsigned int block = BLOCK + HEAP_HEADER;

    if (_heapwalk(&info) != 0) {
        return 1;
    }
    if (info.heap_start != (unsigned int)__heap_start) {
        return 2;
    }
    if (info.heap_limit != (unsigned int)__heap_end) {
        return 3;
    }
    if (info.heap_limit > info.heap_start) {
        if (info.total_bytes != info.heap_limit - info.heap_start) {
            return 4;
        }
    } else if (info.total_bytes != 0u) {
        return 4;
    }
    const unsigned int aligned_start =
        (info.heap_start + (HEAP_ALIGNMENT - 1u)) & ~(HEAP_ALIGNMENT - 1u);
    if (info.heap_limit > aligned_start) {
        if (info.top_bytes != info.heap_limit - aligned_start) {
            return 5;
        }
    } else if (info.top_bytes != 0u) {
        return 5;
    }
    const unsigned int empty_top = info.top_bytes;
    if (!is_empty(&info)) {
        return 6;
    }
    if (_heapwalk(0) != -1) {
        return 7;
    }

    // --- Address-ordered first-fit and coalescing ---------------------------
    // Five fresh blocks are contiguous: payload at aligned_start + header, then
    // each next block starts header + BLOCK after the previous payload.
    unsigned char *a = (unsigned char *)malloc(BLOCK);
    unsigned char *b = (unsigned char *)malloc(BLOCK);
    unsigned char *c = (unsigned char *)malloc(BLOCK);
    unsigned char *d = (unsigned char *)malloc(BLOCK);
    unsigned char *e = (unsigned char *)malloc(BLOCK);
    if (a == 0 || b == 0 || c == 0 || d == 0 || e == 0) {
        return 10;
    }
    if (!is_aligned(a) || !is_aligned(b) || !is_aligned(c) || !is_aligned(d) ||
        !is_aligned(e)) {
        return 11;
    }
    if ((unsigned int)a != aligned_start + header) {
        return 12;
    }
    if ((unsigned int)b - (unsigned int)a != block ||
        (unsigned int)c - (unsigned int)b != block ||
        (unsigned int)d - (unsigned int)c != block ||
        (unsigned int)e - (unsigned int)d != block) {
        return 13;
    }
    if (_heapwalk(&info) != 0 ||
        info.top_bytes != empty_top - 5u * block) {
        return 14;
    }

    // Left coalescing: freeing b after a merges b's block into a's, and the
    // merged block is the only entry on the list.
    free(a);
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, BLOCK, BLOCK, BLOCK, BLOCK)) {
        return 15;
    }
    free(b);
    unsigned int merged = 2u * BLOCK + header;
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, merged, merged, merged, merged)) {
        return 16;
    }
    if (info.top_bytes != empty_top - 5u * block) {
        return 17;
    }
    free(c);
    merged = 3u * BLOCK + 2u * header;
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, merged, merged, merged, merged)) {
        return 18;
    }
    free(d);
    merged = 4u * BLOCK + 3u * header;
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, merged, merged, merged, merged)) {
        return 19;
    }
    // Freeing e makes the merged block reach the bump cursor: it leaves the
    // free list and the whole top region is unallocated again.
    free(e);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 20;
    }

    // --- Both-side coalescing, and first-fit takes the lowest address ------
    a = (unsigned char *)malloc(BLOCK);
    b = (unsigned char *)malloc(BLOCK);
    c = (unsigned char *)malloc(BLOCK);
    d = (unsigned char *)malloc(BLOCK);
    e = (unsigned char *)malloc(BLOCK);
    if (a == 0 || b == 0 || c == 0 || d == 0 || e == 0) {
        return 21;
    }
    free(a);
    free(c);
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 2u, 2u * BLOCK, BLOCK, BLOCK, BLOCK)) {
        return 22;
    }
    // First-fit scans in address order, so the request takes a, not c.
    unsigned char *lowest = (unsigned char *)malloc(BLOCK);
    if (lowest != a) {
        return 23;
    }
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, BLOCK, BLOCK, BLOCK, BLOCK)) {
        return 24;
    }
    free(lowest);
    // b is between the free a and the free c: one free merges both sides.
    free(b);
    merged = 3u * BLOCK + 2u * header;
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, merged, merged, merged, merged)) {
        return 25;
    }
    if (info.top_bytes != empty_top - 5u * block) {
        return 26;
    }
    free(d);
    merged = 4u * BLOCK + 3u * header;
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, merged, merged, merged, merged)) {
        return 27;
    }
    free(e);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 28;
    }

    // --- Right-side coalescing ---------------------------------------------
    a = (unsigned char *)malloc(BLOCK);
    b = (unsigned char *)malloc(BLOCK);
    c = (unsigned char *)malloc(BLOCK);
    d = (unsigned char *)malloc(BLOCK);
    e = (unsigned char *)malloc(BLOCK);
    if (a == 0 || b == 0 || c == 0 || d == 0 || e == 0) {
        return 29;
    }
    free(c);
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, BLOCK, BLOCK, BLOCK, BLOCK)) {
        return 30;
    }
    // b's successor is the free c block, so b absorbs c.
    free(b);
    merged = 2u * BLOCK + header;
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, merged, merged, merged, merged)) {
        return 31;
    }
    // a's successor is now the merged block, so a absorbs it in turn.
    free(a);
    merged = 3u * BLOCK + 2u * header;
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, merged, merged, merged, merged)) {
        return 32;
    }
    free(d);
    free(e);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 33;
    }

    // --- Splitting and the minimum-remainder boundary -----------------------
    // A 128-byte block followed by a guard; freeing the big block leaves it on
    // the list. A request that leaves exactly header + alignment bytes produces
    // a split with an alignment-sized free remainder at the split address.
    const unsigned int split_request = 128u - (header + HEAP_ALIGNMENT);
    const unsigned int guard_top = empty_top - (128u + header) - (64u + header);
    unsigned char *big = (unsigned char *)malloc(128);
    unsigned char *guard = (unsigned char *)malloc(64);
    if (big == 0 || guard == 0) {
        return 34;
    }
    if ((unsigned int)big != aligned_start + header ||
        (unsigned int)guard - (unsigned int)big != 128u + header) {
        return 35;
    }
    free(big);
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, 128u, 128u, 128u, 128u) ||
        info.top_bytes != guard_top) {
        return 36;
    }
    unsigned char *left = (unsigned char *)malloc(split_request);
    if (left == 0) {
        return 37;
    }
    if (left != big) {
        return 38;
    }
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 1u, HEAP_ALIGNMENT, HEAP_ALIGNMENT,
                      HEAP_ALIGNMENT, HEAP_ALIGNMENT) ||
        info.top_bytes != guard_top) {
        return 39;
    }
    // The remainder is reused exactly at the split address: left payload, its
    // request, the split header, then the remainder payload.
    unsigned char *tail = (unsigned char *)malloc(HEAP_ALIGNMENT);
    if (tail == 0) {
        return 40;
    }
    if ((unsigned int)tail != (unsigned int)left + split_request + header) {
        return 41;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 0 ||
        info.free_bytes != 0 || info.top_bytes != guard_top) {
        return 42;
    }
    free(left);
    free(tail);
    free(guard);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 43;
    }

    // A remainder smaller than header + alignment is not worth a header: the
    // whole block is used and no free block appears.
    big = (unsigned char *)malloc(128);
    guard = (unsigned char *)malloc(64);
    if (big == 0 || guard == 0) {
        return 44;
    }
    if ((unsigned int)big != aligned_start + header) {
        return 45;
    }
    free(big);
    const unsigned int whole_request = 128u - header;
    unsigned char *whole = (unsigned char *)malloc(whole_request);
    if (whole == 0 || whole != big) {
        return 46;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != 0 ||
        info.free_bytes != 0 || info.top_bytes != guard_top) {
        return 47;
    }
    free(whole);
    free(guard);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 48;
    }

    // --- Top absorption and a large allocation after freeing neighbours ----
    // These three blocks are adjacent and reach the top. Each free returns its
    // block to the cursor; freeing the last restores the empty top exactly.
    a = (unsigned char *)malloc(BLOCK);
    b = (unsigned char *)malloc(BLOCK);
    c = (unsigned char *)malloc(BLOCK);
    if (a == 0 || b == 0 || c == 0) {
        return 49;
    }
    if ((unsigned int)a != aligned_start + header ||
        (unsigned int)b - (unsigned int)a != block ||
        (unsigned int)c - (unsigned int)b != block) {
        return 50;
    }
    free(c);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top - 2u * block) {
        return 51;
    }
    free(b);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top - block) {
        return 52;
    }
    free(a);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 53;
    }
    // The merged payload the three blocks could supply is 3*BLOCK + 2*header.
    // It is now carved from the restored top at the same address.
    const unsigned int combined = 3u * BLOCK + 2u * header;
    whole = (unsigned char *)malloc(combined);
    if (whole == 0) {
        return 54;
    }
    if (whole != a) {
        return 55;
    }
    if (_heapwalk(&info) != 0 ||
        info.top_bytes != empty_top - (combined + header) ||
        info.free_blocks != 0) {
        return 56;
    }
    free(whole);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 57;
    }

    // --- Free-list statistics across different block sizes ------------------
    // Three non-adjacent free blocks of 32, 64 and 128 payload bytes: 224 free
    // bytes over three blocks, smallest 32, largest 128, and the integer mean
    // 224 / 3 = 74. The guards between them stay allocated, so the blocks do not
    // coalesce until the guards are freed.
    a = (unsigned char *)malloc(32);
    b = (unsigned char *)malloc(16);
    c = (unsigned char *)malloc(64);
    d = (unsigned char *)malloc(16);
    e = (unsigned char *)malloc(128);
    unsigned char *f = (unsigned char *)malloc(16);
    if (a == 0 || b == 0 || c == 0 || d == 0 || e == 0 || f == 0) {
        return 64;
    }
    free(a);
    free(c);
    free(e);
    if (_heapwalk(&info) != 0 ||
        !free_list_is(&info, 3u, 224u, 32u, 128u, 74u)) {
        return 65;
    }
    // Freeing the guards merges the runs and the last free returns the whole
    // block to the top cursor.
    free(b);
    free(d);
    free(f);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 66;
    }

    // --- Long alloc/free stress over a small slot table ---------------------
    // The table holds at most 16 live blocks of 8..192 bytes, so it fits the
    // 64 KiB KR216 heap. Slots are filled, verified and freed in the order a
    // 16-bit LCG chooses, exercising splits, both-side merges and top churn.
    void *slots[16];
    unsigned int slot_sizes[16];
    for (index = 0; index < 16u; index++) {
        slots[index] = 0;
        slot_sizes[index] = 0u;
    }
    unsigned int state = 0x1357u;
    for (index = 0; index < 160u; index++) {
        state = (state * 25173u + 13849u) & 0xFFFFu;
        const unsigned int slot = (state >> 4) & 15u;
        if (slots[slot] != 0) {
            unsigned char *block_bytes = (unsigned char *)slots[slot];
            const unsigned int size = slot_sizes[slot];
            const unsigned char marker =
                (unsigned char)((slot * 37u + size) & 0xFFu);
            for (index2 = 0; index2 < size; index2++) {
                if (block_bytes[index2] != marker) {
                    return 60;
                }
            }
            free(slots[slot]);
            slots[slot] = 0;
            slot_sizes[slot] = 0u;
        } else {
            state = (state * 25173u + 13849u) & 0xFFFFu;
            const unsigned int size = 8u + ((state >> 3) % 24u) * 8u;
            unsigned char *block_bytes = (unsigned char *)malloc(size);
            if (block_bytes == 0 || !is_aligned(block_bytes)) {
                return 61;
            }
            const unsigned char marker =
                (unsigned char)((slot * 37u + size) & 0xFFu);
            for (index2 = 0; index2 < size; index2++) {
                block_bytes[index2] = marker;
            }
            slots[slot] = block_bytes;
            slot_sizes[slot] = size;
        }
    }
    for (index = 0; index < 16u; index++) {
        if (slots[index] != 0) {
            unsigned char *block_bytes = (unsigned char *)slots[index];
            const unsigned int size = slot_sizes[index];
            const unsigned char marker =
                (unsigned char)((index * 37u + size) & 0xFFu);
            for (index2 = 0; index2 < size; index2++) {
                if (block_bytes[index2] != marker) {
                    return 62;
                }
            }
            free(slots[index]);
            slots[index] = 0;
        }
    }
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 63;
    }
    return 42;
}
