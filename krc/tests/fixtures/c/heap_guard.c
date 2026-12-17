// The heap/stack guard band on KR32, KR216 and KR232.
//
// The linker reserves a stack region below the stack top and ends the heap at
// its limit (`__heap_end == __stack_limit`), so the bump cursor can never reach
// the stack reservation. On KR232 the kernel stack grows down from the reset SP
// at 0x08000000 into kernel RAM: the 64 KiB below it is the kernel stack
// reservation and the heap stops at 0x07FF0000. On KR32 the stack sits above
// 0x08000000 and the heap ends at 0x08000000; on KR216 the 4 KiB stack is
// 0xE000..0xF000. This fixture checks the linker bounds, that the stack band is
// the whole distance from `__heap_end` to `__stack_top`, and that filling the
// heap to its limit cannot cross `__heap_end` or allocate into the band.
// Returns 42 when every check holds.
#include <stdlib.h>

#if defined(__kr216__)
#define HEAP_HEADER 4u
#define HEAP_ALIGNMENT 2u
#define STACK_RESERVE 0x1000u
#define STACK_TOP 0xF000u
#elif defined(__kr32__)
#define HEAP_HEADER 8u
#define HEAP_ALIGNMENT 8u
#define STACK_RESERVE 0x10000u
#define STACK_TOP 0x08010000u
#elif defined(__kr232__)
#define HEAP_HEADER 8u
#define HEAP_ALIGNMENT 8u
#define STACK_RESERVE 0x10000u
#define STACK_TOP 0x08000000u
#else
#error "heap_guard.c runs on kr32, kr216 and kr232"
#endif

extern char __heap_start[];
extern char __heap_end[];
extern char __stack_top[];
extern char __stack_limit[];

static int is_empty(const struct heap_info *info) {
    return info->free_blocks == 0u && info->free_bytes == 0u &&
           info->smallest_free == 0u && info->largest_free == 0u &&
           info->average_free == 0u;
}

int main(void) {
    struct heap_info info;
    if (_heapwalk(&info) != 0) {
        return 1;
    }
    /* The heap ends at the stack limit and the region above that is exactly the
       stack reservation, with the stack top the linker's value. */
    if (info.heap_start != (unsigned int)__heap_start ||
        info.heap_limit != (unsigned int)__heap_end) {
        return 2;
    }
    if (info.heap_limit != (unsigned int)__stack_limit) {
        return 3;
    }
    if ((unsigned int)__stack_top != STACK_TOP) {
        return 4;
    }
    if ((unsigned int)__stack_top - (unsigned int)__stack_limit != STACK_RESERVE) {
        return 5;
    }
    if ((unsigned int)__stack_top - (unsigned int)__heap_end != STACK_RESERVE) {
        return 6;
    }
    if (info.heap_start >= info.heap_limit) {
        return 7;
    }
    if (info.total_bytes != info.heap_limit - info.heap_start) {
        return 8;
    }
    /* On KR232 the stack top is the reset SP of the kernel, so the heap's last
       byte is 64 KiB below it; nothing in the heap may reach into that band. */
#if defined(__kr232__)
    if ((unsigned int)__stack_top != 0x08000000u) {
        return 9;
    }
    if (info.heap_limit + STACK_RESERVE != 0x08000000u) {
        return 10;
    }
#endif

    const unsigned int aligned_start =
        (info.heap_start + (HEAP_ALIGNMENT - 1u)) & ~(HEAP_ALIGNMENT - 1u);
    const unsigned int empty_top =
        info.heap_limit > aligned_start ? info.heap_limit - aligned_start : 0u;
    if (info.top_bytes != empty_top || !is_empty(&info)) {
        return 11;
    }
    if (empty_top <= HEAP_HEADER + 2u * HEAP_ALIGNMENT) {
        return 12;
    }

    /* A request covering the heap cannot fit (a fresh block needs a header), and
       the unsigned size word's maximum is refused by the rounding guard. */
    if (malloc(info.total_bytes) != 0) {
        return 13;
    }
    if (malloc(~0u) != 0) {
        return 14;
    }

    /* Fill the heap to its limit: the largest aligned request that still leaves
       a header in the top region. It must succeed, end at or below __heap_end,
       and leave less than a header plus one aligned payload so no further block
       can be carved. The last byte of the heap is below the stack limit, so the
       stack band is untouched. */
    unsigned int request = empty_top - HEAP_HEADER;
    request &= ~(HEAP_ALIGNMENT - 1u);
    if (request < HEAP_ALIGNMENT) {
        return 15;
    }
    unsigned char *big = (unsigned char *)malloc(request);
    if (big == 0) {
        return 16;
    }
    if (((unsigned int)big & (HEAP_ALIGNMENT - 1u)) != 0u) {
        return 17;
    }
    if ((unsigned int)big != aligned_start + HEAP_HEADER) {
        return 18;
    }
    const unsigned int big_end = (unsigned int)big + request;
    if (big_end > info.heap_limit) {
        return 19;
    }
    if (big_end > (unsigned int)__stack_limit) {
        return 20;
    }
    if (info.heap_limit - big_end >= HEAP_ALIGNMENT) {
        return 21;
    }
    /* The payload reaches right up to the limit: the first and last 64 bytes
       are writable and the last byte is the byte before __heap_end, never a
       stack byte. Only the ends are written so the test stays cheap when the
       heap is large. */
    for (unsigned int index = 0; index < 64u; index++) {
        big[index] = 0x5Au;
        big[request - 1u - index] = 0xA5u;
    }
    if (big[0] != 0x5Au || big[request - 1u] != 0xA5u) {
        return 22;
    }
    struct heap_info full;
    if (_heapwalk(&full) != 0) {
        return 23;
    }
    if (full.free_blocks != 0u || full.free_bytes != 0u) {
        return 24;
    }
    if (full.top_bytes != info.heap_limit - big_end) {
        return 25;
    }
    if (full.top_bytes >= HEAP_HEADER + HEAP_ALIGNMENT) {
        return 26;
    }
    if (full.heap_limit != info.heap_limit) {
        return 27;
    }
    /* With less than a header plus one aligned payload left in the top region,
       the next fresh block is refused rather than crossing the stack band. */
    if (malloc(HEAP_ALIGNMENT) != 0) {
        return 28;
    }
    if (malloc(0x100u) != 0) {
        return 29;
    }
    for (unsigned int index = 0; index < 64u; index++) {
        if (big[index] != 0x5Au || big[request - 1u - index] != 0xA5u) {
            return 30;
        }
    }
    free(big);
    if (_heapwalk(&info) != 0 || !is_empty(&info) ||
        info.top_bytes != empty_top) {
        return 31;
    }
    return 42;
}
