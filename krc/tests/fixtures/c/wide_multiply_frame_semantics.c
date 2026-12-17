/*
 * KR216 32-bit multiply in near and far frame slots.
 *
 * A 32-bit multiply stores its high word from R7. Far frame stores need an
 * address scratch, so when the result slot is above SP+127 the low-word store
 * used to clobber R7 before the high word was stored. The far_product function
 * takes 64 two-byte parameters, which places every SSA result slot at
 * SP+128 or above; the near_product function keeps its multiply result near
 * the frame top.
 *
 * Expected transcript: mul 239313645 239313645 -26505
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
#define CHECK(expression, id) check((expression), (id))

static unsigned long near_unsigned(unsigned int a, unsigned int b) {
    return (unsigned long)a * (unsigned long)b;
}

static long near_signed(unsigned int a, unsigned int b) {
    return (long)(short)a * (long)(short)b;
}

/* 64 parameters reserve SP+0..SP+127, so the multiply result is a far slot. */
static unsigned long far_unsigned(unsigned int p0, unsigned int p1, unsigned int p2, unsigned int p3, unsigned int p4, unsigned int p5, unsigned int p6, unsigned int p7, unsigned int p8, unsigned int p9, unsigned int p10, unsigned int p11, unsigned int p12, unsigned int p13, unsigned int p14, unsigned int p15, unsigned int p16, unsigned int p17, unsigned int p18, unsigned int p19, unsigned int p20, unsigned int p21, unsigned int p22, unsigned int p23, unsigned int p24, unsigned int p25, unsigned int p26, unsigned int p27, unsigned int p28, unsigned int p29, unsigned int p30, unsigned int p31, unsigned int p32, unsigned int p33, unsigned int p34, unsigned int p35, unsigned int p36, unsigned int p37, unsigned int p38, unsigned int p39, unsigned int p40, unsigned int p41, unsigned int p42, unsigned int p43, unsigned int p44, unsigned int p45, unsigned int p46, unsigned int p47, unsigned int p48, unsigned int p49, unsigned int p50, unsigned int p51, unsigned int p52, unsigned int p53, unsigned int p54, unsigned int p55, unsigned int p56, unsigned int p57, unsigned int p58, unsigned int p59, unsigned int p60, unsigned int p61, unsigned int p62, unsigned int p63) {
    return (unsigned long)p0 * (unsigned long)p63;
}

static long far_signed(unsigned int p0, unsigned int p1, unsigned int p2, unsigned int p3, unsigned int p4, unsigned int p5, unsigned int p6, unsigned int p7, unsigned int p8, unsigned int p9, unsigned int p10, unsigned int p11, unsigned int p12, unsigned int p13, unsigned int p14, unsigned int p15, unsigned int p16, unsigned int p17, unsigned int p18, unsigned int p19, unsigned int p20, unsigned int p21, unsigned int p22, unsigned int p23, unsigned int p24, unsigned int p25, unsigned int p26, unsigned int p27, unsigned int p28, unsigned int p29, unsigned int p30, unsigned int p31, unsigned int p32, unsigned int p33, unsigned int p34, unsigned int p35, unsigned int p36, unsigned int p37, unsigned int p38, unsigned int p39, unsigned int p40, unsigned int p41, unsigned int p42, unsigned int p43, unsigned int p44, unsigned int p45, unsigned int p46, unsigned int p47, unsigned int p48, unsigned int p49, unsigned int p50, unsigned int p51, unsigned int p52, unsigned int p53, unsigned int p54, unsigned int p55, unsigned int p56, unsigned int p57, unsigned int p58, unsigned int p59, unsigned int p60, unsigned int p61, unsigned int p62, unsigned int p63) {
    return (long)(short)p0 * (long)(short)p63;
}

#define MID62 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u

static unsigned long call_far_unsigned(unsigned int a, unsigned int b) {
    return far_unsigned(a, MID62, b);
}

static long call_far_signed(unsigned int a, unsigned int b) {
    return far_signed(a, MID62, b);
}

int main(void) {
    /* 0x2345 * 0x6789 = 0x0E43A2ED = 239313645, with a nonzero high word. */
    const unsigned long nu = near_unsigned(0x2345u, 0x6789u);
    const unsigned long fu = call_far_unsigned(0x2345u, 0x6789u);
    const long ns = near_signed(0x2345u, 0x6789u);
    const long fs = call_far_signed(0xFFFFu, 0x6789u); /* -1 * 26505 */
    printf("mul %ld %ld %ld\n", (long)nu, (long)fu, fs);
    CHECK(nu == 239313645UL, 1);
    CHECK(fu == 239313645UL, 2);
    CHECK(ns == 239313645L, 3);
    CHECK(fs == -26505L, 4);

    /* High-word boundary cases, near and far. */
    CHECK(near_unsigned(0xFFFFu, 0xFFFFu) == 0xFFFE0001UL, 5);
    CHECK(call_far_unsigned(0xFFFFu, 0xFFFFu) == 0xFFFE0001UL, 6);
    CHECK(call_far_unsigned(0xFFFFu, 0x8000u) == 0x7FFF8000UL, 7);
    CHECK(near_signed(0x8000u, 0x7FFFu) == -1073709056L, 8);
    CHECK(call_far_signed(0x8000u, 0x7FFFu) == -1073709056L, 9);

    return failures == 0 ? 0 : 1;
}
