/*
 * 32-bit long bit-fields at nonzero bit offsets.
 *
 * KR216 stores a 32-bit long in two 16-bit words; a field starting at bit 12
 * (or any offset 1..15) reads through the wide logical/arithmetic right shift.
 * The original reproducer `struct { unsigned long a:12; unsigned long b:12; }`
 * printed `lb 5 82 82` before the wide right-shift carry was fixed; the correct
 * output is `lb 5 2 2`.
 *
 * Expected transcript: lb 5 2 2
 * A failure prints FAIL <line> and makes main return nonzero.
 */

#include <stdio.h>

static int failures;
static void check(int condition, int line) {
    if (condition == 0) {
        failures++;
        printf("FAIL %d\n", line);
    }
}
#define CHECK(expression, id) check((expression), (id))

struct Pair {
    unsigned long a : 12;
    unsigned long b : 12;
};

struct Packed {
    unsigned long low : 12;
    unsigned long mid : 12;
    unsigned long high : 8;
};

struct SignedPacked {
    signed long a : 8;
    signed long b : 8;
    signed long c : 8;
    signed long d : 8;
};

static volatile int vzero = 0;

int main(void) {
    /* The exact task-189 reproducer: a=5, b=2, plus a conditional read. */
    struct Pair pair;
    pair.a = 5;
    pair.b = 2;
    const int cond = vzero;
    const long ra = (long)pair.a;
    const long rb = (long)pair.b;
    const long rcond = (long)(cond ? pair.a : pair.b);
    printf("lb %ld %ld %ld\n", ra, rb, rcond);
    CHECK(ra == 5, __LINE__);
    CHECK(rb == 2, __LINE__);
    CHECK(rcond == 2, __LINE__);
    CHECK((long)(~(cond ? pair.a : pair.b)) == -3, __LINE__);

    /* Every field is at a different nonzero offset; writing one must preserve
       the others, and reading mid (offset 12) and high (offset 24) must deliver
       the exact field values. */
    struct Packed packed;
    packed.low = 0xABC;
    packed.mid = 0x123;
    packed.high = 0x5A;
    CHECK((long)packed.low == 0xABC, __LINE__);
    CHECK((long)packed.mid == 0x123, __LINE__);
    CHECK((long)packed.high == 0x5A, __LINE__);
    packed.mid = 0x456;
    CHECK((long)packed.low == 0xABC, __LINE__);
    CHECK((long)packed.mid == 0x456, __LINE__);
    CHECK((long)packed.high == 0x5A, __LINE__);
    packed.low = 0x321;
    CHECK((long)packed.low == 0x321, __LINE__);
    CHECK((long)packed.mid == 0x456, __LINE__);
    CHECK((long)packed.high == 0x5A, __LINE__);

    /* Signed 8-bit fields at offsets 0, 8, 16 and 24 sign-extend correctly. */
    struct SignedPacked signed_packed;
    signed_packed.a = -1;
    signed_packed.b = -2;
    signed_packed.c = 3;
    signed_packed.d = -128;
    CHECK((long)signed_packed.a == -1, __LINE__);
    CHECK((long)signed_packed.b == -2, __LINE__);
    CHECK((long)signed_packed.c == 3, __LINE__);
    CHECK((long)signed_packed.d == -128, __LINE__);
    signed_packed.b = 127;
    CHECK((long)signed_packed.a == -1, __LINE__);
    CHECK((long)signed_packed.b == 127, __LINE__);
    CHECK((long)signed_packed.c == 3, __LINE__);
    CHECK((long)signed_packed.d == -128, __LINE__);
    signed_packed.c = -128;
    CHECK((long)signed_packed.a == -1, __LINE__);
    CHECK((long)signed_packed.b == 127, __LINE__);
    CHECK((long)signed_packed.c == -128, __LINE__);
    CHECK((long)signed_packed.d == -128, __LINE__);

    return failures == 0 ? 0 : 1;
}

