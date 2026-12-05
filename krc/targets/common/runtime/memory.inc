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

/* SYS 6: R0/R2 = block address, R1/R3 = byte length (target dependent),
 * result R0/R2 = byte count or a negative status. */
int __krc_memory_request(const struct krc_memory_block *block, unsigned int length);

void *memcpy(void *destination, const void *source, unsigned int count) {
    struct krc_memory_block block;
    block.operation = KRC_MEMORY_COPY;
    block.destination = (unsigned int)destination;
    block.source = (unsigned int)source;
    block.count = count;
    block.value = 0;
    block.element_size = 1;
    (void)__krc_memory_request(&block, (unsigned int)sizeof block);
    return destination;
}

void *memmove(void *destination, const void *source, unsigned int count) {
    struct krc_memory_block block;
    block.operation = KRC_MEMORY_MOVE;
    block.destination = (unsigned int)destination;
    block.source = (unsigned int)source;
    block.count = count;
    block.value = 0;
    block.element_size = 1;
    (void)__krc_memory_request(&block, (unsigned int)sizeof block);
    return destination;
}

void *memset(void *destination, int value, unsigned int count) {
    struct krc_memory_block block;
    block.operation = KRC_MEMORY_FILL;
    block.destination = (unsigned int)destination;
    block.source = 0;
    block.count = count;
    block.value = (unsigned int)(unsigned char)value;
    block.element_size = 1;
    (void)__krc_memory_request(&block, (unsigned int)sizeof block);
    return destination;
}

#endif
