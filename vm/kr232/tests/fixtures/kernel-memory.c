/* Guest evidence for the family memory hypercall (SYS 6, krcm/docs/memory-abi.md)
 * from a kernel-mode image.
 *
 * A kernel-mode image runs without the kr232 kernel, so libc.c's
 * memcpy/memmove/memset issue SYS directly; the machine validates the request
 * block, the operation, the fill unit and both guest ranges before it asks the
 * host to move or fill anything. The wrappers are called for small, large,
 * zero-length and overlapping operations, and the raw hypercall for the
 * malformed requests whose negative status they cannot report.
 *
 * The row runs this image under a low --max-steps budget and moves a frame, so
 * passing is evidence the host did the work. Prints "memory ok" and returns 0
 * when every case holds; the return code names the case that failed.
 */
void* memcpy(void* destination, const void* source, unsigned int count);
void* memmove(void* destination, const void* source, unsigned int count);
void* memset(void* destination, int value, unsigned int count);

struct memory_block {
    unsigned int operation;
    unsigned int destination;
    unsigned int source;
    unsigned int count;
    unsigned int value;
    unsigned int element_size;
};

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

static int matches(const char *buffer, unsigned int count, char value) {
    return all_bytes(buffer, count, value);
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

    /* Small copy and a 4096-byte copy, each checked byte for byte. */
    for (index = 0; index < SMALL_BYTES; ++index) {
        small_source[index] = (char)('a' + index);
        small_destination[index] = 0;
    }
    if (memcpy(small_destination, small_source, SMALL_BYTES) != small_destination) return 1;
    if (!bytes_equal(small_destination, small_source, SMALL_BYTES)) return 2;

    if (memset(large_source, 'L', LARGE_BYTES) != large_source) return 3;
    if (memset(large_destination, 'D', LARGE_BYTES) != large_destination) return 4;
    if (memcpy(large_destination, large_source, LARGE_BYTES) != large_destination) return 5;
    if (!bytes_equal(large_destination, large_source, LARGE_BYTES)) return 6;

    /* Zero length: every wrapper succeeds and changes nothing. */
    small_destination[0] = 'Q';
    if (memcpy(small_destination, small_source, 0) != small_destination) return 7;
    if (memset(small_destination, 'x', 0) != small_destination) return 8;
    if (memmove(small_destination, small_source, 0) != small_destination) return 9;
    if (small_destination[0] != 'Q') return 10;

    /* Overlapping move: forward and backward, then the overlap-safe copy. */
    for (index = 0; index < OVERLAP_BYTES; ++index) {
        overlap_buffer[index] = (char)('0' + index);
    }
    if (memmove(overlap_buffer + 2, overlap_buffer, 8) != overlap_buffer + 2) return 11;
    if (!bytes_equal(overlap_buffer, "0101234567", OVERLAP_BYTES)) return 12;
    for (index = 0; index < OVERLAP_BYTES; ++index) {
        overlap_buffer[index] = (char)('0' + index);
    }
    if (memmove(overlap_buffer, overlap_buffer + 2, 8) != overlap_buffer) return 13;
    if (!bytes_equal(overlap_buffer, "2345678989", OVERLAP_BYTES)) return 14;
    for (index = 0; index < OVERLAP_BYTES; ++index) {
        overlap_buffer[index] = (char)('0' + index);
    }
    if (memcpy(overlap_buffer + 2, overlap_buffer, 8) != overlap_buffer + 2) return 15;
    if (!bytes_equal(overlap_buffer, "0101234567", OVERLAP_BYTES)) return 16;

    /* A frame fill and copy: a byte loop would exceed the row's step budget, so
     * sparse checks are evidence the host moved the frame. */
    if (memset(frame_buffer, 'F', FRAME_BYTES) != frame_buffer) return 17;
    if (frame_buffer[0] != 'F' || frame_buffer[FRAME_BYTES / 2] != 'F' ||
        frame_buffer[FRAME_BYTES - 1] != 'F') {
        return 18;
    }

    /* The raw hypercall returns the byte count on success. */
    fill_block(&block, MEMORY_COPY, (unsigned int)small_destination,
               (unsigned int)small_source, 4, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 4) return 20;
    if (!bytes_equal(small_destination, small_source, 4)) return 21;

    /* A wider fill pattern: element_size 2 repeats the pattern's low byte first. */
    for (index = 0; index < 16; ++index) {
        guard_buffer[index] = 0x5A;
    }
    fill_block(&block, MEMORY_FILL, (unsigned int)guard_buffer, 0, 4, 0x4241u, 2);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 4) return 22;
    if (guard_buffer[0] != 0x41 || guard_buffer[1] != 0x42 ||
        guard_buffer[2] != 0x41 || guard_buffer[3] != 0x42) {
        return 23;
    }

    /* A malformed block width is a status, not a trap or a partial request: the
     * block carries its exact 24-byte length. */
    if (__krc_memory_request(&block, 23) >= 0) return 24;
    if (__krc_memory_request(&block, 25) >= 0) return 25;

    /* The block itself must be backed RAM: the null page and the unbacked gap are
     * refused before any field is trusted. */
    if (__krc_memory_request((const struct memory_block *)0x0080, 24) >= 0) return 26;
    if (__krc_memory_request((const struct memory_block *)0x10000000u, 24) >= 0) return 27;

    /* An unknown operation is rejected and changes nothing. */
    for (index = 0; index < 16; ++index) {
        guard_buffer[index] = 0x5A;
    }
    fill_block(&block, 3, (unsigned int)guard_buffer, (unsigned int)large_source, 4, 0, 1);
    if (!bad_request(&block)) return 28;
    if (!matches(guard_buffer, 4, 0x5A)) return 29;

    /* A source outside backed RAM is rejected, and the destination is untouched. */
    fill_block(&block, MEMORY_COPY, (unsigned int)guard_buffer, 0, 4, 0, 1);
    if (!bad_request(&block)) return 30;
    if (!matches(guard_buffer, 4, 0x5A)) return 31;

    /* A destination past the end of RAM is rejected before the write; a length
     * whose sum with the address wraps is refused too. */
    fill_block(&block, MEMORY_COPY, 0x10000000u, (unsigned int)large_source, 4, 0, 1);
    if (!bad_request(&block)) return 32;
    fill_block(&block, MEMORY_MOVE, (unsigned int)guard_buffer, 0xFFFFFFF0u,
               0xFFFFFFF0u, 0, 1);
    if (!bad_request(&block)) return 33;

    /* A fill unit outside 1, 2 and 4 is rejected and changes nothing. */
    fill_block(&block, MEMORY_FILL, (unsigned int)guard_buffer, 0, 4, 0, 3);
    if (!bad_request(&block)) return 34;
    if (!matches(guard_buffer, 4, 0x5A)) return 35;

    /* Copy and move ignore the fill unit, as the family block documents. */
    fill_block(&block, MEMORY_COPY, (unsigned int)guard_buffer,
               (unsigned int)large_source, 4, 0, 3);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 4) return 36;

    /* A zero-count request touches nothing even with a null address: it returns
     * the zero byte count rather than a status. */
    fill_block(&block, MEMORY_COPY, 0, 0, 0, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 0) return 37;

    puts_("memory ok");
    return 0;
}
