// Free-cost shape on the shared family heap: a long free list and blocks above
// it that are freed while both physical neighbours are allocated.
//
// `HEAP_FREE_HOLES` 16-byte holes are spread through the heap with 32-byte
// guards between them, and `HEAP_FREE_TARGETS` contiguous 32-byte blocks sit
// above every hole. After the holes are freed (highest first, so an
// address-ordered insertion would not search either), the targets are freed
// from the highest down: each reaches the top cursor, and an allocator that
// searches the free list for its insertion point pays O(holes) per target.
// This heap records the physical predecessor and the free flag, so `free` is
// O(1): the fixture checks the holes survive, the guards keep their bytes, and
// the whole heap returns to the top region. Returns 42 when every check holds.
//
// HEAP_FREE_HOLES and HEAP_FREE_TARGETS may be raised with -D for a
// measurement build; the defaults keep the fixture small on the 64 KiB KR216
// heap.
#include <stdlib.h>

#ifndef HEAP_FREE_HOLES
#define HEAP_FREE_HOLES 128u
#endif
#ifndef HEAP_FREE_TARGETS
#define HEAP_FREE_TARGETS 128u
#endif

#if defined(__kr216__)
#define HEAP_HEADER 4u
#define HEAP_ALIGNMENT 2u
#elif defined(__kr32__) || defined(__kr232__)
#define HEAP_HEADER 8u
#define HEAP_ALIGNMENT 8u
#else
#error "heap_free_scaling.c runs on kr32, kr216 and kr232"
#endif

#define HOLE_BYTES 16u
#define GUARD_BYTES 32u
#define TARGET_BYTES 32u

static void *holes[HEAP_FREE_HOLES];
static void *guards[HEAP_FREE_HOLES];
static void *targets[HEAP_FREE_TARGETS];

static int is_aligned(void *pointer) {
    return ((unsigned int)pointer & (HEAP_ALIGNMENT - 1u)) == 0u;
}

static int is_empty(const struct heap_info *info) {
    return info->free_blocks == 0u && info->free_bytes == 0u &&
           info->smallest_free == 0u && info->largest_free == 0u &&
           info->average_free == 0u;
}

