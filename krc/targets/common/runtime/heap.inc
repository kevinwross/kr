/* The family heap: one implementation for KR32, KR216 and KR232.
 *
 * Every target includes this file once from its C runtime after the common
 * memory functions (memory.inc), because `calloc` calls `memset`. The including
 * runtime chooses the target's parameters before the include:
 *
 *   KRC_HEAP_ALIGNMENT     request alignment: 8 on KR32 and KR232, 2 on KR216
 *   KRC_HEAP_SIZE_TYPE     the size word: unsigned int (32 bits on KR32/KR232,
 *                          16 bits on KR216)
 *   KRC_HEAP_START_SYMBOL  linker symbol naming the first byte past the image
 *                          (__heap_start on every target)
 *   KRC_HEAP_END_SYMBOL    linker symbol naming the top of the heap
 *                          (__heap_end on every target)
 *
 * Bounds come from the linker, not from a fixed address: the heap is the region
 * between the end of the loaded image and the stack limit. On KR32 and KR232
 * the linker's __heap_start is 8- and 4-byte aligned respectively, so the bump
 * cursor is aligned up to KRC_HEAP_ALIGNMENT once before the first block; at
 * most four bytes at the start of the KR232 region are padding.
 *
 * Block layout is deliberately small and uniform: every block, allocated or
 * free, starts with `struct heap_header { size, next }` -- four bytes on KR216
 * and eight on KR32/KR232. `size` is the payload length in bytes (rounded up to
 * the alignment), and `next` links free blocks only. The free list is a single
 * linked list kept in address order; there is no previous pointer, footer or
 * boundary tag. A free block's physical successor is therefore at
 * `(header + 1) + header->size`, and its physical predecessor is found by
 * scanning the free list. `free` is O(n) in the number of free blocks.
 *
 * Allocation is first-fit: a free block that is large enough is split when the
 * remainder can hold another header plus one aligned payload, and the remainder
 * becomes a free block at the split address; otherwise the whole block is used.
 * When no free block fits, a new block is carved from the bump cursor. `free`
 * inserts in address order, coalesces with a physically adjacent free
 * predecessor and successor, and returns a merged block that reaches the bump
 * cursor to the top of the heap. Blocks are not compacted, so external
 * fragmentation can still refuse an allocation that would fit after a move.
 */
#ifndef KRC_HEAP_INC
#define KRC_HEAP_INC

#include <stdlib.h>

#ifndef KRC_HEAP_ALIGNMENT
#error "the including runtime must define KRC_HEAP_ALIGNMENT"
#endif
#ifndef KRC_HEAP_SIZE_TYPE
#error "the including runtime must define KRC_HEAP_SIZE_TYPE"
#endif
#ifndef KRC_HEAP_START_SYMBOL
#define KRC_HEAP_START_SYMBOL __heap_start
#endif
#ifndef KRC_HEAP_END_SYMBOL
#define KRC_HEAP_END_SYMBOL __heap_end
#endif

#define KRC_HEAP_MAX_SIZE ((KRC_HEAP_SIZE_TYPE)~(KRC_HEAP_SIZE_TYPE)0)

extern char KRC_HEAP_START_SYMBOL[];
extern char KRC_HEAP_END_SYMBOL[];

struct heap_header {
    KRC_HEAP_SIZE_TYPE size;
    struct heap_header *next;
};

static unsigned char *heap_next;
static struct heap_header *free_head;

