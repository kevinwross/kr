/* Guest evidence for the family memory hypercall (SYS 6, krcm/docs/memory-abi.md)
 * from user mode under the kr232 kernel.
 *
 * The runtime's memcpy/memmove/memset are called for small, large, zero-length
 * and overlapping operations; the raw hypercall is called directly for the
 * malformed requests whose negative status and "no partial write" rule the
 * wrappers cannot report. The kernel validates the block and both ranges against
 * user RAM before it forwards the call, so a pointer into kernel RAM is refused
 * there as well. Prints "memory ok" and returns 0 when every case holds; the
 * return code names the case that failed.
 */

/* The runtime's strict memory functions, declared with the shapes libc_user.c
 * defines: the count is the guest's 32-bit `unsigned int`, the word the shared
 * request block carries. */
void* memcpy(void* destination, const void* source, unsigned int count);
void* memmove(void* destination, const void* source, unsigned int count);
void* memset(void* destination, int value, unsigned int count);

/* The request block, six unsigned int words: 32 bits each on kr232. This is the
 * guest-visible ABI of krcm/docs/memory-abi.md, not a copy of the runtime's
 * private struct, so a layout drift is a failure here rather than a silent
 * agreement. */
struct memory_block {
    unsigned int operation;
    unsigned int destination;
    unsigned int source;
    unsigned int count;
    unsigned int value;
    unsigned int element_size;
};

/* The SYS 6 trampoline in syscall.s; the runtime's wrappers use the same call. */
extern int __krc_memory_request(const struct memory_block *block, unsigned int length);

extern int puts_(const char *text);

#define MEMORY_COPY 0u
#define MEMORY_MOVE 1u
#define MEMORY_FILL 2u

#define SMALL_BYTES 8u
#define LARGE_BYTES 4096u
#define OVERLAP_BYTES 10u
#define FRAME_BYTES (800u * 600u * 4u)   /* one 800x600 surface */

static char small_source[SMALL_BYTES];
static char small_destination[SMALL_BYTES];
static char large_source[LARGE_BYTES];
static char large_destination[LARGE_BYTES];
static char overlap_buffer[OVERLAP_BYTES];
static char frame_buffer[FRAME_BYTES];
static char guard_buffer[16];

static unsigned int pattern_byte(unsigned int index, unsigned int seed) {
    return (unsigned int)('a' + ((index + seed) % 26u));
}

static int bytes_equal(const char *left, const char *right, unsigned int count) {
    unsigned int index = 0;
    while (index < count) {
        if (left[index] != right[index]) {
            return 0;
        }
        index++;
    }
    return 1;
}

static int all_bytes(const char *buffer, unsigned int count, char value) {
    unsigned int index = 0;
    while (index < count) {
        if (buffer[index] != value) {
            return 0;
        }
        index++;
    }
    return 1;
}

static int matches_pattern(const char *buffer, unsigned int count, unsigned int seed) {
    unsigned int index = 0;
    while (index < count) {
        if (buffer[index] != (char)pattern_byte(index, seed)) {
            return 0;
        }
        index++;
    }
    return 1;
}

static void fill_block(struct memory_block *block, unsigned int operation,
                       unsigned int destination, unsigned int source, unsigned int count,
                       unsigned int value, unsigned int element_size) {
    block->operation = operation;
    block->destination = destination;
    block->source = source;
    block->count = count;
    block->value = value;
    block->element_size = element_size;
}

static int bad_request(const struct memory_block *block) {
    return __krc_memory_request(block, (unsigned int)sizeof *block) < 0;
}

