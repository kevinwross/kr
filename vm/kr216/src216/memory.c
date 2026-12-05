/*
 * Guest evidence for the family memory hypercall (SYS 6, krcm/docs/memory-abi.md).
 * The runtime's memcpy/memmove/memset are called for small, large, zero-length and
 * overlapping operations; the raw hypercall is called directly for the malformed
 * requests whose negative status and "no partial write" rule the wrappers cannot
 * report. Prints "memory ok" and returns 42 when every case holds.
 */

#include <stdio.h>
#include <string.h>

/* The request block, six unsigned int words: 16 bits each on kr216. This is the
 * guest-visible ABI of krcm/docs/memory-abi.md, not a copy of the runtime's private
 * struct, so a layout drift is a failure here rather than a silent agreement. */
struct memory_block {
    unsigned int operation;
    unsigned int destination;
    unsigned int source;
    unsigned int count;
    unsigned int value;
    unsigned int element_size;
};

/* The SYS 6 trampoline in syscalls.s; the runtime's wrappers use the same call. */
extern int __krc_memory_request(const struct memory_block *block, unsigned int length);

#define MEMORY_COPY 0u
#define MEMORY_FILL 2u

#define SMALL_BYTES 8u
#define LARGE_BYTES 512u
#define OVERLAP_BYTES 10u

static char small_source[SMALL_BYTES];
static char small_destination[SMALL_BYTES];
static char large_source[LARGE_BYTES];
static char large_destination[LARGE_BYTES];
static char overlap_buffer[OVERLAP_BYTES];
static char fill_buffer[LARGE_BYTES];
static char guard_buffer[16];

static unsigned int pattern_byte(unsigned int index) {
    return (unsigned int)('a' + (index % 26u));
}