void *malloc(KRC_HEAP_SIZE_TYPE size) {
    if (size > KRC_HEAP_MAX_SIZE - (KRC_HEAP_ALIGNMENT - 1u)) {
        return 0;
    }
    const KRC_HEAP_SIZE_TYPE request =
        (size + (KRC_HEAP_ALIGNMENT - 1u)) & ~(KRC_HEAP_ALIGNMENT - 1u);

    struct heap_header *previous = 0;
    struct heap_header *header = free_head;
    while (header != 0) {
        if (header->size >= request) {
            const KRC_HEAP_SIZE_TYPE remainder = header->size - request;
            if (remainder >= (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header) +
                                 KRC_HEAP_ALIGNMENT) {
                struct heap_header *split = (struct heap_header *)(
                    (unsigned char *)(header + 1) + request);
                split->size =
                    remainder - (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header);
                split->next = header->next;
                if (previous != 0) {
                    previous->next = split;
                } else {
                    free_head = split;
                }
                header->size = request;
            } else {
                if (previous != 0) {
                    previous->next = header->next;
                } else {
                    free_head = header->next;
                }
            }
            return (void *)(header + 1);
        }
        previous = header;
        header = header->next;
    }

    if (heap_next == 0) {
        const KRC_HEAP_SIZE_TYPE start =
            (KRC_HEAP_SIZE_TYPE)KRC_HEAP_START_SYMBOL;
        if (start > KRC_HEAP_MAX_SIZE - (KRC_HEAP_ALIGNMENT - 1u)) {
            return 0;
        }
        heap_next = (unsigned char *)((start + (KRC_HEAP_ALIGNMENT - 1u)) &
                                      ~(KRC_HEAP_ALIGNMENT - 1u));
    }
    const KRC_HEAP_SIZE_TYPE next = (KRC_HEAP_SIZE_TYPE)heap_next;
    const KRC_HEAP_SIZE_TYPE limit = (KRC_HEAP_SIZE_TYPE)KRC_HEAP_END_SYMBOL;
    if (next == 0 || next >= limit ||
        limit - next < (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header)) {
        return 0;
    }
    if (request >
        limit - next - (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header)) {
        return 0;
    }
    header = (struct heap_header *)heap_next;
    header->size = request;
    header->next = 0;
    heap_next =
        (unsigned char *)(next + (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header) +
                          request);
    return (void *)(header + 1);
}

void free(void *pointer) {
    if (pointer == 0) {
        return;
    }
    struct heap_header *header = (struct heap_header *)pointer - 1;
    const KRC_HEAP_SIZE_TYPE address = (KRC_HEAP_SIZE_TYPE)header;
    const KRC_HEAP_SIZE_TYPE header_size =
        (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header);

    /* Find the insertion point in the address-ordered free list. `previous` is
       the last free block below the target; `before` is the block before it,
       which is needed to unlink `previous` if it merges and reaches the top. */
    struct heap_header *before = 0;
    struct heap_header *previous = 0;
    struct heap_header *current = free_head;
    while (current != 0 && (KRC_HEAP_SIZE_TYPE)current < address) {
        before = previous;
        previous = current;
        current = current->next;
    }

    struct heap_header *merged;
    struct heap_header *link_before;
    if (previous != 0 &&
        (KRC_HEAP_SIZE_TYPE)(previous + 1) + previous->size == address) {
        /* The physical predecessor is free: absorb the block into it. Its
           `next` already points at `current`, the first free block above. */
        merged = previous;
        merged->size = merged->size + header_size + header->size;
        link_before = before;
    } else {
        merged = header;
        merged->next = current;
        link_before = previous;
    }
    if (current != 0 &&
        (KRC_HEAP_SIZE_TYPE)(merged + 1) + merged->size ==
            (KRC_HEAP_SIZE_TYPE)current) {
        /* The physical successor is free: absorb it too. */
        merged->size = merged->size + header_size + current->size;
        merged->next = current->next;
    }
    if (link_before != 0) {
        link_before->next = merged;
    } else {
        free_head = merged;
    }

    /* A merged block that reaches the bump cursor is returned to the top of the
       heap instead of staying on the free list; the next fresh allocation
       reuses the space from its start. */
    if ((KRC_HEAP_SIZE_TYPE)(merged + 1) + merged->size ==
        (KRC_HEAP_SIZE_TYPE)heap_next) {
        if (link_before != 0) {
            link_before->next = merged->next;
        } else {
            free_head = merged->next;
        }
        heap_next = (unsigned char *)merged;
    }
}

void *calloc(KRC_HEAP_SIZE_TYPE count, KRC_HEAP_SIZE_TYPE size) {
    /* unsigned int is 16 bits on KR216 and 32 on KR32/KR232, so the product
       can wrap; refuse a request whose byte count would not fit the size
       word rather than silently allocating the wrapped count. */
    if (count != 0 && size > KRC_HEAP_MAX_SIZE / count) {
        return 0;
    }
    const KRC_HEAP_SIZE_TYPE total = count * size;
    unsigned char *result = (unsigned char *)malloc(total);
    if (result == 0) {
        return 0;
    }
    /* Large clears go through the family memset hypercall; small ones keep the
       byte loop so the call overhead is not paid for a few bytes. */
    if (total > 32u) {
        memset(result, 0, total);
    } else {
        for (KRC_HEAP_SIZE_TYPE index = 0; index < total; index++) {
            result[index] = 0;
        }
    }
    return result;
}

