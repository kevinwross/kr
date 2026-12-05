/* Exercises kr232's bulk-memory device calls (25 blit_copy, 26 blit_fill) as a
 * graphics device: a frame is moved or filled at host speed.
 *
 * The blitter is the graphics byte mover, not the C library's: memcpy, memmove
 * and memset are the family SYS 6 memory hypercall and are covered by
 * user-memory.c. The kernel is still the trust boundary here: a range that leaves
 * user RAM is refused with -1 and the blitter never starts, so a rejected call
 * leaves memory unchanged. A submitted command answers the blitter STATUS (1
 * DONE, 2 ERROR). The copy has memmove semantics.
 *
 * The exit status is a failure bitmask so a failure names the case that lied.
 */
extern int __kr232_syscall6(int number, ...);

#define KR232_CALL_BLIT_COPY 25
#define KR232_CALL_BLIT_FILL 26

/* User RAM above the image and below the user stack: 0x08000000-0x0FFFFFFF. */
#define SCRATCH_A ((unsigned char*)0x0C000000u)
#define SCRATCH_B ((unsigned char*)0x0C400000u)
#define FRAME_BYTES (800u * 600u * 4u)   /* one 800x600 surface */

static unsigned char small[32];
static int failures;

/* What the two overlapping copies in main must leave in small. */
static const unsigned char copied_up[10] = {'0', '1', '0', '1', '2',
                                            '3', '4', '5', '6', '7'};
static const unsigned char copied_down[10] = {'2', '3', '4', '5', '6',
                                              '7', '8', '9', '8', '9'};
static const unsigned char word_bytes[4] = {0x44, 0x33, 0x22, 0x11};

static void expect(int condition, int bit) {
    if (!condition) {
        failures = failures | (1 << bit);
    }
}

static unsigned char read_byte(unsigned address) {
    return *((volatile unsigned char*)address);
}

static void write_byte(unsigned address, unsigned value) {
    *((volatile unsigned char*)address) = (unsigned char)value;
}

static int blit_copy(unsigned destination, unsigned source, unsigned length) {
    return __kr232_syscall6(KR232_CALL_BLIT_COPY, (int)destination, (int)source,
                            (int)length, 0, 0);
}

static int blit_fill(unsigned destination, unsigned value, unsigned length,
                     unsigned unit) {
    return __kr232_syscall6(KR232_CALL_BLIT_FILL, (int)destination, (int)value,
                            (int)length, (int)unit, 0);
}

int main(void) {
    /* A byte fill touches exactly its length. */
    for (unsigned i = 0; i < 32; ++i) {
        small[i] = 0;
    }
    expect(blit_fill((unsigned)small, 0xAB, 16, 1) == 1, 0);
    for (unsigned i = 0; i < 32; ++i) {
        expect(small[i] == (i < 16 ? 0xAB : 0), 0);
    }

    /* A 2-byte unit repeats little-endian, and a 4-byte unit does too. */
    expect(blit_fill((unsigned)small, 0xBEEF, 6, 2) == 1, 1);
    for (unsigned i = 0; i < 6; ++i) {
        expect(small[i] == ((i & 1u) == 0 ? 0xEF : 0xBE), 1);
    }
    expect(blit_fill((unsigned)small, 0x11223344, 10, 4) == 1, 2);
    for (unsigned i = 0; i < 10; ++i) {
        expect(small[i] == word_bytes[i & 3u], 2);
    }

    /* memmove semantics: a destination above the source reads before writing. */
    for (unsigned i = 0; i < 10; ++i) {
        small[i] = (unsigned char)('0' + i);
    }
    expect(blit_copy((unsigned)(small + 2), (unsigned)small, 8) == 1, 3);
    for (unsigned i = 0; i < 10; ++i) {
        expect(small[i] == copied_up[i], 3);
    }

    /* ... and a destination below the source copies backwards. */
    for (unsigned i = 0; i < 10; ++i) {
        small[i] = (unsigned char)('0' + i);
    }
    expect(blit_copy((unsigned)small, (unsigned)(small + 2), 8) == 1, 4);
    for (unsigned i = 0; i < 10; ++i) {
        expect(small[i] == copied_down[i], 4);
    }

    /* A source range below user RAM is refused and nothing moves. */
    expect(blit_fill((unsigned)small, 0x11, 16, 1) == 1, 5);
    expect(blit_copy((unsigned)small, 0x04000000u, 16) == -1, 5);
    expect(small[0] == 0x11 && small[15] == 0x11, 5);

    /* A destination range below user RAM is refused and nothing moves. */
    expect(blit_copy(0x04000000u, (unsigned)small, 16) == -1, 6);
    expect(small[0] == 0x11 && small[15] == 0x11, 6);

    /* A length whose sum wraps the address space is refused, not truncated. */
    expect(blit_copy((unsigned)small, 0x0FFFFFF0u, 0xFFFFFFF0u) == -1, 7);
    expect(small[0] == 0x11, 7);

    /* A fill unit the device does not define is refused and nothing moves. */
    expect(blit_fill((unsigned)small, 0, 16, 3) == -1, 8);
    expect(small[0] == 0x11, 8);
    expect(blit_fill((unsigned)small, 0, 16, 0) == -1, 8);
    expect(small[0] == 0x11, 8);

    /* A range that runs past the top of user RAM is refused, not truncated. */
    expect(blit_copy(0xFBFFF000u, (unsigned)small, 0x2000u) == -1, 9);
    expect(blit_copy((unsigned)small, 0xFBFFF000u, 0x2000u) == -1, 9);
    expect(blit_fill(0xFBFFF000u, 0x11, 0x2000u, 1) == -1, 9);
    expect(small[0] == 0x11, 9);

    /* A zero-length move is a successful no-op. */
    expect(blit_copy((unsigned)small, (unsigned)small, 0) == 1, 10);
    expect(blit_fill((unsigned)small, 0, 0, 1) == 1, 10);
    expect(small[0] == 0x11, 10);

    /* One frame through each call: the sentinels around the destination stay. */
    write_byte((unsigned)(SCRATCH_B - 1), 0x98);
    write_byte((unsigned)(SCRATCH_B + FRAME_BYTES), 0x99);
    expect(blit_fill((unsigned)SCRATCH_A, 0x5A, FRAME_BYTES, 1) == 1, 11);
    expect(blit_copy((unsigned)SCRATCH_B, (unsigned)SCRATCH_A, FRAME_BYTES) == 1, 11);
    expect(read_byte((unsigned)SCRATCH_B) == 0x5A, 11);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES - 1)) == 0x5A, 11);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES / 2)) == 0x5A, 11);
    expect(read_byte((unsigned)(SCRATCH_B + 12345)) == 0x5A, 11);
    expect(read_byte((unsigned)(SCRATCH_B - 1)) == 0x98, 11);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES)) == 0x99, 11);

    return failures;
}