static void fill_pattern(char *buffer, unsigned int count, unsigned int seed) {
    unsigned int index = 0;
    while (index < count) {
        buffer[index] = (char)pattern_byte(index + seed);
        index++;
    }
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
        if (buffer[index] != (char)pattern_byte(index + seed)) {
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

static void fill_digits(char *buffer, unsigned int count) {
    unsigned int index = 0;
    while (index < count) {
        buffer[index] = (char)('0' + index);
        index++;
    }
}

int main(void) {
    struct memory_block block;

    /* Small copy: eight bytes through the wrapper. */
    fill_pattern(small_source, SMALL_BYTES, 0);
    fill_pattern(small_destination, SMALL_BYTES, 7);
    if (memcpy(small_destination, small_source, SMALL_BYTES) != small_destination) return 1;
    if (!bytes_equal(small_destination, small_source, SMALL_BYTES)) return 2;

    /* Large copy: 512 bytes, exercising the 16-bit count word and the multi-byte range. */
    fill_pattern(large_source, LARGE_BYTES, 3);
    fill_pattern(large_destination, LARGE_BYTES, 11);
    if (memcpy(large_destination, large_source, LARGE_BYTES) != large_destination) return 3;
    if (!bytes_equal(large_destination, large_source, LARGE_BYTES)) return 4;

    /* Zero length: every wrapper succeeds and changes nothing. */
    small_destination[0] = 'Q';
    if (memcpy(small_destination, small_source, 0) != small_destination) return 5;
    if (memset(small_destination, 'x', 0) != small_destination) return 6;
    if (memmove(small_destination, small_source, 0) != small_destination) return 7;
    if (small_destination[0] != 'Q') return 8;

    /* Overlapping move: forward (destination above source) and backward. */
    fill_digits(overlap_buffer, OVERLAP_BYTES);
    if (memmove(overlap_buffer + 2, overlap_buffer, 8) != overlap_buffer + 2) return 9;
    if (!bytes_equal(overlap_buffer, "0101234567", OVERLAP_BYTES)) return 10;

    fill_digits(overlap_buffer, OVERLAP_BYTES);
    if (memmove(overlap_buffer, overlap_buffer + 2, 8) != overlap_buffer) return 11;
    if (!bytes_equal(overlap_buffer, "2345678989", OVERLAP_BYTES)) return 12;

    /* The family copy is overlap-safe too: both operations use the host memmove. */
    fill_digits(overlap_buffer, OVERLAP_BYTES);
    if (memcpy(overlap_buffer + 2, overlap_buffer, 8) != overlap_buffer + 2) return 13;
    if (!bytes_equal(overlap_buffer, "0101234567", OVERLAP_BYTES)) return 14;

    /* Fill: a small fill and a large one, each checking every byte. */
    fill_pattern(fill_buffer, SMALL_BYTES, 0);
    if (memset(fill_buffer, 'K', SMALL_BYTES) != fill_buffer) return 15;
    if (!all_bytes(fill_buffer, SMALL_BYTES, 'K')) return 16;

    fill_pattern(fill_buffer, LARGE_BYTES, 0);
    if (memset(fill_buffer, (int)'Z', LARGE_BYTES) != fill_buffer) return 17;
    if (!all_bytes(fill_buffer, LARGE_BYTES, 'Z')) return 18;

    /* The raw hypercall returns the byte count on success. */
    fill_pattern(small_source, SMALL_BYTES, 0);
    fill_pattern(small_destination, SMALL_BYTES, 7);
    fill_block(&block, MEMORY_COPY, (unsigned int)small_destination,
               (unsigned int)small_source, 4, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 4) return 19;
    if (!bytes_equal(small_destination, small_source, 4)) return 20;

    /* A wider fill pattern: element_size 2 repeats the pattern's low byte first. */
    fill_pattern(guard_buffer, 16, 0);
    fill_block(&block, MEMORY_FILL, (unsigned int)guard_buffer, 0, 4, 0x4241u, 2);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 4) return 21;
    if (guard_buffer[0] != 0x41 || guard_buffer[1] != 0x42 ||
        guard_buffer[2] != 0x41 || guard_buffer[3] != 0x42) {
        return 22;
    }

    /* A malformed block width is a status, not a trap or a partial request. */
    if (__krc_memory_request(&block, 11) >= 0) return 23;
    if (__krc_memory_request(&block, 13) >= 0) return 24;

    /* A block in the null page is rejected before the fields are read. */
    if (__krc_memory_request((const struct memory_block *)0x00F0, 12) >= 0) return 25;

    /* An unknown operation is rejected and changes nothing. */
    fill_pattern(guard_buffer, 16, 0);
    fill_block(&block, 3, (unsigned int)guard_buffer, (unsigned int)large_source, 4, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) >= 0) return 26;
    if (!matches_pattern(guard_buffer, 4, 0)) return 27;

    /* A source range in the null page is rejected, and the destination is untouched. */
    fill_pattern(guard_buffer, 16, 0);
    fill_block(&block, MEMORY_COPY, (unsigned int)guard_buffer, 0, 4, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) >= 0) return 28;
    if (!matches_pattern(guard_buffer, 4, 0)) return 29;

    /* A destination range that runs past the data window is rejected before the write. */
    fill_pattern(guard_buffer, 16, 0);
    fill_block(&block, MEMORY_COPY, (unsigned int)guard_buffer, (unsigned int)large_source,
               0xF000u, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) >= 0) return 30;
    if (!matches_pattern(guard_buffer, 4, 0)) return 31;

    /* A fill element size outside 1, 2 and 4 is rejected and changes nothing. */
    fill_pattern(guard_buffer, 16, 0);
    fill_block(&block, MEMORY_FILL, (unsigned int)guard_buffer, 0, 4, 0, 3);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) >= 0) return 32;
    if (!matches_pattern(guard_buffer, 4, 0)) return 33;

    /* A destination in the null page, and one that starts below the I/O window but
     * crosses into it, are both rejected. */
    fill_block(&block, MEMORY_FILL, 0x0000u, 0, 1, 'x', 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) >= 0) return 34;
    fill_block(&block, MEMORY_COPY, 0xFEFFu, (unsigned int)small_source, 2, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) >= 0) return 35;

    /* A zero-count request touches nothing even with a null address, as guest_range_valid
     * documents: it returns the zero byte count rather than a status. */
    fill_block(&block, MEMORY_COPY, 0, 0, 0, 0, 1);
    if (__krc_memory_request(&block, (unsigned int)sizeof block) != 0) return 36;

    puts("memory ok");
    return 42;
}