/* The family shape: allocate a replacement, copy the bytes the old block owns
 * (up to the new request), free the old block, and return the replacement. The
 * original stays allocated and intact when the allocation fails. `realloc(p, 0)`
 * therefore allocates a zero-size block, copies nothing, frees `p`, and returns
 * the new non-null pointer. */
void *realloc(void *pointer, KRC_HEAP_SIZE_TYPE size) {
    if (pointer == 0) {
        return malloc(size);
    }
    struct heap_header *header = (struct heap_header *)pointer - 1;
    unsigned char *replacement = (unsigned char *)malloc(size);
    if (replacement == 0) {
        return 0;
    }
    KRC_HEAP_SIZE_TYPE copy = header->size;
    if (copy > size) {
        copy = size;
    }
    for (KRC_HEAP_SIZE_TYPE index = 0; index < copy; index++) {
        replacement[index] = ((unsigned char *)pointer)[index];
    }
    free(pointer);
    return replacement;
}

/* Report the heap region, the free list and the unallocated top region. Returns
 * 0 on success and -1 for a null pointer.
 *
 * `free_blocks`/`free_bytes`/`smallest_free`/`largest_free`/`average_free`
 * describe the address-ordered free list only: `free_bytes` is the sum of the
 * free payload sizes, the extremes are 0 with no free block, and `average_free`
 * is the integer mean, 0 with no free block. The top region is tracked
 * separately because a block that coalesces into the bump cursor is returned to
 * the top and leaves the free list: `top_bytes` is the byte count from the bump
 * cursor (or the aligned start before the first allocation) to `heap_limit`. It
 * has no header; a future fresh block consumes a header out of it. `total_bytes`
 * is `heap_limit - heap_start`, or 0 if an overfull image put the limit below the
 * start; on KR232 `heap_start` is only 4-byte aligned, so up to four bytes
 * between `heap_start` and the first block are padding and the empty-heap
 * `top_bytes` can be up to four less than `total_bytes`.
 *
 * This is a diagnostic view: the free list is walked and nothing is validated. */
int _heapwalk(struct heap_info *info) {
    if (info == 0) {
        return -1;
    }
    const KRC_HEAP_SIZE_TYPE start = (KRC_HEAP_SIZE_TYPE)KRC_HEAP_START_SYMBOL;
    const KRC_HEAP_SIZE_TYPE limit = (KRC_HEAP_SIZE_TYPE)KRC_HEAP_END_SYMBOL;
    info->heap_start = (unsigned int)start;
    info->heap_limit = (unsigned int)limit;
    info->total_bytes = limit > start ? (unsigned int)(limit - start) : 0u;

    KRC_HEAP_SIZE_TYPE top;
    if (heap_next != 0) {
        top = (KRC_HEAP_SIZE_TYPE)heap_next;
    } else if (start > KRC_HEAP_MAX_SIZE - (KRC_HEAP_ALIGNMENT - 1u)) {
        top = limit;
    } else {
        top = (start + (KRC_HEAP_ALIGNMENT - 1u)) & ~(KRC_HEAP_ALIGNMENT - 1u);
    }
    info->top_bytes = limit > top ? (unsigned int)(limit - top) : 0u;

    info->free_blocks = 0;
    info->free_bytes = 0;
    info->smallest_free = 0;
    info->largest_free = 0;
    for (struct heap_header *header = free_head; header != 0;
         header = header->next) {
        info->free_blocks++;
        info->free_bytes += (unsigned int)header->size;
        if (info->free_blocks == 1 || header->size < info->smallest_free) {
            info->smallest_free = (unsigned int)header->size;
        }
        if (header->size > info->largest_free) {
            info->largest_free = (unsigned int)header->size;
        }
    }
    info->average_free =
        info->free_blocks != 0 ? info->free_bytes / info->free_blocks : 0u;
    return 0;
}

#endif
