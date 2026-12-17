/* The KR232 user-mode heap: the shared family heap over the user image's
 * __heap_start..__heap_end bounds, from a program linked at 0x08000000 and run
 * under the sample kernel with `--user`.
 *
 * The linker places the user heap between the end of the loaded user image and
 * the 64 KiB user stack reservation below the top of user RAM (0x10000000), so
 * the heap is in user RAM (0x08000000..0x0FFFFFFF), never in kernel RAM and
 * never in the reserved user stack band. This fixture checks those bounds and
 * `_heapwalk`, then exercises malloc/free/calloc/realloc: lowest-address reuse,
 * both-side coalescing and top absorption, a 32 MiB allocation deep in user
 * RAM, calloc zeroing through the SYS 6 hypercall, in-place realloc growth,
 * exhaustion refusal, and churn. It prints "user heap ok" and returns 0 when
 * every check holds; the return code names the failed check. The kernel's
 * SYSCALL path serves exit, write and the memory hypercall; no kernel library
 * allocator is involved.
 */
#include <stdlib.h>

#define USER_RAM_LOW 0x08000000u
#define USER_RAM_TOP 0x10000000u
#define USER_STACK_RESERVE 0x10000u
#define USER_STACK_TOP 0x10000000u
#define HEAP_HEADER 8u
#define HEAP_ALIGNMENT 8u

