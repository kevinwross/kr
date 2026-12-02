/* Exercises the kernel-mode runtime's blitter-backed memcpy/memset/memmove.
 *
 * A kernel-mode image runs without the kr232 kernel, so it cannot SYSCALL: the
 * runtime programs the kernel-only blitter page directly. The row that runs this
 * image keeps a low --max-steps budget, and a frame-sized byte loop would blow
 * it, so passing is evidence the host blitter moved the frame. The exit status
 * is a failure bitmask so a failure names the case that lied.
 */
void* memcpy(void* destination, const void* source, unsigned count);
void* memmove(void* destination, const void* source, unsigned count);
void* memset(void* destination, int value, unsigned count);

/* Kernel RAM above the image and below the kernel stack: 0x00000100-0x07FFFFFF. */
#define SCRATCH_A ((unsigned char*)0x04000000u)
#define SCRATCH_B ((unsigned char*)0x05000000u)
#define FRAME_BYTES (800u * 600u * 4u)   /* one 800x600 surface */

static unsigned char small[32];
static int failures;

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

int main(void) {
    /* memset above the threshold fills the whole frame and nothing past it. */
    write_byte((unsigned)(SCRATCH_A + FRAME_BYTES), 0x77);
    expect(memset(SCRATCH_A, 0x3C, FRAME_BYTES) == SCRATCH_A, 0);
    expect(read_byte((unsigned)SCRATCH_A) == 0x3C, 0);
    expect(read_byte((unsigned)(SCRATCH_A + FRAME_BYTES - 1)) == 0x3C, 0);
    expect(read_byte((unsigned)(SCRATCH_A + FRAME_BYTES / 2)) == 0x3C, 0);
    expect(read_byte((unsigned)(SCRATCH_A + FRAME_BYTES)) == 0x77, 0);

    /* memcpy above the threshold moves the frame and stops at its end. */
    write_byte((unsigned)(SCRATCH_B - 1), 0x98);
    write_byte((unsigned)(SCRATCH_B + FRAME_BYTES), 0x99);
    expect(memcpy(SCRATCH_B, SCRATCH_A, FRAME_BYTES) == SCRATCH_B, 1);
    expect(read_byte((unsigned)SCRATCH_B) == 0x3C, 1);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES - 1)) == 0x3C, 1);
    expect(read_byte((unsigned)(SCRATCH_B + 12345)) == 0x3C, 1);
    expect(read_byte((unsigned)(SCRATCH_B - 1)) == 0x98, 1);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES)) == 0x99, 1);

    /* memmove above the threshold shifts an overlapping frame upwards. */
    write_byte((unsigned)SCRATCH_B, 0x01);
    write_byte((unsigned)(SCRATCH_B + FRAME_BYTES - 1), 0x02);
    expect(memmove(SCRATCH_B + 1, SCRATCH_B, FRAME_BYTES - 1) == SCRATCH_B + 1, 2);
    expect(read_byte((unsigned)SCRATCH_B) == 0x01, 2);
    expect(read_byte((unsigned)(SCRATCH_B + 1)) == 0x01, 2);
    expect(read_byte((unsigned)(SCRATCH_B + FRAME_BYTES - 1)) == 0x3C, 2);

    /* Below the threshold the inline loops still run. */
    expect(memset(small, 0x66, 8) == small, 3);
    expect(small[0] == 0x66 && small[7] == 0x66 && small[8] == 0, 3);
    expect(memcpy(small + 8, small, 8) == small + 8, 3);
    expect(small[8] == 0x66 && small[15] == 0x66, 3);
    expect(memmove(small + 1, small, 8) == small + 1, 3);
    expect(small[0] == 0x66 && small[1] == 0x66, 3);

    return failures;
}