int main(void) {
    struct memory_block block;
    unsigned int index;

    /* Small copy: the byte count is small but the shape is the same one. */
    for (index = 0; index < SMALL_BYTES; ++index) {
        small_source[index] = (char)pattern_byte(index, 0);
        small_destination[index] = (char)pattern_byte(index, 7);
    }
    if (memcpy(small_destination, small_source, SMALL_BYTES) != small_destination) return 1;
    if (!bytes_equal(small_destination, small_source, SMALL_BYTES)) return 2;

    /* Large copy: 4096 bytes prepared and checked through the host hypercall, so
     * a byte loop in the runtime would blow the row's step budget. */
    if (memset(large_source, 'L', LARGE_BYTES) != large_source) return 3;
    if (!all_bytes(large_source, LARGE_BYTES, 'L')) return 4;
    if (memset(large_destination, 'D', LARGE_BYTES) != large_destination) return 5;
    if (memcpy(large_destination, large_source, LARGE_BYTES) != large_destination) return 6;
    if (!bytes_equal(large_destination, large_source, LARGE_BYTES)) return 7;

    /* Zero length: every wrapper succeeds and changes nothing. */
    small_destination[0] = 'Q';
    if (memcpy(small_destination, small_source, 0) != small_destination) return 8;
    if (memset(small_destination, 'x', 0) != small_destination) return 9;
    if (memmove(small_destination, small_source, 0) != small_destination) return 10;
    if (small_destination[0] != 'Q') return 11;

    /* Overlapping move: forward (destination above source) and backward. */
    for (index = 0; index < OVERLAP_BYTES; ++index) {
        overlap_buffer[index] = (char)('0' + index);
    }
    if (memmove(overlap_buffer + 2, overlap_buffer, 8) != overlap_buffer + 2) return 12;
    if (!bytes_equal(overlap_buffer, "0101234567", OVERLAP_BYTES)) return 13;

    for (index = 0; index < OVERLAP_BYTES; ++index) {
        overlap_buffer[index] = (char)('0' + index);
    }
    if (memmove(overlap_buffer, overlap_buffer + 2, 8) != overlap_buffer) return 14;
    if (!bytes_equal(overlap_buffer, "2345678989", OVERLAP_BYTES)) return 15;

    /* The family copy is overlap-safe too: both operations use the host memmove. */
    for (index = 0; index < OVERLAP_BYTES; ++index) {
        overlap_buffer[index] = (char)('0' + index);
    }
    if (memcpy(overlap_buffer + 2, overlap_buffer, 8) != overlap_buffer + 2) return 16;
    if (!bytes_equal(overlap_buffer, "0101234567", OVERLAP_BYTES)) return 17;

    /* A frame through each wrapper: a byte loop would exceed the row's step
     * budget, so sparse checks are evidence the host moved the frame. */
    if (memset(frame_buffer, 'F', FRAME_BYTES) != frame_buffer) return 18;
    if (frame_buffer[0] != 'F' || frame_buffer[FRAME_BYTES / 2] != 'F' ||
        frame_buffer[FRAME_BYTES - 1] != 'F') {
        return 19;
    }

    /* The raw hypercall returns the byte count on success. */
    for (index = 0; index < SMALL_BYTES; ++index) {
        small_source[index] = (char)pattern_byte(index, 0);
        small_destination[index] = (char)pattern_byte(index, 7);
    }
    fill_block(&block, MEMORY_COPY, (unsigned int)small_destination,
               (unsigned int)small_source, 4, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 4) return 20;
    if (!bytes_equal(small_destination, small_source, 4)) return 21;

    /* A wider fill pattern: element_size 2 repeats the pattern's low byte first. */
    for (index = 0; index < 16; ++index) {
        guard_buffer[index] = (char)pattern_byte(index, 0);
    }
    fill_block(&block, MEMORY_FILL, (unsigned int)guard_buffer, 0, 4, 0x4241u, 2);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 4) return 22;
    if (guard_buffer[0] != 0x41 || guard_buffer[1] != 0x42 ||
        guard_buffer[2] != 0x41 || guard_buffer[3] != 0x42) {
        return 23;
    }

    /* A malformed block width is a status, not a trap or a partial request. */
    if (__krc_memory_request(&block, 23) >= 0) return 24;
    if (__krc_memory_request(&block, 25) >= 0) return 25;

    /* A block outside user RAM is rejected by the kernel before the fields are
     * trusted: the null page and kernel RAM are both out of reach. */
    if (__krc_memory_request((const struct memory_block *)0x0080, 24) >= 0) return 26;
    if (__krc_memory_request((const struct memory_block *)0x00001000u, 24) >= 0) return 27;

    /* An unknown operation is rejected and changes nothing. */
    for (index = 0; index < 16; ++index) {
        guard_buffer[index] = (char)pattern_byte(index, 0);
    }
    fill_block(&block, 3, (unsigned int)guard_buffer, (unsigned int)large_source, 4, 0, 1);
    if (!bad_request(&block)) return 28;
    if (!matches_pattern(guard_buffer, 4, 0)) return 29;

    /* A source range outside user RAM is rejected, and the destination is untouched. */
    for (index = 0; index < 16; ++index) {
        guard_buffer[index] = (char)pattern_byte(index, 0);
    }
    fill_block(&block, MEMORY_COPY, (unsigned int)guard_buffer, 0, 4, 0, 1);
    if (!bad_request(&block)) return 30;
    if (!matches_pattern(guard_buffer, 4, 0)) return 31;

    /* A destination range outside user RAM is rejected before the write. */
    fill_block(&block, MEMORY_COPY, 0, (unsigned int)large_source, 4, 0, 1);
    if (!bad_request(&block)) return 32;
    fill_block(&block, MEMORY_MOVE, 0x10000000u, (unsigned int)large_source, 4, 0, 1);
    if (!bad_request(&block)) return 33;

    /* A fill element size outside 1, 2 and 4 is rejected and changes nothing. */
    for (index = 0; index < 16; ++index) {
        guard_buffer[index] = (char)pattern_byte(index, 0);
    }
    fill_block(&block, MEMORY_FILL, (unsigned int)guard_buffer, 0, 4, 0, 3);
    if (!bad_request(&block)) return 34;
    if (!matches_pattern(guard_buffer, 4, 0)) return 35;

    /* A zero-count request touches nothing even with a null address: it returns
     * the zero byte count rather than a status. */
    fill_block(&block, MEMORY_COPY, 0, 0, 0, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 0) return 36;

    puts_("memory ok");
    return 0;
}
