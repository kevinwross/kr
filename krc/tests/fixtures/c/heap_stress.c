// Stress for the shared family heap: alloc/free churn over a slot table, then
// an adversarial free pattern with a long free list.
//
// The slot churn mixes sizes (including requests that round up) and frees in
// LCG order, so splits, both-side coalescing and top absorption run repeatedly;
// every live block is verified before it is freed and again at the end. The
// second part builds 128 non-adjacent free holes, then repeatedly frees a block
// whose neighbours are allocated and that sits above every hole: an allocator
// that searches the free list for the insertion point pays O(holes) per free,
// while this heap's physical-predecessor links and free flag make it O(1). The
// pattern also checks that the holes survive every round and that freeing the
// guards merges everything back into the top region. Returns 42 on success.
//
// HEAP_STRESS_HOLES and HEAP_STRESS_ROUNDS may be raised with -D for a
// measurement build; the defaults keep the fixture small on the 64 KiB KR216
// heap.
#include <stdlib.h>

#ifndef HEAP_STRESS_HOLES
#define HEAP_STRESS_HOLES 128u
#endif
#ifndef HEAP_STRESS_ROUNDS
#define HEAP_STRESS_ROUNDS 128u
#endif

#if defined(__kr216__)
#define HEAP_HEADER 4u
#define HEAP_ALIGNMENT 2u
#elif defined(__kr32__) || defined(__kr232__)
#define HEAP_HEADER 8u
#define HEAP_ALIGNMENT 8u
#else
#error "heap_stress.c runs on kr32, kr216 and kr232"
#endif

#define SLOTS 32