extern char __heap_start[];
extern char __heap_end[];
extern char __stack_top[];
extern char __stack_limit[];
extern int puts_(const char *text);
extern void *memset(void *destination, int value, unsigned int count);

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
    if (_heapwalk(&info) != 0 || _heapwalk(0) != -1) {
        return 1;
    }
    /* Bounds: the heap is the image tail up to the user stack reservation. */
    if (info.heap_start != (unsigned int)__heap_start ||
        info.heap_limit != (unsigned int)__heap_end) {
        return 2;
    }
    if (info.heap_start < USER_RAM_LOW || info.heap_start >= USER_RAM_TOP) {
        return 3;
    }
    if ((info.heap_start & 3u) != 0u) {
        return 4;
    }
    if ((unsigned int)__stack_top != USER_STACK_TOP ||
        (unsigned int)__stack_limit != (unsigned int)__heap_end) {
        return 5;
    }
    if ((unsigned int)__stack_top - (unsigned int)__heap_end !=
        USER_STACK_RESERVE) {
        return 6;
    }
    if ((unsigned int)__heap_end > 0x0FFFFFF0u ||
        (unsigned int)__heap_end >= USER_RAM_TOP) {
        return 7;
    }
    if (info.heap_start >= info.heap_limit) {
        return 8;
    }
    if (info.total_bytes != info.heap_limit - info.heap_start) {
        return 9;
    }
    /* The user heap spans well beyond one page: the image is a few KiB and the
       region runs to the stack reservation. */
    if (info.total_bytes < 1024u * 1024u) {
        return 10;
    }
    const unsigned int aligned_start =
        (info.heap_start + (HEAP_ALIGNMENT - 1u)) & ~(HEAP_ALIGNMENT - 1u);
    const unsigned int empty_top = info.heap_limit - aligned_start;
    if (info.top_bytes != empty_top || !is_empty(&info)) {
        return 11;
    }

    /* Fresh blocks sit after the image, in user RAM, and are adjacent. */
    unsigned char *a = (unsigned char *)malloc(32);
    unsigned char *b = (unsigned char *)malloc(64);
    unsigned char *c = (unsigned char *)malloc(32);
    if (a == 0 || b == 0 || c == 0) {
        return 12;
    }
    if (!is_aligned(a) || !is_aligned(b) || !is_aligned(c)) {
        return 13;
    }
    if ((unsigned int)a != aligned_start + HEAP_HEADER ||
        (unsigned int)b - (unsigned int)a != 32u + HEAP_HEADER ||
        (unsigned int)c - (unsigned int)b != 64u + HEAP_HEADER) {
        return 14;
    }
    if ((unsigned int)a < USER_RAM_LOW ||
        (unsigned int)c + 32u > info.heap_limit) {
        return 15;
    }
    fill(a, 32, 0x11);
    fill(b, 64, 0x22);
    fill(c, 32, 0x33);

    /* Free the middle block and take it back with a matching request: the
       lowest-address fitting block is reused. */
    free(b);
    if (_heapwalk(&info) != 0 || info.free_blocks != 1u ||
        info.free_bytes != 64u || info.top_bytes != empty_top - (128u + 3u * HEAP_HEADER)) {
        return 16;
    }
    unsigned char *reused = (unsigned char *)malloc(64);
    if (reused != b) {
        return 17;
    }
    fill(reused, 64, 0x44);
    if (!holds(a, 32, 0x11) || !holds(c, 32, 0x33)) {
        return 18;
    }
    free(a);
    free(reused);
    free(c);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 19;
    }

    /* A 32 MiB block occupies user RAM deep above the image and below the stack
       reservation; the address must be in user RAM, never kernel RAM. */
    const unsigned int big_bytes = 32u * 1024u * 1024u;
    unsigned char *big = (unsigned char *)malloc(big_bytes);
    if (big == 0 || !is_aligned(big)) {
        return 20;
    }
    if ((unsigned int)big < USER_RAM_LOW ||
        (unsigned int)big + big_bytes > (unsigned int)__heap_end) {
        return 21;
    }
    if ((unsigned int)big + big_bytes > (unsigned int)__stack_limit) {
        return 22;
    }
    /* The endpoints are written through the family memset hypercall (a host
       fill over the SYS 6 path, so a 32 MiB block costs no guest loop) and
       checked with guest loads. */
    memset(big, 0xA5, 64u);
    memset(big + big_bytes - 64u, 0x5A, 64u);
    if (!holds(big, 64, 0xA5) || !holds(big + big_bytes - 64u, 64, 0x5A)) {
        return 23;
    }
    free(big);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 24;
    }

    /* calloc from user mode zeroes through the SYS 6 memory hypercall (above
       the 32-byte byte-loop threshold), and realloc grows a block in place
       when the top region follows it. */
    unsigned char *cleared = (unsigned char *)calloc(256u, 16u);
    if (cleared == 0 || !is_aligned(cleared) || !holds(cleared, 4096u, 0)) {
        return 25;
    }
    fill(cleared, 32, 0x77);
    unsigned char *grown = (unsigned char *)realloc(cleared, 512u);
    if (grown == 0 || grown != cleared || !holds(grown, 32, 0x77)) {
        return 26;
    }
    fill(grown + 32, 480, 0x78);
    unsigned char *shrunk = (unsigned char *)realloc(grown, 64u);
    if (shrunk == 0 || shrunk != grown || !holds(shrunk, 32, 0x77)) {
        return 27;
    }
    free(shrunk);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 28;
    }

    /* Whole-region requests and the unsigned maximum are refused; a failed
       request leaves live blocks intact. */
    unsigned char *live = (unsigned char *)malloc(128);
    if (live == 0) {
        return 29;
    }
    fill(live, 128, 0x99);
    if (malloc(info.total_bytes) != 0 || malloc(~0u) != 0) {
        return 30;
    }
    if (!holds(live, 128, 0x99)) {
        return 31;
    }
    free(live);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 32;
    }

    /* Churn: 96 rounds of 8 slots with mixed sizes, freed in an LCG order, then
       checked and released. Both-side coalescing and top absorption run under
       the kernel's user-mode allocator. */
    void *slots[8];
    unsigned int sizes[8];
    unsigned int index;
    unsigned int slot;
    unsigned int state = 0x1357u;
    for (index = 0; index < 8u; index++) {
        slots[index] = 0;
        sizes[index] = 0u;
    }
    for (index = 0; index < 96u; index++) {
        state = (state * 25173u + 13849u) & 0xFFFFu;
        slot = (state >> 4) & 7u;
        if (slots[slot] != 0) {
            unsigned char *bytes = (unsigned char *)slots[slot];
            const unsigned int size = sizes[slot];
            const unsigned char marker =
                (unsigned char)((slot * 37u + size) & 0xFFu);
            if (!holds(bytes, size, marker)) {
                return 33;
            }
            free(slots[slot]);
            slots[slot] = 0;
            sizes[slot] = 0u;
        } else {
            state = (state * 25173u + 13849u) & 0xFFFFu;
            const unsigned int size = 8u + ((state >> 3) % 16u) * 8u;
            unsigned char *bytes = (unsigned char *)malloc(size);
            if (bytes == 0 || !is_aligned(bytes)) {
                return 34;
            }
            const unsigned char marker =
                (unsigned char)((slot * 37u + size) & 0xFFu);
            fill(bytes, size, marker);
            slots[slot] = bytes;
            sizes[slot] = size;
        }
    }
    for (index = 0; index < 8u; index++) {
        if (slots[index] != 0) {
            unsigned char *bytes = (unsigned char *)slots[index];
            const unsigned int size = sizes[index];
            const unsigned char marker =
                (unsigned char)((index * 37u + size) & 0xFFu);
            if (!holds(bytes, size, marker)) {
                return 35;
            }
            free(slots[index]);
            slots[index] = 0;
        }
    }
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 36;
    }

    puts_("user heap ok");
    return 0;
}
