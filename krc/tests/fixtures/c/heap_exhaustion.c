// Exhaustion and fit on the shared family heap.
//
// Requests that cannot fit the region are refused without wrapping: a request
// covering `total_bytes` (headers included) cannot succeed, and a calloc product
// covering it is refused too. A failed request leaves earlier blocks intact.
// On the 64 KiB KR216 machine the heap is filled with 256-byte blocks until the
// allocator refuses, then freed and re-allocated in the same count; on KR32 and
// KR232 a one-megabyte block proves the large-heap fit. Every target also
// allocates the largest block that leaves a small margin. Returns 42 when every
// check holds.
#include <stdlib.h>

#if defined(__kr216__)
#define HEAP_HEADER 4u
#define HEAP_ALIGNMENT 2u
#define CHUNK 256u
#define MAX_BLOCKS 256
#elif defined(__kr32__) || defined(__kr232__)
#define HEAP_HEADER 8u
#define HEAP_ALIGNMENT 8u
#else
#error "heap_exhaustion.c runs on kr32, kr216 and kr232"
#endif

static int is_empty(const struct heap_info *info) {
    return info->free_blocks == 0u && info->free_bytes == 0u &&
           info->smallest_free == 0u && info->largest_free == 0u &&
           info->average_free == 0u;
}

int main(void) {
    struct heap_info info;
    if (_heapwalk(&info) != 0 || info.total_bytes == 0u) {
        return 1;
    }
    const unsigned int total_bytes = info.total_bytes;
    const unsigned int empty_top = info.top_bytes;
    if (total_bytes <= 4096u) {
        return 2;
    }

    // Whole-region requests cannot fit because every fresh block needs a header
    // in addition to its payload. A request whose rounding would wrap the size
    // word is refused by the guard before the bounds check.
    if (malloc(total_bytes) != 0) {
        return 10;
    }
    if (malloc(total_bytes - HEAP_HEADER + 1u) != 0) {
        return 11;
    }
    if (calloc(total_bytes, 1u) != 0) {
        return 12;
    }
#if defined(__kr216__)
    if (malloc(0xFFFFu) != 0 || malloc(0xFFFEu) != 0) {
        return 17;
    }
#else
    if (malloc(0xFFFFFFFFu) != 0 || malloc(0xFFFFFFF9u) != 0 ||
        malloc(0xFFFFFFF8u) != 0) {
        return 17;
    }
#endif

    // A refused request does not disturb the blocks already handed out.
    unsigned char *live = (unsigned char *)malloc(64);
    if (live == 0) {
        return 13;
    }
    unsigned int index;
    for (index = 0; index < 64u; index++) {
        live[index] = (unsigned char)(0x30u + index);
    }
    if (malloc(total_bytes) != 0 || calloc(total_bytes, 1u) != 0) {
        return 14;
    }
    for (index = 0; index < 64u; index++) {
        if (live[index] != (unsigned char)(0x30u + index)) {
            return 15;
        }
    }
    free(live);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 16;
    }

#if defined(__kr216__)
    // Fill the 64 KiB heap with 256-byte blocks until it refuses. 256 blocks of
    // 256 bytes plus headers cannot fit the machine, so the loop must stop on
    // null before the table is full.
    void *blocks[MAX_BLOCKS];
    int count = 0;
    while (count < MAX_BLOCKS) {
        unsigned char *block = (unsigned char *)malloc(CHUNK);
        if (block == 0) {
            break;
        }
        block[0] = (unsigned char)count;
        block[CHUNK - 1u] = (unsigned char)(count ^ 0xFF);
        blocks[count] = block;
        count++;
    }
    if (count == 0 || count == MAX_BLOCKS) {
        return 20;
    }
    for (int block_index = 0; block_index < count; block_index++) {
        if (((unsigned char *)blocks[block_index])[0] !=
            (unsigned char)block_index) {
            return 21;
        }
        if (((unsigned char *)blocks[block_index])[CHUNK - 1u] !=
            (unsigned char)(block_index ^ 0xFF)) {
            return 22;
        }
    }
    // Free everything in reverse; the merged run returns to the top cursor, so
    // the same count of blocks fits again from the start of the heap.
    for (int block_index = count - 1; block_index >= 0; block_index--) {
        free(blocks[block_index]);
    }
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 23;
    }
    int reused = 0;
    while (reused < MAX_BLOCKS) {
        unsigned char *block = (unsigned char *)malloc(CHUNK);
        if (block == 0) {
            break;
        }
        block[0] = (unsigned char)(reused ^ 0x5A);
        block[CHUNK - 1u] = (unsigned char)reused;
        blocks[reused] = block;
        reused++;
    }
    if (reused != count) {
        return 24;
    }
    for (int block_index = 0; block_index < reused; block_index++) {
        if (((unsigned char *)blocks[block_index])[0] !=
            (unsigned char)(block_index ^ 0x5A)) {
            return 25;
        }
        if (((unsigned char *)blocks[block_index])[CHUNK - 1u] !=
            (unsigned char)block_index) {
            return 26;
        }
    }
    for (int block_index = reused - 1; block_index >= 0; block_index--) {
        free(blocks[block_index]);
    }
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 27;
    }
    // Largest single block that leaves a 4 KiB margin: fit on the 64 KiB heap.
    const unsigned int big_request = total_bytes - 4096u;
    unsigned char *big = (unsigned char *)malloc(big_request);
    if (big == 0 || ((unsigned int)big & (HEAP_ALIGNMENT - 1u)) != 0u) {
        return 28;
    }
    big[0] = 0x5Au;
    big[big_request - 1u] = 0xA5u;
    if (big[0] != 0x5Au || big[big_request - 1u] != 0xA5u) {
        return 29;
    }
    free(big);
#else
    // A one-megabyte block fits the 128 MiB heap.
    const unsigned int big_request = 1024u * 1024u;
    unsigned char *big = (unsigned char *)malloc(big_request);
    if (big == 0 || ((unsigned int)big & (HEAP_ALIGNMENT - 1u)) != 0u) {
        return 30;
    }
    big[0] = 0x5Au;
    big[big_request - 1u] = 0xA5u;
    if (big[0] != 0x5Au || big[big_request - 1u] != 0xA5u) {
        return 31;
    }
    free(big);
#endif

    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 32;
    }
    return 42;
}