static void *holes[HEAP_STRESS_HOLES];
static void *guards[HEAP_STRESS_HOLES];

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

    // --- 600-round churn over 32 slots of 1..185 request bytes --------------
    void *slots[SLOTS];
    unsigned int slot_sizes[SLOTS];
    for (index = 0; index < SLOTS; index++) {
        slots[index] = 0;
        slot_sizes[index] = 0u;
    }
    unsigned int state = 0x2468u;
    for (index = 0; index < 600u; index++) {
        state = (state * 25173u + 13849u) & 0xFFFFu;
        const unsigned int slot = (state >> 4) % SLOTS;
        if (slots[slot] != 0) {
            unsigned char *bytes = (unsigned char *)slots[slot];
            const unsigned int size = slot_sizes[slot];
            const unsigned char marker =
                (unsigned char)((slot * 37u + size) & 0xFFu);
            if (!is_aligned(slots[slot]) || !holds(bytes, size, marker)) {
                return 10;
            }
            free(slots[slot]);
            slots[slot] = 0;
            slot_sizes[slot] = 0u;
        } else {
            state = (state * 25173u + 13849u) & 0xFFFFu;
            const unsigned int size = 1u + ((state >> 3) % 24u) * 8u;
            unsigned char *bytes = (unsigned char *)malloc(size);
            if (bytes == 0 || !is_aligned(bytes)) {
                return 11;
            }
            const unsigned char marker =
                (unsigned char)((slot * 37u + size) & 0xFFu);
            for (index2 = 0; index2 < size; index2++) {
                bytes[index2] = marker;
            }
            slots[slot] = bytes;
            slot_sizes[slot] = size;
        }
    }
    for (index = 0; index < SLOTS; index++) {
        if (slots[index] != 0) {
            unsigned char *bytes = (unsigned char *)slots[index];
            const unsigned int size = slot_sizes[index];
            const unsigned char marker =
                (unsigned char)((index * 37u + size) & 0xFFu);
            if (!holds(bytes, size, marker)) {
                return 12;
            }
            free(slots[index]);
            slots[index] = 0;
        }
    }
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 13;
    }

    // --- long free list: 128 non-adjacent 16-byte holes, then 128 frees -----
    for (index = 0; index < HEAP_STRESS_HOLES; index++) {
        holes[index] = malloc(16);
        guards[index] = malloc(16);
        if (holes[index] == 0 || guards[index] == 0) {
            return 20;
        }
        if (!is_aligned(holes[index]) || !is_aligned(guards[index])) {
            return 21;
        }
    }
    // The pairs are contiguous: each block occupies 16 + header bytes.
    for (index = 1; index < HEAP_STRESS_HOLES; index++) {
        if ((unsigned int)holes[index] - (unsigned int)guards[index - 1u] !=
            16u + HEAP_HEADER) {
            return 22;
        }
        if ((unsigned int)guards[index] - (unsigned int)holes[index] !=
            16u + HEAP_HEADER) {
            return 23;
        }
    }
    for (index = 0; index < HEAP_STRESS_HOLES; index++) {
        unsigned char *hole_bytes = (unsigned char *)holes[index];
        unsigned char *guard_bytes = (unsigned char *)guards[index];
        for (index2 = 0; index2 < 16u; index2++) {
            hole_bytes[index2] = (unsigned char)(0x40u + index2);
            guard_bytes[index2] = (unsigned char)(0x80u + index2);
        }
    }
    // Free every hole: the free list holds HEAP_STRESS_HOLES 16-byte blocks.
    for (index = 0; index < HEAP_STRESS_HOLES; index++) {
        free(holes[index]);
        holes[index] = 0;
    }
    if (_heapwalk(&info) != 0 || info.free_blocks != HEAP_STRESS_HOLES ||
        info.free_bytes != 16u * HEAP_STRESS_HOLES ||
        info.smallest_free != 16u || info.largest_free != 16u ||
        info.average_free != 16u) {
        return 24;
    }
    const unsigned int holes_top = info.top_bytes;
    // Each round allocates a 32-byte block (too large for a 16-byte hole, so it
    // is carved from the top above every hole), allocates a guard after it, and
    // frees the 32-byte block while both neighbours are allocated. The block is
    // above every hole, so an insertion-point search would walk the whole list;
    // the free must also leave the holes untouched.
    for (index = 0; index < HEAP_STRESS_ROUNDS; index++) {
        unsigned char *target = (unsigned char *)malloc(32);
        unsigned char *tail = (unsigned char *)malloc(16);
        if (target == 0 || tail == 0 || !is_aligned(target) ||
            !is_aligned(tail)) {
            return 25;
        }
        const unsigned char target_marker =
            (unsigned char)(0x60u + (index & 0x0Fu));
        for (index2 = 0; index2 < 32u; index2++) {
            target[index2] = target_marker;
        }
        for (index2 = 0; index2 < 16u; index2++) {
            tail[index2] = 0x55;
        }
        if (!holds(target, 32, target_marker)) {
            return 26;
        }
        free(target);
        if (!holds(tail, 16, 0x55u)) {
            return 27;
        }
        free(tail);
        if (_heapwalk(&info) != 0 || info.free_blocks != HEAP_STRESS_HOLES ||
            info.free_bytes != 16u * HEAP_STRESS_HOLES ||
            info.top_bytes != holes_top) {
            return 28;
        }
    }
    // The holes and guards still hold their original bytes.
    for (index = 0; index < HEAP_STRESS_HOLES; index++) {
        unsigned char *guard_bytes = (unsigned char *)guards[index];
        for (index2 = 0; index2 < 16u; index2++) {
            if (guard_bytes[index2] != (unsigned char)(0x80u + index2)) {
                return 29;
            }
        }
    }
    // Freeing the guards in order coalesces every hole pair; the last guard
    // reaches the top cursor, so the whole heap returns to the top region.
    for (index = 0; index < HEAP_STRESS_HOLES; index++) {
        free(guards[index]);
        guards[index] = 0;
    }
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 30;
    }
    // One last allocation from the restored top lands at the start of the heap.
    unsigned char *restart = (unsigned char *)malloc(64);
    if (restart == 0 || (unsigned int)restart != aligned_start + HEAP_HEADER) {
        return 31;
    }
    for (index2 = 0; index2 < 64u; index2++) {
        restart[index2] = 0x5Au;
    }
    if (!holds(restart, 64, 0x5Au)) {
        return 33;
    }
    free(restart);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 32;
    }
    return 42;
}
