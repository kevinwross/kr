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
 * between the end of the loaded image and the stack reservation. On KR32 and
 * KR232 the linker's __heap_start is 8- and 4-byte aligned respectively, so the
 * bump cursor is aligned up to KRC_HEAP_ALIGNMENT once before the first block;
 * at most four bytes at the start of the KR232 region are padding.
 *
 * Block layout is deliberately small and uniform: every block, allocated or
 * free, starts with `struct heap_header { size, next }` -- four bytes on KR216
 * and eight on KR32/KR232. `size` is the payload length in bytes (rounded up to
 * the alignment). Bit 0 of `size` is the free flag; sizes are always aligned, so
 * the bit is otherwise zero. The `next` word has two meanings:
 *
 *   allocated  the block's physical predecessor, when that predecessor is free
 *              at the block's last update; 0 when the predecessor is allocated
 *              or the block is the first one.
 *   free       the next block on the free list.
 *
 * A free block's first payload word holds the free list's previous pointer. The
 * smallest free payload is one alignment unit (2 bytes on KR216, 8 on KR32 and
 * KR232), which holds that pointer on every target. The free list is therefore
 * a doubly linked, unordered list. Adjacent free blocks never exist: every
 * free operation coalesces with both physical neighbours before it returns.
 *
 * `free` is O(1). It reads the predecessor from the block's `next` word,
 * inspects the physical successor at `header + header_size + size` (a free flag
 * at a known aligned address), unlinks any free successor through its list
 * links, and either merges into the free predecessor (which stays at its list
 * position) or pushes the merged block at the list head. The physical successor
 * is updated in the same step so an allocated block always names a free
 * predecessor exactly. Any merged block that reaches the bump cursor is
 * returned to the top region (`heap_next` moves down) rather than left on the
 * list; the top region has no header and is not on the list.
 *
 * `malloc` keeps the observable first-fit rule: it takes the lowest-address free
 * block large enough for the request, so a sequence allocates from the same
 * addresses as an address-ordered first-fit list. The unordered list makes that
 * a full scan of the free blocks (O(n) in free blocks, the same worst case as
 * first-fit), while the split rule is unchanged: a remainder is only split off
 * when it can hold another header plus one aligned payload, and a whole block
 * keeps its recorded size when the remainder is too small to split. Fresh
 * blocks are carved from the bump cursor; requests and fresh blocks are aligned
 * to KRC_HEAP_ALIGNMENT (a zero-byte request still occupies one alignment unit,
 * so every block has a payload word and never overlaps its neighbour's header).
 *
 * The heap is not compacted: moving a live block would invalidate every pointer
 * the program holds to it, and the runtime cannot rewrite arbitrary pointers in
 * registers, stack frames or memory. The safe alternatives are implemented:
 * coalescing runs on every free, the top region is reclaimed, and `realloc`
 * grows or shrinks a block in place when the adjacent free space (or the top)
 * allows it, avoiding a copy and a fragmentation hole. External fragmentation
 * can still refuse a request that would fit after moving live blocks; that is
 * the documented product limit.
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
#define KRC_HEAP_FREE_BIT ((KRC_HEAP_SIZE_TYPE)1u)
#define KRC_HEAP_SIZE_MASK ((KRC_HEAP_SIZE_TYPE)~(KRC_HEAP_SIZE_TYPE)KRC_HEAP_FREE_BIT)

extern char KRC_HEAP_START_SYMBOL[];
extern char KRC_HEAP_END_SYMBOL[];

struct heap_header {
    KRC_HEAP_SIZE_TYPE size;
    struct heap_header *next;
};

static unsigned char *heap_next;
static struct heap_header *free_head;

/* Payload length without the free flag. */
static KRC_HEAP_SIZE_TYPE heap_block_size(const struct heap_header *header) {
    return header->size & KRC_HEAP_SIZE_MASK;
}

static int heap_block_is_free(const struct heap_header *header) {
    return (header->size & KRC_HEAP_FREE_BIT) != 0u;
}

/* The free-list previous pointer lives in the first payload word. Every free
   payload is at least one alignment unit, which is one pointer on every target. */
static struct heap_header **heap_free_previous(struct heap_header *header) {
    return (struct heap_header **)(header + 1);
}

static void heap_list_unlink(struct heap_header *header) {
    struct heap_header *previous = *heap_free_previous(header);
    struct heap_header *next = header->next;
    if (previous != 0) {
        previous->next = next;
    } else {
        free_head = next;
    }
    if (next != 0) {
        *heap_free_previous(next) = previous;
    }
}

static void heap_list_push(struct heap_header *header) {
    *heap_free_previous(header) = 0;
    header->next = free_head;
    if (free_head != 0) {
        *heap_free_previous(free_head) = header;
    }
    free_head = header;
}

/* Size and link writes go through calls with the value in a fixed frame slot.
   Some backends lower a store of a spilled temporary through a computed address
   into the wrong register pair; a call boundary keeps the record a plain
   word store on every target. */
static void heap_set_size(struct heap_header *header, KRC_HEAP_SIZE_TYPE size) {
    header->size = size;
}

static void heap_mark_free(struct heap_header *header, KRC_HEAP_SIZE_TYPE size) {
    header->size = size | KRC_HEAP_FREE_BIT;
}

/* Record `value` as the allocated block at `address`'s free physical
   predecessor. Kept as a call with a pointer-to-integer boundary so the record
   is a plain word store on every backend. */
static void heap_set_predecessor(KRC_HEAP_SIZE_TYPE address,
                                 struct heap_header *value) {
    struct heap_header *successor = (struct heap_header *)address;
    successor->next = value;
}

void *malloc(KRC_HEAP_SIZE_TYPE size) {
    if (size > KRC_HEAP_MAX_SIZE - (KRC_HEAP_ALIGNMENT - 1u)) {
        return 0;
    }
    KRC_HEAP_SIZE_TYPE request =
        (size + (KRC_HEAP_ALIGNMENT - 1u)) & ~(KRC_HEAP_ALIGNMENT - 1u);
    if (request < (KRC_HEAP_SIZE_TYPE)KRC_HEAP_ALIGNMENT) {
        request = (KRC_HEAP_SIZE_TYPE)KRC_HEAP_ALIGNMENT;
    }

    /* Lowest-address first fit over the unordered free list: the same block an
       address-ordered first-fit list would hand out, and the same split. The
       scan reads the size word directly because it is the hot path. */
    struct heap_header *chosen = 0;
    KRC_HEAP_SIZE_TYPE chosen_address = KRC_HEAP_MAX_SIZE;
    for (struct heap_header *header = free_head; header != 0;
         header = header->next) {
        if ((header->size & KRC_HEAP_SIZE_MASK) >= request) {
            const KRC_HEAP_SIZE_TYPE address = (KRC_HEAP_SIZE_TYPE)header;
            if (address < chosen_address) {
                chosen_address = address;
                chosen = header;
            }
        }
    }
    if (chosen != 0) {
        const KRC_HEAP_SIZE_TYPE full = heap_block_size(chosen);
        const KRC_HEAP_SIZE_TYPE successor_address =
            (KRC_HEAP_SIZE_TYPE)(chosen + 1) + full;
        heap_list_unlink(chosen);
        if (full - request >=
            (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header) + KRC_HEAP_ALIGNMENT) {
            struct heap_header *remainder = (struct heap_header *)(
                (unsigned char *)(chosen + 1) + request);
            const KRC_HEAP_SIZE_TYPE remainder_size =
                full - request - (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header);
            heap_set_size(chosen, request);
            heap_set_predecessor((KRC_HEAP_SIZE_TYPE)chosen, 0);
            heap_mark_free(remainder, remainder_size);
            if (successor_address < (KRC_HEAP_SIZE_TYPE)heap_next) {
                /* The remainder is now free, so the allocated successor names
                   it as its free physical predecessor. */
                heap_list_push(remainder);
                heap_set_predecessor(successor_address, remainder);
            } else {
                /* Defensive: a free block touching the top would already have
                   been absorbed, so the remainder joins the top instead. */
                heap_next = (unsigned char *)remainder;
            }
            return (void *)(chosen + 1);
        }
        /* The remainder is too small to split; the block keeps its full size. */
        heap_set_size(chosen, full);
        heap_set_predecessor((KRC_HEAP_SIZE_TYPE)chosen, 0);
        if (successor_address < (KRC_HEAP_SIZE_TYPE)heap_next) {
            heap_set_predecessor(successor_address, 0);
        }
        return (void *)(chosen + 1);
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
    struct heap_header *header = (struct heap_header *)heap_next;
    heap_set_size(header, request);
    /* The block below the cursor is allocated or absent. */
    heap_set_predecessor((KRC_HEAP_SIZE_TYPE)header, 0);
    heap_next = (unsigned char *)(next +
                                  (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header) +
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
    const KRC_HEAP_SIZE_TYPE heap_start =
        (KRC_HEAP_SIZE_TYPE)KRC_HEAP_START_SYMBOL;
    const KRC_HEAP_SIZE_TYPE heap_limit =
        (KRC_HEAP_SIZE_TYPE)KRC_HEAP_END_SYMBOL;
    /* Refuse pointers outside the heap region or off the allocation grid before
       reading a header, and ignore a block that is already free. A double free
       used to push the same block onto the free list twice, making its next
       link point at itself and corrupting every later allocation. */
    if (address < heap_start || address >= heap_limit ||
        (address % KRC_HEAP_ALIGNMENT) != 0u ||
        address > heap_limit - header_size) {
        return;
    }
    if (heap_block_is_free(header)) {
        return;
    }
    const KRC_HEAP_SIZE_TYPE block_size = heap_block_size(header);
    if (block_size > heap_limit - address - header_size) {
        return;
    }
    const KRC_HEAP_SIZE_TYPE next_limit = (KRC_HEAP_SIZE_TYPE)heap_next;

    /* The predecessor was recorded when it was last changed; verify it is still
       free and immediately before this block before coalescing with it. */
    struct heap_header *previous = header->next;
    if (previous != 0) {
        if (!heap_block_is_free(previous) ||
            (KRC_HEAP_SIZE_TYPE)((unsigned char *)(previous + 1) +
                                 heap_block_size(previous)) != address) {
            previous = 0;
        }
    }
    struct heap_header *successor = 0;
    const KRC_HEAP_SIZE_TYPE successor_address =
        address + header_size + block_size;
    if (successor_address < next_limit) {
        struct heap_header *candidate = (struct heap_header *)successor_address;
        if (heap_block_is_free(candidate)) {
            successor = candidate;
        }
    }

    struct heap_header *merged;
    KRC_HEAP_SIZE_TYPE merged_size;
    if (previous != 0) {
        /* A free predecessor already holds a list position; merging into it
           needs no list insertion. */
        merged = previous;
        merged_size = heap_block_size(previous) + header_size + block_size;
        if (successor != 0) {
            heap_list_unlink(successor);
            merged_size = merged_size + header_size + heap_block_size(successor);
        }
    } else {
        merged = header;
        merged_size = block_size;
        if (successor != 0) {
            heap_list_unlink(successor);
            merged_size = merged_size + header_size + heap_block_size(successor);
        }
    }
    const KRC_HEAP_SIZE_TYPE merged_end =
        (KRC_HEAP_SIZE_TYPE)((unsigned char *)(merged + 1) + merged_size);

    if (previous != 0) {
        if (merged_end == next_limit) {
            /* The merged block reaches the cursor: return it to the top region
               instead of leaving it on the list. */
            heap_list_unlink(merged);
            heap_next = (unsigned char *)merged;
        } else {
            heap_mark_free(merged, merged_size);
            /* The allocated successor now names the free merged block. */
            heap_set_predecessor(merged_end, merged);
        }
    } else {
        heap_mark_free(merged, merged_size);
        if (merged_end == next_limit) {
            heap_next = (unsigned char *)merged;
        } else {
            heap_list_push(merged);
            heap_set_predecessor(merged_end, merged);
        }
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

/* `realloc` keeps the family contract: NULL allocates, a failed request leaves
 * the original intact, `realloc(p, 0)` allocates a non-null zero-size
 * replacement, copies nothing, frees `p`, and returns the replacement. It also
 * uses the adjacent free space in place: grow into the top region or an
 * immediately following free block, and shrink by splitting off a free
 * remainder when one fits. Those paths avoid a move and a new fragmentation
 * hole; when neither fits, the block is reallocated and copied as before.
 * A block's recorded predecessor is preserved across a size change. */
void *realloc(void *pointer, KRC_HEAP_SIZE_TYPE size) {
    if (pointer == 0) {
        return malloc(size);
    }
    if (size > KRC_HEAP_MAX_SIZE - (KRC_HEAP_ALIGNMENT - 1u)) {
        return 0;
    }
    KRC_HEAP_SIZE_TYPE request =
        (size + (KRC_HEAP_ALIGNMENT - 1u)) & ~(KRC_HEAP_ALIGNMENT - 1u);
    if (request < (KRC_HEAP_SIZE_TYPE)KRC_HEAP_ALIGNMENT) {
        request = (KRC_HEAP_SIZE_TYPE)KRC_HEAP_ALIGNMENT;
    }
    struct heap_header *header = (struct heap_header *)pointer - 1;
    const KRC_HEAP_SIZE_TYPE current = heap_block_size(header);
    const KRC_HEAP_SIZE_TYPE header_size =
        (KRC_HEAP_SIZE_TYPE)sizeof(struct heap_header);

    if (size == 0) {
        /* Family shape: the replacement is a distinct non-null block, so the
           old block returns to the heap and the caller gets a fresh pointer. */
        unsigned char *replacement = (unsigned char *)malloc(0);
        if (replacement == 0) {
            return 0;
        }
        free(pointer);
        return replacement;
    }

    if (request <= current) {
        /* Shrink in place only when the remainder can hold a header and one
           aligned payload; otherwise the block keeps its recorded size so the
           physical chain stays contiguous. */
        const KRC_HEAP_SIZE_TYPE remainder = current - request;
        if (remainder >= header_size + KRC_HEAP_ALIGNMENT) {
            struct heap_header *rest = (struct heap_header *)(
                (unsigned char *)(header + 1) + request);
            const KRC_HEAP_SIZE_TYPE rest_end =
                (KRC_HEAP_SIZE_TYPE)((unsigned char *)(header + 1) + current);
            heap_set_size(header, request);
            if (rest_end == (KRC_HEAP_SIZE_TYPE)heap_next) {
                /* The old block was the last one: the remainder joins the top. */
                heap_mark_free(rest, remainder - header_size);
                heap_next = (unsigned char *)rest;
            } else {
                struct heap_header *after = (struct heap_header *)rest_end;
                if (heap_block_is_free(after)) {
                    /* The old block was followed by a free block; the remainder
                       must coalesce with it so no two free blocks are adjacent. */
                    const KRC_HEAP_SIZE_TYPE merged_size =
                        remainder + heap_block_size(after);
                    const KRC_HEAP_SIZE_TYPE merged_end =
                        (KRC_HEAP_SIZE_TYPE)((unsigned char *)(after + 1) +
                                             heap_block_size(after));
                    heap_list_unlink(after);
                    heap_mark_free(rest, merged_size);
                    if (merged_end == (KRC_HEAP_SIZE_TYPE)heap_next) {
                        heap_next = (unsigned char *)rest;
                    } else {
                        heap_set_predecessor(merged_end, rest);
                        heap_list_push(rest);
                    }
                } else {
                    /* The allocated block after the old block names the
                       remainder as its free physical predecessor. */
                    heap_mark_free(rest, remainder - header_size);
                    heap_set_predecessor(rest_end, rest);
                    heap_list_push(rest);
                }
            }
        }
        return pointer;
    }

    /* Grow: first try the adjacent space after this block. */
    const KRC_HEAP_SIZE_TYPE end = (KRC_HEAP_SIZE_TYPE)((unsigned char *)(header + 1) +
                                                        current);
    if (end == (KRC_HEAP_SIZE_TYPE)heap_next) {
        const KRC_HEAP_SIZE_TYPE limit = (KRC_HEAP_SIZE_TYPE)KRC_HEAP_END_SYMBOL;
        const KRC_HEAP_SIZE_TYPE base = (KRC_HEAP_SIZE_TYPE)header;
        if (base <= limit && limit - base >= header_size &&
            request <= limit - base - header_size) {
            heap_set_size(header, request);
            heap_next = (unsigned char *)(header + 1) + request;
            return pointer;
        }
        /* No room at the top; fall through to the copy path. */
    } else {
        struct heap_header *successor = (struct heap_header *)end;
        if (heap_block_is_free(successor)) {
            const KRC_HEAP_SIZE_TYPE merged_size =
                current + header_size + heap_block_size(successor);
            if (merged_size >= request) {
                const KRC_HEAP_SIZE_TYPE merged_end =
                    (KRC_HEAP_SIZE_TYPE)((unsigned char *)(header + 1) +
                                         merged_size);
                heap_list_unlink(successor);
                if (merged_size - request >= header_size + KRC_HEAP_ALIGNMENT) {
                    struct heap_header *rest = (struct heap_header *)(
                        (unsigned char *)(header + 1) + request);
                    heap_set_size(header, request);
                    heap_mark_free(rest, merged_size - request - header_size);
                    heap_list_push(rest);
                    if (merged_end < (KRC_HEAP_SIZE_TYPE)heap_next) {
                        heap_set_predecessor(merged_end, rest);
                    } else {
                        heap_list_unlink(rest);
                        heap_next = (unsigned char *)rest;
                    }
                } else {
                    heap_set_size(header, merged_size);
                    if (merged_end < (KRC_HEAP_SIZE_TYPE)heap_next) {
                        heap_set_predecessor(merged_end, 0);
                    }
                }
                return pointer;
            }
            /* The successor is too small; fall through and copy elsewhere. */
        }
    }

    unsigned char *replacement = (unsigned char *)malloc(size);
    if (replacement == 0) {
        return 0;
    }
    KRC_HEAP_SIZE_TYPE copy = current;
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
 * describe the free list only: `free_bytes` is the sum of the free payload
 * sizes, the extremes are 0 with no free block, and `average_free` is the
 * integer mean, 0 with no free block. The list is unordered (the allocator
 * chooses the lowest-address fit by scanning it), so these are the statistics
 * of the same blocks an address-ordered walk would report; `_heapwalk` does not
 * promise a list order. The top region is tracked separately because a block
 * that coalesces into the bump cursor is returned to the top and leaves the
 * free list: `top_bytes` is the byte count from the bump cursor (or the aligned
 * start before the first allocation) to `heap_limit`. It has no header; a
 * future fresh block consumes a header out of it. `total_bytes` is
 * `heap_limit - heap_start`, or 0 if an overfull image put the limit below the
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
        const unsigned int block = (unsigned int)heap_block_size(header);
        info->free_blocks++;
        info->free_bytes += block;
        if (info->free_blocks == 1 || block < info->smallest_free) {
            info->smallest_free = block;
        }
        if (block > info->largest_free) {
            info->largest_free = block;
        }
    }
    info->average_free =
        info->free_blocks != 0 ? info->free_bytes / info->free_blocks : 0u;
    return 0;
}

#endif
