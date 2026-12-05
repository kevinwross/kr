/* Exercises the blitter page as a graphics device from a kernel-mode image.
 *
 * A kernel-mode image runs without the kr232 kernel, so it cannot SYSCALL; it
 * programs page 11 directly. The blitter is the graphics byte mover and no longer
 * backs the C library's memory functions (those are the family SYS 6 hypercall,
 * covered by kernel-memory.c). The row that runs this image keeps a low
 * --max-steps budget and moves a frame, so passing is evidence the host blitter
 * performed the move. The exit status is a failure bitmask so a failure names the
 * case that lied.
 */
#define BLIT_SRC (*(volatile unsigned int*)0xFFF0B000u)
#define BLIT_DST (*(volatile unsigned int*)0xFFF0B004u)
#define BLIT_LEN (*(volatile unsigned int*)0xFFF0B008u)
#define BLIT_VALUE (*(volatile unsigned int*)0xFFF0B00Cu)
#define BLIT_CONTROL (*(volatile unsigned int*)0xFFF0B010u)
#define BLIT_STATUS (*(volatile unsigned int*)0xFFF0B014u)

#define BLIT_DONE 1u
#define BLIT_ERROR 2u

/* Kernel RAM above the image and below the kernel stack: 0x00000100-0x07FFFFFF. */
#define SCRATCH_A ((unsigned char*)0x04000000u)
#define SCRATCH_B ((unsigned char*)0x05000000u)
#define FRAME_BYTES (800u * 600u * 4u)   /* one 800x600 surface */
#define WORD_BYTES 16u

static unsigned char small[32];
static int failures;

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

static unsigned blit_copy(unsigned destination, unsigned source, unsigned length) {
    BLIT_SRC = source;
    BLIT_DST = destination;
    BLIT_LEN = length;
    BLIT_CONTROL = 1u;  /* start, copy, 1-byte units */
    return BLIT_STATUS;
}

static unsigned blit_fill(unsigned destination, unsigned value, unsigned length,
                          unsigned unit) {
    BLIT_DST = destination;
    BLIT_LEN = length;
    BLIT_VALUE = value;
    BLIT_CONTROL = 1u | 2u | ((unit == 4u) ? 8u : (unit == 2u) ? 4u : 0u);
    return BLIT_STATUS;
}

int main(void) {
    /* A frame fill and copy: sentinels around both stay, the middle is moved. */
    write_byte((unsigned)(SCRATCH_B - 1), 0x98);
    write_byte((unsigned)(SCRATCH_B + FRAME_BYTES), 0x99);
    expect((blit_fill((unsigned)SCRATCH_A, 0x3C, FRAME_BYTES, 1) & BLIT_DONE) != 0, 0);
    expect((blit_copy((unsigned)SCRATCH_B, (unsigned)SCRATCH_A, FRAME_BYTES) &
            BLIT_DONE) != 0, 0);
    expect(read_byte((unsigned)SCRATCH_B) == 0x3C, 0);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES - 1)) == 0x3C, 0);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES / 2)) == 0x3C, 0);
    expect(read_byte((unsigned)(SCRATCH_B + 12345)) == 0x3C, 0);
    expect(read_byte((unsigned)(SCRATCH_B - 1)) == 0x98, 0);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES)) == 0x99, 0);

    /* A 4-byte fill repeats the pattern little-endian. */
    expect((blit_fill((unsigned)small, 0x11223344, WORD_BYTES, 4) & BLIT_DONE) != 0, 1);
    for (unsigned i = 0; i < WORD_BYTES; ++i) {
        expect(small[i] == word_bytes[i & 3u], 1);
    }

    /* A descriptor outside backed RAM sets ERROR and moves nothing. */
    write_byte((unsigned)small, 0x77);
    expect((blit_copy((unsigned)small, 0x0u, 16) & BLIT_ERROR) != 0, 2);
    expect(read_byte((unsigned)small) == 0x77, 2);

    /* A zero-length move is a successful no-op. */
    expect((blit_copy((unsigned)small, (unsigned)small, 0) & BLIT_DONE) != 0, 3);
    expect(read_byte((unsigned)small) == 0x77, 3);

    return failures;
}
