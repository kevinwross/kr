/*
 * KR216 32-bit wide-shift carry regression.
 *
 * KR216 represents a 32-bit long as two 16-bit words. For a right shift by
 * 1..15 the low word needs the low bits of the high word shifted into its
 * top bits; the backend used to load the low word instead, so every 32-bit
 * right shift by 1..15 produced wrong low-word bits. Logical and arithmetic
 * right shifts are covered for all constant counts 1..31, with unsigned left
 * shifts audited for the matching cross-word carry. Expected values are
 * precomputed tables, so the fixture does not depend on constant-folded shifts.
 *
 * Expected transcript: shift 133621204 -62038417 32622
 * A failure prints FAIL <id> and makes main return nonzero.
 */

#include <stdio.h>

static int failures;
static void check(int condition, int id) {
    if (condition == 0) {
        failures++;
        printf("FAIL %d\n", id);
    }
}

static const unsigned long expected_u_right[32] = {
    0xFEDCBA98UL, 0x7F6E5D4CUL, 0x3FB72EA6UL, 0x1FDB9753UL,
    0x0FEDCBA9UL, 0x07F6E5D4UL, 0x03FB72EAUL, 0x01FDB975UL,
    0x00FEDCBAUL, 0x007F6E5DUL, 0x003FB72EUL, 0x001FDB97UL,
    0x000FEDCBUL, 0x0007F6E5UL, 0x0003FB72UL, 0x0001FDB9UL,
    0x0000FEDCUL, 0x00007F6EUL, 0x00003FB7UL, 0x00001FDBUL,
    0x00000FEDUL, 0x000007F6UL, 0x000003FBUL, 0x000001FDUL,
    0x000000FEUL, 0x0000007FUL, 0x0000003FUL, 0x0000001FUL,
    0x0000000FUL, 0x00000007UL, 0x00000003UL, 0x00000001UL,
};

static const long expected_s_right[32] = {
    -1985229329L, -992614665L, -496307333L, -248153667L,
    -124076834L, -62038417L, -31019209L, -15509605L,
    -7754803L, -3877402L, -1938701L, -969351L,
    -484676L, -242338L, -121169L, -60585L,
    -30293L, -15147L, -7574L, -3787L,
    -1894L, -947L, -474L, -237L,
    -119L, -60L, -30L, -15L,
    -8L, -4L, -2L, -1L,
};

static const unsigned long expected_u_left[32] = {
    0xFEDCBA98UL, 0xFDB97530UL, 0xFB72EA60UL, 0xF6E5D4C0UL,
    0xEDCBA980UL, 0xDB975300UL, 0xB72EA600UL, 0x6E5D4C00UL,
    0xDCBA9800UL, 0xB9753000UL, 0x72EA6000UL, 0xE5D4C000UL,
    0xCBA98000UL, 0x97530000UL, 0x2EA60000UL, 0x5D4C0000UL,
    0xBA980000UL, 0x75300000UL, 0xEA600000UL, 0xD4C00000UL,
    0xA9800000UL, 0x53000000UL, 0xA6000000UL, 0x4C000000UL,
    0x98000000UL, 0x30000000UL, 0x60000000UL, 0xC0000000UL,
    0x80000000UL, 0x00000000UL, 0x00000000UL, 0x00000000UL,
};

/* One constant count for all three shifts: unsigned right (id n), signed
   right (id n+32), unsigned left (id n+64). */
#define TEST_COUNT(n) check((u >> (n)) == expected_u_right[n], (n)); check((s >> (n)) == expected_s_right[n], (n) + 32); check((u << (n)) == expected_u_left[n], (n) + 64)

static volatile unsigned long u;
static volatile long s;

int main(void) {
    u = 0xFEDCBA98ul;
    s = -1985229329L; /* 0x89ABCDEF */

    /* Constant counts 1..31 exercise the inline wide-shift path. */
    TEST_COUNT(1);
    TEST_COUNT(2);
    TEST_COUNT(3);
    TEST_COUNT(4);
    TEST_COUNT(5);
    TEST_COUNT(6);
    TEST_COUNT(7);
    TEST_COUNT(8);
    TEST_COUNT(9);
    TEST_COUNT(10);
    TEST_COUNT(11);
    TEST_COUNT(12);
    TEST_COUNT(13);
    TEST_COUNT(14);
    TEST_COUNT(15);
    TEST_COUNT(16);
    TEST_COUNT(17);
    TEST_COUNT(18);
    TEST_COUNT(19);
    TEST_COUNT(20);
    TEST_COUNT(21);
    TEST_COUNT(22);
    TEST_COUNT(23);
    TEST_COUNT(24);
    TEST_COUNT(25);
    TEST_COUNT(26);
    TEST_COUNT(27);
    TEST_COUNT(28);
    TEST_COUNT(29);
    TEST_COUNT(30);
    TEST_COUNT(31);

    /* A non-constant count takes the __krc_shr32/__krc_sar32/__krc_shl32
       helpers instead of the inline path. */
    volatile unsigned int count = 13;
    check((u >> count) == expected_u_right[13], 94);
    check((s >> count) == expected_s_right[13], 95);
    check((u << count) == expected_u_left[13], 96);

    printf("shift %ld %ld %ld\n", (long)(u >> 5), (long)(s >> 5),
           (long)(u >> 17));
    return failures == 0 ? 0 : 1;
}