int main(void) {
    struct heap_info info;
    unsigned int index;
    unsigned int index2;
    if (_heapwalk(&info) != 0 || info.heap_start >= info.heap_limit) {
        return 1;
    }
    const unsigned int empty_top = info.top_bytes;
    const unsigned int aligned_start = info.heap_limit - empty_top;
    if (!is_empty(&info)) {
        return 2;
    }

    // Layout: h0 g0 h1 g1 ... h(N-1) g(N-1) t0 t1 ... t(M-1). Nothing is freed
    // while this runs, so the free list is empty and every block is fresh.
    for (index = 0; index < HEAP_FREE_HOLES; index++) {
        holes[index] = malloc(HOLE_BYTES);
        guards[index] = malloc(GUARD_BYTES);
        if (holes[index] == 0 || guards[index] == 0) {
            return 10;
        }
        if (!is_aligned(holes[index]) || !is_aligned(guards[index])) {
            return 11;
        }
        unsigned char *hole_bytes = (unsigned char *)holes[index];
        unsigned char *guard_bytes = (unsigned char *)guards[index];
        for (index2 = 0; index2 < HOLE_BYTES; index2++) {
            hole_bytes[index2] = (unsigned char)(0x20u + index2);
        }
        for (index2 = 0; index2 < GUARD_BYTES; index2++) {
            guard_bytes[index2] = (unsigned char)(0x80u + index2);
        }
    }
    for (index = 0; index < HEAP_FREE_TARGETS; index++) {
        targets[index] = malloc(TARGET_BYTES);
        if (targets[index] == 0 || !is_aligned(targets[index])) {
            return 12;
        }
        unsigned char *bytes = (unsigned char *)targets[index];
        for (index2 = 0; index2 < TARGET_BYTES; index2++) {
            bytes[index2] = (unsigned char)(0x40u + (index & 0x0Fu));
        }
    }
    // Contiguity: each block follows the previous one by header + payload.
    for (index = 1; index < HEAP_FREE_HOLES; index++) {
        if ((unsigned int)holes[index] - (unsigned int)guards[index - 1u] !=
            GUARD_BYTES + HEAP_HEADER) {
            return 13;
        }
        if ((unsigned int)guards[index] - (unsigned int)holes[index] !=
            HOLE_BYTES + HEAP_HEADER) {
            return 14;
        }
    }
    if ((unsigned int)targets[0] - (unsigned int)guards[HEAP_FREE_HOLES - 1u] !=
        GUARD_BYTES + HEAP_HEADER) {
        return 15;
    }
    for (index = 1; index < HEAP_FREE_TARGETS; index++) {
        if ((unsigned int)targets[index] - (unsigned int)targets[index - 1u] !=
            TARGET_BYTES + HEAP_HEADER) {
            return 16;
        }
    }
    const unsigned int allocated_top =
        empty_top - HEAP_FREE_HOLES * (HOLE_BYTES + GUARD_BYTES + 2u * HEAP_HEADER) -
        HEAP_FREE_TARGETS * (TARGET_BYTES + HEAP_HEADER);
    if (_heapwalk(&info) != 0 || info.top_bytes != allocated_top) {
        return 17;
    }

    // Free the holes highest first: an address-ordered insertion lands at the
    // head each time, so the long free list is built without a search.
    for (index = HEAP_FREE_HOLES; index > 0u; index--) {
        free(holes[index - 1u]);
        holes[index - 1u] = 0;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != HEAP_FREE_HOLES ||
        info.free_bytes != HOLE_BYTES * HEAP_FREE_HOLES ||
        info.smallest_free != HOLE_BYTES || info.largest_free != HOLE_BYTES ||
        info.average_free != HOLE_BYTES || info.top_bytes != allocated_top) {
        return 18;
    }

    // Free the targets highest first. Each is above every hole and its
    // successor is the top cursor (the previously freed target), so coalescing
    // with the top needs no list search or insertion: O(1) per free.
    for (index = HEAP_FREE_TARGETS; index > 0u; index--) {
        unsigned char *bytes = (unsigned char *)targets[index - 1u];
        const unsigned char marker =
            (unsigned char)(0x40u + ((index - 1u) & 0x0Fu));
        for (index2 = 0; index2 < TARGET_BYTES; index2++) {
            if (bytes[index2] != marker) {
                return 19;
            }
        }
        free(targets[index - 1u]);
        targets[index - 1u] = 0;
    }
    const unsigned int merged_top =
        empty_top - HEAP_FREE_HOLES * (HOLE_BYTES + GUARD_BYTES + 2u * HEAP_HEADER);
    if (_heapwalk(&info) != 0 || info.free_blocks != HEAP_FREE_HOLES ||
        info.free_bytes != HOLE_BYTES * HEAP_FREE_HOLES ||
        info.top_bytes != merged_top) {
        return 20;
    }
    // Every guard still holds its original bytes.
    for (index = 0; index < HEAP_FREE_HOLES; index++) {
        unsigned char *bytes = (unsigned char *)guards[index];
        for (index2 = 0; index2 < GUARD_BYTES; index2++) {
            if (bytes[index2] != (unsigned char)(0x80u + index2)) {
                return 21;
            }
        }
    }
    // Freeing the guards in order coalesces each hole pair; the last guard
    // reaches the top cursor and the whole heap returns to the top region.
    for (index = 0; index < HEAP_FREE_HOLES; index++) {
        free(guards[index]);
        guards[index] = 0;
    }
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 22;
    }
    // A fresh allocation lands at the start of the heap again.
    unsigned char *restart = (unsigned char *)malloc(64);
    if (restart == 0 || (unsigned int)restart != aligned_start + HEAP_HEADER) {
        return 23;
    }
    for (index2 = 0; index2 < 64u; index2++) {
        restart[index2] = 0x5Au;
    }
    free(restart);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 24;
    }
    return 42;
}
