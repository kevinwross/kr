/*
 * Compound assignments to integral bit-fields. C 6.5.16.2 applies the operator
 * as if written `E1 = E1 op E2`: the bit-field promotes by its width, the
 * operation runs in the promoted or common type, and the result converts back
 * to the field without disturbing its neighbours. The bug this pins treated the
 * compound operator as a plain assignment, so `x.ub += 2` wrote 2 and
 * `x.sb /= 2` wrote 2 regardless of the old value.
 *
 * The unsigned 16-bit field shows the target-dependent promotion: on KR216 an
 * `unsigned int : 16` field promotes to unsigned int (int is 16 bits and cannot
 * represent its values), on the 32-bit targets it promotes to int.
 *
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

static volatile int vint;
static int rt_int(int value) {
    vint = value;
    return vint;
}

#if defined(__kr216__)
#define INT_FULL_BITS 16
#define FULL_MAX_HALF 0x7FFFu
#define FULL_MAX 0xFFFFu
#else
#define INT_FULL_BITS 32
#define FULL_MAX_HALF 0x7FFFFFFFu
#define FULL_MAX 0xFFFFFFFFu
#endif

struct bits {
    unsigned int ub3 : 3;
    int sb4 : 4;
    unsigned int ub5 : 5;
};

struct width_bits {
    unsigned int ub16 : 16;
    int sb16 : 16;
};

struct full_bits {
    unsigned int ufull : INT_FULL_BITS;
    int sfull : INT_FULL_BITS;
};

struct small_bits {
    unsigned char a : 3;
    signed char b : 4;
    unsigned short c : 5;
    short d : 6;
};

int main(void) {
    struct bits x;
    x.ub3 = 0;
    x.sb4 = 0;
    x.ub5 = 0;

    /* Every operator runs on the promoted values and converts back. */
    x.ub3 = 3;
    x.sb4 = -2;
    x.ub5 = 17;
    x.ub3 += 2;
    CHECK(x.ub3 == 5, 1);
    CHECK(x.sb4 == -2, 2);
    CHECK(x.ub5 == 17, 3);
    x.ub3 = 7;
    x.ub3 += 2;
    CHECK(x.ub3 == 1, 4);
    x.ub3 = 3;
    x.ub3 -= 5;
    CHECK(x.ub3 == 6, 5);
    x.ub3 = 5;
    x.ub3 *= 3;
    CHECK(x.ub3 == 7, 6);
    x.ub3 = 7;
    x.ub3 /= 2;
    CHECK(x.ub3 == 3, 7);
    x.ub3 = 7;
    x.ub3 %= 3;
    CHECK(x.ub3 == 1, 8);
    x.ub3 = 1;
    x.ub3 <<= 2;
    CHECK(x.ub3 == 4, 9);
    x.ub3 = 7;
    x.ub3 >>= 1;
    CHECK(x.ub3 == 3, 10);
    x.ub3 = 5;
    x.ub3 &= 3;
    CHECK(x.ub3 == 1, 11);
    x.ub3 = 2;
    x.ub3 |= 5;
    CHECK(x.ub3 == 7, 12);
    x.ub3 = 5;
    x.ub3 ^= 3;
    CHECK(x.ub3 == 6, 13);

    /* The unsigned field promotes to int even though its declared type is
       unsigned: 3 / -1 is -3, converted back to the 3-bit field as 5. */
    x.ub3 = 3;
    x.ub3 /= -1;
    CHECK(x.ub3 == 5, 14);
    x.ub3 = 7;
    x.ub3 += -10;
    CHECK(x.ub3 == 5, 15);

    /* Signed fields run signed division, remainder and arithmetic shift. */
    x.sb4 = -2;
    x.sb4 /= 2;
    CHECK(x.sb4 == -1, 16);
    x.sb4 = -7;
    x.sb4 %= 2;
    CHECK(x.sb4 == -1, 17);
    x.sb4 = -3;
    x.sb4 >>= 1;
    CHECK(x.sb4 == -2, 18);
    x.sb4 = -5;
    x.sb4 += 2;
    CHECK(x.sb4 == -3, 19);
    x.sb4 = 3;
    x.sb4 -= 6;
    CHECK(x.sb4 == -3, 20);
    x.sb4 = -3;
    x.sb4 *= 2;
    CHECK(x.sb4 == -6, 21);
    x.sb4 = 5;
    x.sb4 &= 3;
    CHECK(x.sb4 == 1, 22);
    x.sb4 = 4;
    x.sb4 |= 3;
    CHECK(x.sb4 == 7, 23);
    x.sb4 = 7;
    x.sb4 ^= 5;
    CHECK(x.sb4 == 2, 24);

    /* A wider field keeps its neighbours intact through every operation. */
    x.ub3 = 7;
    x.sb4 = -2;
    x.ub5 = 17;
    x.ub5 += 3;
    CHECK(x.ub5 == 20, 25);
    CHECK(x.ub3 == 7, 26);
    CHECK(x.sb4 == -2, 27);
    x.ub5 = 20;
    x.ub5 %= 7;
    CHECK(x.ub5 == 6, 28);
    x.ub5 = 3;
    x.ub5 <<= 3;
    CHECK(x.ub5 == 24, 29);
    x.ub5 = 20;
    x.ub5 -= 25;
    CHECK(x.ub5 == 27, 30);
    CHECK(x.ub3 == 7, 31);
    CHECK(x.sb4 == -2, 32);

    /* The value of a bit-field assignment expression is the stored field. */
    x.ub3 = 7;
    CHECK((int)(x.ub3 += 2) == 1, 33);
    CHECK(x.ub3 == 1, 34);
    x.sb4 = -2;
    CHECK((int)(x.sb4 /= 2) == -1, 35);
    CHECK(x.sb4 == -1, 36);
    x.ub5 = 20;
    CHECK((int)(x.ub5 %= 7) == 6, 37);
    CHECK(x.ub5 == 6, 38);
    x.ub3 = 0;
    CHECK((int)(x.ub3 = 9) == 1, 39);
    CHECK(x.ub3 == 1, 40);

    /* A 16-bit unsigned field: unsigned int on KR216, int on KR32/KR232. */
    struct width_bits w;
    w.ub16 = 0;
    w.sb16 = 0;
    w.ub16 = 3;
    w.ub16 /= -1;
