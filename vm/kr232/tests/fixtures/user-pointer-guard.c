/* R1 regression: every kr232 kernel call that dereferences a user argument block
 * must validate the whole block before touching it.
 *
 * The kernel used to check only `pointer >= user_low`. A pointer above
 * `user_high`, a block that starts below the limit but ends past it, and a
 * block whose end wraps therefore passed the gate: the kernel then read or
 * wrote outside user RAM (a trap, or an access to the framebuffer/device
 * window). `user_high` is now 0x10000000, one past ADR 0083's last user byte
 * 0x0FFFFFFF, so the old 0x10000000..0xFC000000 window is refused too. Every
 * such pointer must answer -1 and leave the caller running.
 * Valid blocks must keep working.
 *
 * The return value is the set of failed expectations (0 is success). The bits
 * are assigned in call order: for each of the five calls, bit 0 is a pointer
 * below user_low, bit 1 above user_high, bit 2 a block straddling user_high,
 * bit 3 one whose end wraps, and bit 4 one in the old 0x10000000..0xFC000000
 * window; the remaining bits cover the valid-block checks.
 */

extern int __kr232_syscall6(int number, ...);

#define KR232_CALL_COPY 18
#define KR232_CALL_LINE 19
#define KR232_CALL_TEXT 20
#define KR232_CALL_UPLOAD 21
#define KR232_CALL_FB_INFO 22

#define USER_LOW 0x08000000u
#define USER_HIGH 0x10000000u /* one past the last user byte, checked by the kernel */
#define OLD_WINDOW 0x20000000u /* accepted by the old 0xFC000000 user_high */

static unsigned block[6];
static unsigned source[4];
static unsigned buffer[2];
static unsigned failures;

static void expect_refused(int number, unsigned pointer, unsigned bit) {
    if (__kr232_syscall6(number, (int)pointer, 0, 0, 0, 0) != -1) {
        failures |= bit;
    }
}

static unsigned block_size(int number) {
    if (number == KR232_CALL_TEXT) {
        return 24u;
    }
    if (number == KR232_CALL_FB_INFO) {
        return 12u;
    }
    return 20u;
}

int main(void) {
    const int calls[5] = {KR232_CALL_COPY, KR232_CALL_LINE, KR232_CALL_TEXT,
                          KR232_CALL_UPLOAD, KR232_CALL_FB_INFO};
    unsigned bit = 1u;
    unsigned index;
    int result;

    for (index = 0; index < 5u; ++index) {
        const int number = calls[index];
        const unsigned size = block_size(number);
        /* Below the documented low bound: already refused, kept as a control. */
        expect_refused(number, USER_LOW - 4u, bit);
        bit <<= 1;
        /* The base itself is outside user RAM. */
        expect_refused(number, USER_HIGH, bit);
        bit <<= 1;
        /* The base is inside the limit but the block ends past it. */
        expect_refused(number, USER_HIGH - (size - 4u), bit);
        bit <<= 1;
        /* The block begins inside the limit but its end wraps in 32 bits. */
        expect_refused(number, 0u - size + 4u, bit);
        bit <<= 1;
        /* A block in the old user_high window is outside user RAM. */
        expect_refused(number, OLD_WINDOW, bit);
        bit <<= 1;
    }

    /* A valid fb_info block still receives width, height and stride. */
    block[0] = 0;
    block[1] = 0;
    block[2] = 0;
    if (__kr232_syscall6(KR232_CALL_FB_INFO, (int)block, 0, 0, 0, 0) != 0) {
        failures |= bit;
    }
    bit <<= 1;
    if (block[0] == 0 || block[1] == 0 || block[2] == 0 ||
        block[2] != block[0] * 4u) {
        failures |= bit;
    }
    bit <<= 1;

    /* A valid COPY_RECT block is still accepted. */
    block[0] = 0;
    block[1] = 0;
    block[2] = 0;
    block[3] = 8;
    block[4] = 8;
    result = __kr232_syscall6(KR232_CALL_COPY, (int)block, 0, 0, 0, 0);
    if (result < 0 || (result & 1) != 0) {
        failures |= bit;
    }
    bit <<= 1;

    /* A valid DRAW_LINE block is still accepted. */
    block[0] = 0;
    block[1] = 0;
    block[2] = 15;
    block[3] = 15;
    block[4] = 0x0000FF00;
    result = __kr232_syscall6(KR232_CALL_LINE, (int)block, 0, 0, 0, 0);
    if (result < 0 || (result & 1) != 0) {
        failures |= bit;
    }
    bit <<= 1;

    /* A valid UPLOAD block is still accepted. */
    source[0] = 0x000000FF;
    source[1] = 0x000000FF;
    source[2] = 0x000000FF;
    source[3] = 0x000000FF;
    block[0] = (unsigned)source;
    block[1] = 0;
    block[2] = 4;
    block[3] = 4;
    block[4] = 16;
    result = __kr232_syscall6(KR232_CALL_UPLOAD, (int)block, 0, 0, 0, 0);
    if (result < 0 || (result & 1) != 0) {
        failures |= bit;
    }
    bit <<= 1;

    /* DRAW_TEXT still reaches the device and gets its documented refusal (the
     * error bit is set), but not the kernel's -1: the block itself is valid. */
    block[0] = 0;
    block[1] = 0;
    block[2] = (unsigned)buffer;
    block[3] = 0;
    block[4] = 0x00FFFFFF;
    block[5] = 0;
    result = __kr232_syscall6(KR232_CALL_TEXT, (int)block, 0, 0, 0, 0);
    if (result < 0 || (result & 1) == 0) {
        failures |= bit;
    }

    return (int)failures;
}
