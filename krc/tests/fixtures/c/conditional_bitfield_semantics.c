/*
 * Conditional-expression bit-field promotion.
 *
 * C11 6.5.15p4 applies the usual arithmetic conversions to the two arithmetic
 * operands: a bit-field operand promotes by its width (6.3.1.1p2) before the
 * common type is chosen. The result is an ordinary value of that common type,
 * not the declared type Sema may have named, so unary +, - and ~ and later
 * binary operators must see the width-promoted type.
 *
 * On KR216 an `unsigned int:3` public operand promotes to `int` (16 bits), so
 * `~(cond ? x.ub : y.ub)` with y.ub = 2 is -3, not the unsigned 16-bit 65533.
 * An `unsigned int:16` operand promotes to `unsigned int` on KR216 instead, so
 * that conditional stays unsigned and complements to 65533.
 *
 * Expected transcript: condbit -3 -2 4 0 -2 1 -3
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

struct Bits {
    unsigned int ub : 3;
    unsigned int ub2 : 3;
    int sb : 4;
    unsigned int ub16 : 16;
};

struct SignedShortBits {
    signed short a : 4;
    signed short b : 4;
};

struct MixedShortBits {
    signed short a : 4;
    unsigned short b : 4;
};

struct BoolBits {
    _Bool a : 1;
    _Bool b : 1;
};

/* Single-field structs keep the field at bit offset zero. */
struct Long12Bit {
    unsigned long v : 12;
};

struct Long16Bit {
    unsigned long v : 16;
};

static volatile int vzero = 0;
static volatile int vone = 1;

int main(void) {
    struct Bits x;
    struct Bits y;
    struct Bits z;
    x.ub = 5;
    x.ub2 = 3;
    x.sb = -5;
    x.ub16 = 5;
    y.ub = 2;
    y.ub2 = 1;
    y.sb = 2;
    y.ub16 = 2;
    z.ub = 2;
    z.ub2 = 2;
    z.sb = 2;
    z.ub16 = 2;

    const int c = vzero;
    const int one = vone;

    /* Both public fields promote to int on every target. */
    CHECK((long)(~(c ? x.ub : y.ub)) == -3, 1);
    CHECK((long)(-(c ? x.ub : y.ub)) == -2, 2);
    CHECK((long)(+(c ? x.ub : y.ub)) == 2, 3);
    CHECK((long)(~(one ? x.ub : y.ub)) == -6, 4);
    CHECK((long)(-(one ? x.ub : y.ub)) == -5, 5);
    CHECK((long)((c ? x.ub : y.ub) / -1) == -2, 6);
    CHECK((long)((c ? x.ub : y.ub) > -1) == 1, 7);

    /* A signed field and an unsigned 3-bit field both promote to int. */
    CHECK((long)(~(c ? x.sb : y.ub)) == -3, 8);
    CHECK((long)(~(one ? x.sb : y.ub)) == 4, 9);
    CHECK((long)(-(one ? x.sb : y.ub)) == 5, 10);

    /* Bit-field and non-bit-field int operands share the same common type. */
    CHECK((long)(~(c ? x.ub : -1)) == 0, 11);
    CHECK((long)(~(one ? x.ub : -1)) == -6, 12);
    CHECK((long)(c ? x.ub : -1) == -1, 13);
    CHECK((long)(one ? x.ub : -1) == 5, 14);

    /* Nested conditionals promote at each level. */
    CHECK((long)(~(c ? (one ? x.ub : y.ub) : z.ub)) == -3, 15);
    CHECK((long)(~(c ? (one ? x.ub : y.ub) : x.sb)) == 4, 16);

    /* A 16-bit unsigned field is unsigned int on KR216, int on 32-bit int. */
    const long not16 = (long)(~(c ? x.ub16 : y.ub16));
    const long neg16 = (long)(-(c ? x.ub16 : y.ub16));
    const long div16 = (long)((c ? x.ub16 : y.ub16) / -1);
#if defined(__kr216__)
    CHECK(not16 == 65533, 17);
    CHECK(neg16 == 65534, 18);
    CHECK(div16 == 0, 19);
#else
    CHECK(not16 == -3, 17);
    CHECK(neg16 == -2, 18);
    CHECK(div16 == -2, 19);
#endif

    /* Signed short bit-fields promote to the target's int. */
    struct SignedShortBits ss;
    ss.a = -5;
    ss.b = 2;
    CHECK((long)(~(c ? ss.a : ss.b)) == -3, 20);
    CHECK((long)(~(one ? ss.a : ss.b)) == 4, 21);

    /* A 4-bit unsigned short field fits int, so mixed signed/unsigned short
       fields with these widths still promote to the signed target int. */
    struct MixedShortBits ms;
    ms.a = -5;
    ms.b = 2;
    CHECK((long)(~(c ? ms.a : ms.b)) == -3, 22);
    CHECK((long)(~(one ? ms.a : ms.b)) == 4, 23);

    /* A 3-bit field mixed with a 16-bit field: unsigned on KR216. */
    const long mixed_width = (long)(~(c ? x.ub : y.ub16));
#if defined(__kr216__)
    CHECK(mixed_width == 65533, 24);
#else
    CHECK(mixed_width == -3, 24);
#endif

    /* _Bool bit-fields promote to int despite their one-bit declared type. */
    struct BoolBits bb;
    bb.a = 1;
    bb.b = 0;
    CHECK((long)(~(c ? bb.a : bb.b)) == -1, 25);
    CHECK((long)(~(one ? bb.a : bb.b)) == -2, 26);

    /* A declared unsigned long field still promotes by width: width 12 is
       signed int everywhere, width 16 is unsigned int only on KR216. */
    struct Long12Bit l12x;
    struct Long12Bit l12y;
    l12x.v = 5;
    l12y.v = 2;
    CHECK((long)(~(c ? l12x.v : l12y.v)) == -3, 27);
    CHECK((long)(-(c ? l12x.v : l12y.v)) == -2, 28);
    struct Long16Bit l16x;
    struct Long16Bit l16y;
    l16x.v = 5;
    l16y.v = 2;
    const long not_long16 = (long)(~(c ? l16x.v : l16y.v));
    const long neg_long16 = (long)(-(c ? l16x.v : l16y.v));
#if defined(__kr216__)
    CHECK(not_long16 == 65533, 29);
    CHECK(neg_long16 == 65534, 30);
#else
    CHECK(not_long16 == -3, 29);
    CHECK(neg_long16 == -2, 30);
#endif

    printf("condbit %ld %ld %ld %ld %ld %ld %ld\n",
           (long)(~(c ? x.ub : y.ub)),
           (long)(-(c ? x.ub : y.ub)),
           (long)(~(one ? x.sb : y.ub)),
           (long)(~(c ? x.ub : -1)),
           (long)((c ? x.ub : y.ub) / -1),
           (long)((c ? x.ub : y.ub) > -1),
           (long)(~(c ? (one ? x.ub : y.ub) : z.ub)));
    return failures == 0 ? 0 : 1;
}