#if defined(__kr216__)
    CHECK(w.ub16 == 0, 41);
#else
    CHECK(w.ub16 == 0xFFFFu - 2u, 41);
#endif
    w.ub16 = 65535;
    w.ub16 >>= 1;
    CHECK(w.ub16 == 32767, 42);
    w.ub16 = 40000;
    w.ub16 += 30000;
    CHECK(w.ub16 == 4464, 43);
    w.sb16 = -2;
    w.sb16 /= 2;
    CHECK(w.sb16 == -1, 44);
    w.sb16 = -1000;
    w.sb16 %= 3;
    CHECK(w.sb16 == -1, 45);
    CHECK(w.ub16 == 4464, 46);
    CHECK(w.sb16 == -1, 47);

    /* Full-width fields: an unsigned field equal to int's width promotes to
       unsigned int and shifts logically; a signed field shifts arithmetically. */
    struct full_bits f;
    f.ufull = 0;
    f.sfull = 0;
    f.ufull = FULL_MAX;
    f.ufull >>= 1;
    CHECK(f.ufull == FULL_MAX_HALF, 48);
    f.sfull = -1;
    f.sfull >>= 1;
    CHECK(f.sfull == -1, 49);
    f.ufull = 0;
    f.ufull -= 1;
    CHECK(f.ufull == FULL_MAX, 50);
    f.ufull = 3;
    f.ufull /= -1;
    CHECK(f.ufull == 0, 51);
    f.sfull = -100;
    f.sfull /= 2;
    CHECK(f.sfull == -50, 52);
    f.sfull = -100;
    f.sfull %= 3;
    CHECK(f.sfull == -1, 53);
    f.ufull = 7;
    CHECK((unsigned int)(f.ufull *= 1000) == (unsigned int)(7000u & FULL_MAX), 54);

    /* A floating right operand makes the operation floating, then the result
       converts back to the field; the field does not just take the RHS. */
    x.ub3 = 3;
    x.ub3 *= 1.5;
    CHECK(x.ub3 == 4, 55);
    x.sb4 = -3;
    x.sb4 /= 1.5;
    CHECK(x.sb4 == -2, 56);
    x.ub5 = 20;
    x.ub5 -= 3.75;
    CHECK(x.ub5 == 16, 57);

    /* Narrow declared bit-field types use their own width for the promoted
       operation, and a signed field sign-extends before the operator. */
    struct small_bits sb;
    sb.a = 3;
    sb.b = -2;
    sb.c = 17;
    sb.d = -5;
    sb.a += 2;
    sb.b /= 2;
    sb.c += 3;
    sb.d -= 2;
    CHECK(sb.a == 5, 58);
    CHECK(sb.b == -1, 59);
    CHECK(sb.c == 20, 60);
    CHECK(sb.d == -7, 61);
    CHECK((int)(~sb.b) == 0, 62);
    CHECK((int)(~sb.d) == 6, 63);
    sb.a = 7;
    sb.a += 2;
    CHECK(sb.a == 1, 64);

    /* Summary values are the same on every target. */
    x.ub3 = 5;
    x.sb4 = -1;
    x.ub5 = 12;
    f.ufull = 3;
    f.sfull = -2;
    printf("bitfield %u %d %u %u %d\n", (unsigned)x.ub3, (int)x.sb4,
           (unsigned)x.ub5, (unsigned)f.ufull, (int)f.sfull);
    return failures == 0 ? 0 : 1;
}
