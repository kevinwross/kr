/*
 * Non-bit-field compound assignments with a floating right operand.
 *
 * C 6.5.16.2 applies `E1 op= E2` as `E1 = E1 op E2`: the usual arithmetic
 * conversions choose a floating type when either operand is floating, the
 * operation runs in that type, and the result converts back to E1's type.
 * `int x = 3; x /= 1.5;` is therefore 2, not 3 / (int)1.5. A left operand that
 * is int, char, short, _Bool or float is covered, and bit-field left operands
 * keep their width-based handling.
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

struct bits {
    unsigned int ub : 3;
    int sb : 4;
    unsigned int ub5 : 5;
};

int main(void) {
    int x = 3;
    x /= 1.5;
    CHECK(x == 2, 1);
    x = 3;
    x *= 1.5;
    CHECK(x == 4, 2);
    x = 3;
    x -= 1.5;
    CHECK(x == 1, 3);
    x = 3;
    x += -0.5;
    CHECK(x == 2, 4);
    x = 10;
    x *= 0.25;
    CHECK(x == 2, 5);
    x = 7;
    x /= 2.0;
    CHECK(x == 3, 6);
    x = -7;
    x /= 1.5;
    CHECK(x == -4, 7);
    x = 7;
    x -= 3.5;
    CHECK(x == 3, 8);

    /* The compound-assignment expression has the converted left-type value. */
    x = 3;
    int r = (x /= 1.5);
    CHECK(r == 2, 9);
    CHECK(x == 2, 10);
    x = 10;
    r = (x *= 0.25);
    CHECK(r == 2, 11);
    CHECK(x == 2, 12);
    x = 3;
    r = (x -= 1.5);
    CHECK(r == 1, 13);
    CHECK(x == 1, 14);

    /* Narrow integer left operands convert the result back to their type. */
    signed char sc = 5;
    sc *= 1.5;
    CHECK(sc == 7, 15);
    sc = -5;
    sc /= 1.5;
    CHECK(sc == -3, 16);
    unsigned char uc = 5;
    uc *= 1.5;
    CHECK(uc == 7, 17);
    short s = 5;
    s /= 2.0;
    CHECK(s == 2, 18);
    unsigned short us = 5;
    us *= 1.5;
    CHECK(us == 7, 19);

    /* _Bool converts the floating result by truthiness, not truncation: 0.5
       is true and -0.5 is true, while 0.0 is false. */
    _Bool b = 1;
    b += 1.5;
    CHECK((int)b == 1, 20);
    b = 0;
    b += 1.5;
    CHECK((int)b == 1, 21);
    b = 1;
    b /= 2.0;
    CHECK((int)b == 1, 22);
    b = 1;
    b -= 1.0;
    CHECK((int)b == 0, 23);
    b = 0;
    b -= 0.5;
    CHECK((int)b == 1, 24);
    b = 1;
    b *= 0.0;
    CHECK((int)b == 0, 25);

    /* Floating left operands use the wider floating type for the operation. */
    float f = 1.0f;
    f += 0.5;
    CHECK(f == 1.5f, 26);
    f = 1.0f;
    f *= 2.5f;
    CHECK(f == 2.5f, 27);
    f = 1.0f;
    f /= 2;
    CHECK(f == 0.5f, 28);
    f = 1.0f;
    f += 1;
    CHECK(f == 2.0f, 29);
    f = 3.0f;
    f -= 1.5;
    CHECK(f == 1.5f, 30);
    double d = 1.0;
    d += 1.5f;
    CHECK(d == 2.5, 31);
    d = 1.0;
    d *= 0.5;
    CHECK(d == 0.5, 32);
    d = 3.0;
    d -= 1;
    CHECK(d == 2.0, 33);

    /* Bit-field left operands keep their width-based promotion for float RHS. */
    struct bits bf;
    bf.ub = 3;
    bf.sb = -3;
    bf.ub5 = 20;
    bf.ub *= 1.5;
    CHECK(bf.ub == 4, 34);
    CHECK(bf.sb == -3, 35);
    CHECK(bf.ub5 == 20, 36);
    bf.sb /= 1.5;
    CHECK(bf.sb == -2, 37);
    CHECK(bf.ub == 4, 38);
    bf.ub5 -= 3.75;
    CHECK(bf.ub5 == 16, 39);
    bf.ub = 7;
    bf.ub += 2.5;
    CHECK(bf.ub == 1, 40);
    CHECK(bf.sb == -2, 41);
    CHECK(bf.ub5 == 16, 42);

    /* Negative sub-word integer operands are promoted to int before the float
       conversion, and a float left operand converts an integer RHS the same
       way even though the left side already fixes the result type. */
    short sn = -5;
    sn /= 1.5;
    CHECK(sn == -3, 43);
    float fleft = 3.0f;
    signed char rhs = -5;
    fleft += rhs;
    CHECK(fleft == -2.0f, 44);
    double dleft = 3.0;
    dleft /= (signed char)-3;
    CHECK(dleft == -1.0, 45);

    /* A float op= double performs the operation in double and converts once. */
    float precise = 1.0f;
    precise += 0.1;
    CHECK(precise == (float)(1.0 + 0.1), 46);
    float precise2 = 0.1f;
    precise2 += 0.2;
    CHECK(precise2 == (float)(0.1f + 0.2), 47);

    /* Summary values are the same on every target. */
    int a = 3;
    a /= 1.5;
    int c = 10;
    c *= 0.25;
    float summary = 1.0f;
    summary += 0.5;
    printf("floatcompound %d %d %d\n", a, c, (int)(summary * 2.0f));
    return failures == 0 ? 0 : 1;
}
