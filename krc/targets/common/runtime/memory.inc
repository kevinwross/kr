/* The family libc memory shape shared by every KR target.
 *
 * This file is included by each target's libc once. The three standard
 * functions build the same six-word request and make one host hypercall; the
 * host performs the move or fill with its optimized host libc. A target
 * supplies only the __krc_memory_request trampoline.
 *
 * The block fields are `unsigned int`, so a 32-bit target gets 32-bit words and
 * kr216 gets 16-bit words; the host validates the exact byte length. Operation
 * values and arguments are otherwise identical on every machine.
 */

#ifndef KRC_COMMON_MEMORY_INC
#define KRC_COMMON_MEMORY_INC

#define KRC_MEMORY_COPY 0u
#define KRC_MEMORY_MOVE 1u
#define KRC_MEMORY_FILL 2u

struct krc_memory_block {
    unsigned int operation;
    unsigned int destination;
    unsigned int source;
    unsigned int count;
    unsigned int value;
    unsigned int element_size;
};

/* Guest targets address the whole block with unsigned int words. A host-side
 * test that compiles this file natively may override the narrowing to pass a
 * pointer through an integer of pointer width first. */
#ifndef KRC_MEMORY_ADDRESS
#define KRC_MEMORY_ADDRESS(pointer) ((unsigned int)(pointer))
#endif

/* SYS 6: R0/R2 = block address, R1/R3 = byte length (target dependent),
 * result R0/R2 = byte count or a negative status. */
int __krc_memory_request(const struct krc_memory_block *block, unsigned int length);

/* The host hypercall is an optimization, not the only implementation: a
 * refused request (negative status) used to be discarded, leaving the caller
 * with stale destination bytes -- calloc in particular relies on memset
 * zeroing its block. Fall back to plain byte loops when the host refuses, so
 * a valid guest range always has the C semantics; the status itself is still
 * not visible through memcpy's return type. */
static void krc_memory_fallback_copy(unsigned char *to,
                                     const unsigned char *from,
                                     unsigned int count) {
    for (unsigned int index = 0; index < count; index++) {
        to[index] = from[index];
    }
}

static void krc_memory_fallback_move(unsigned char *to,
                                     const unsigned char *from,
                                     unsigned int count) {
    if (to == from || count == 0) {
        return;
    }
    if (to < from) {
        for (unsigned int index = 0; index < count; index++) {
            to[index] = from[index];
        }
    } else {
        for (unsigned int index = count; index > 0; index--) {
            to[index - 1] = from[index - 1];
        }
    }
}

static void krc_memory_fallback_fill(unsigned char *to, unsigned char value,
                                     unsigned int count) {
    for (unsigned int index = 0; index < count; index++) {
        to[index] = value;
    }
}

void *memcpy(void *destination, const void *source, unsigned int count) {
    struct krc_memory_block block;
    block.operation = KRC_MEMORY_COPY;
    block.destination = KRC_MEMORY_ADDRESS(destination);
    block.source = KRC_MEMORY_ADDRESS(source);
    block.count = count;
    block.value = 0;
    block.element_size = 1;
    if (__krc_memory_request(&block, (unsigned int)sizeof block) < 0) {
        krc_memory_fallback_copy((unsigned char *)destination,
                                 (const unsigned char *)source, count);
    }
    return destination;
}

void *memmove(void *destination, const void *source, unsigned int count) {
    struct krc_memory_block block;
    block.operation = KRC_MEMORY_MOVE;
    block.destination = KRC_MEMORY_ADDRESS(destination);
    block.source = KRC_MEMORY_ADDRESS(source);
    block.count = count;
    block.value = 0;
    block.element_size = 1;
    if (__krc_memory_request(&block, (unsigned int)sizeof block) < 0) {
        krc_memory_fallback_move((unsigned char *)destination,
                                 (const unsigned char *)source, count);
    }
    return destination;
}

void *memset(void *destination, int value, unsigned int count) {
    struct krc_memory_block block;
    block.operation = KRC_MEMORY_FILL;
    block.destination = KRC_MEMORY_ADDRESS(destination);
    block.source = 0;
    block.count = count;
    block.value = (unsigned int)(unsigned char)value;
    block.element_size = 1;
    if (__krc_memory_request(&block, (unsigned int)sizeof block) < 0) {
        krc_memory_fallback_fill((unsigned char *)destination,
                                 (unsigned char)value, count);
    }
    return destination;
}

#endif
