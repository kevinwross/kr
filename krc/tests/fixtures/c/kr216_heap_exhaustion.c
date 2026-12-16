// A request larger than the 16-bit heap returns null, an exhausted heap
// returns null without losing earlier blocks, and freeing every block makes the
// whole run available again. Returns 42 when every check holds.
#include <stdlib.h>

#define CHUNK 512u
#define MAX_BLOCKS 160

int main(void) {
    // Requests that cannot fit the heap are refused, including the one size
    // whose 2-byte rounding would wrap to zero.
    if (malloc(0xFFFFu) != 0) {
        return 1;
    }
    if (malloc(0xFFFEu) != 0) {
        return 2;
    }

    // Fill the heap with 512-byte blocks until a request fails. 160 blocks
    // would need 82,560 bytes, more than the whole 64 KiB machine, so the loop
    // must stop on null.
    void *blocks[MAX_BLOCKS];
    int count = 0;
    while (count < MAX_BLOCKS) {
        void *block = malloc(CHUNK);
        if (block == 0) {
            break;
        }
        ((unsigned char *)block)[0] = (unsigned char)count;
        ((unsigned char *)block)[CHUNK - 1] = (unsigned char)(count ^ 0xFF);
        blocks[count] = block;
        count++;
    }
    if (count == 0) {
        return 3;
    }
    if (count == MAX_BLOCKS) {
        return 4;
    }

    // The failed request did not disturb any earlier block.
    for (int index = 0; index < count; index++) {
        if (((unsigned char *)blocks[index])[0] != (unsigned char)index) {
            return 5;
        }
        if (((unsigned char *)blocks[index])[CHUNK - 1] !=
            (unsigned char)(index ^ 0xFF)) {
            return 6;
        }
    }

    // Free everything; the same number of blocks can then be allocated again
    // before the heap is exhausted, because the blocks come from the free list.
    for (int index = count - 1; index >= 0; index--) {
        free(blocks[index]);
    }
    int reused = 0;
    while (reused < MAX_BLOCKS) {
        void *block = malloc(CHUNK);
        if (block == 0) {
            break;
        }
        reused++;
    }
    if (reused != count) {
        return 7;
    }
    return 42;
}
