/*
 * C integer promotions in sub-word compound assignments and binary
 * expressions on the KR machines. A compound assignment applies the operator
 * as if the expression were written E1 = E1 op E2: char and short operands
 * promote before the operation and the result converts back to the left
 * operand's type. The bug this pins ran the operation in the storage type, so
 * `signed char b = -1; b >>= 1;` was 127 and `unsigned short us = 65535;
 * us >>= 1;` was -1 on KR216.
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
static volatile long vlong;
static long rt_long(long value) {
    vlong = value;
    return vlong;
}

int main(void) {
    CHECK(sizeof(signed char) == 1, 0);
    CHECK(sizeof(unsigned char) == 1, 1);
    CHECK(sizeof(short) == 2, 2);
    CHECK(sizeof(unsigned short) == 2, 3);

    /* Plain expressions promote before the operator: controls for the
       compound cases below. */
    signed char plain_s = (signed char)rt_int(255);
    unsigned char plain_u = (unsigned char)rt_int(255);
    signed short plain_sh = (signed short)rt_long(65535);
    unsigned short plain_us = (unsigned short)rt_long(65535);
    CHECK((plain_s >> 1) == -1, 4);
    CHECK((plain_s / 2) == 0, 5);
    CHECK((plain_s % 2) == -1, 6);
    CHECK((plain_u >> 1) == 127, 7);
    CHECK((plain_u / 2) == 127, 8);
    CHECK((plain_sh >> 1) == -1, 9);
    CHECK((plain_sh / 2) == 0, 10);
    CHECK((plain_us >> 1) == 32767, 11);
    CHECK((plain_us / 2) == 32767, 12);

    /* A char or short operand promotes before a wider operand converts the
       operation; arithmetic stays at the wider type's width. */
    long wide = rt_long(70000);
    long mixed_u = (unsigned char)rt_int(250) + wide;
    long mixed_s = (signed char)rt_int(255) + wide;
    long mixed_us = wide + (unsigned short)rt_long(65535);
    CHECK(mixed_u == 70250L, 13);
    CHECK(mixed_s == 69999L, 14);
    CHECK(mixed_us == 135535L, 15);

    signed char s;
    unsigned char u;
    signed short sh;
    unsigned short us;
    int r;

    /* signed char >>= and /= (the reported regression). */
    s = (signed char)rt_int(255);
    s >>= 1;
    CHECK(s == -1, 20);
    s = (signed char)rt_int(255);
    s /= 2;
    CHECK(s == 0, 21);
    s = (signed char)rt_int(255);
    s %= 2;
    CHECK(s == -1, 22);
    s = (signed char)rt_int(255);
    s >>= 2;
    CHECK(s == -1, 23);
    s = (signed char)rt_int(253);
    s >>= 1;
    CHECK(s == -2, 24);
    s = (signed char)rt_int(130);
    s >>= 1;
    CHECK(s == -63, 25);
    s = (signed char)rt_int(130);
    s /= 2;
    CHECK(s == -63, 26);
    s = (signed char)rt_int(130);
    s %= 2;
    CHECK(s == 0, 27);
    s = (signed char)rt_int(0 - 100);
    s /= 3;
    CHECK(s == -33, 28);
    s = (signed char)rt_int(0 - 100);
    s %= 3;
    CHECK(s == -1, 29);

    /* signed char other compound ops run in int and convert back. */
    s = 120;
    s += 10;
    CHECK(s == -126, 30);
    s = 5;
    s -= 10;
    CHECK(s == -5, 31);
    s = (signed char)(0 - 1);
    s *= 3;
    CHECK(s == -3, 32);
    s = 3;
    s <<= 2;
    CHECK(s == 12, 33);
    s = 7;
    s &= 3;
    CHECK(s == 3, 34);
    s = 8;
    s |= 3;
    CHECK(s == 11, 35);
    s = 15;
    s ^= 6;
    CHECK(s == 9, 36);

    /* The compound-assignment expression value has the left operand's type. */
    s = (signed char)rt_int(255);
    r = (s >>= 1);
    CHECK(r == -1, 37);
    s = 120;
    r = (s += 10);
    CHECK(r == -126, 38);
    s = 100;
    r = (s /= 300);
    CHECK(r == 0, 39);
    s = (signed char)rt_int(0 - 100);
    r = (s %= 300);
    CHECK(r == -100, 40);

    /* unsigned char all compound ops. */
    u = 250;
    u += 10;
    CHECK(u == 4, 41);
    u = 250;
    u -= 255;
    CHECK(u == 251, 42);
    u = 200;
    u *= 2;
    CHECK(u == 144, 43);
    u = 255;
    u /= 2;
    CHECK(u == 127, 44);
    u = 255;
    u %= 10;
    CHECK(u == 5, 45);
    u = 1;
    u <<= 7;
    CHECK(u == 128, 46);
    u = 0xFF;
    u >>= 1;
    CHECK(u == 127, 47);
    u = 0xAA;
    u &= 0x0F;
    CHECK(u == 0x0A, 48);
    u = 0x80;
    u |= 0x01;
    CHECK(u == 0x81, 49);
    u = 0xFF;
    u ^= 0x0F;
    CHECK(u == 0xF0, 50);
    u = 250;
    r = (u += 10);
    CHECK(r == 4, 51);

    /* signed short compound ops. */
    sh = (signed short)rt_long(65535);
    sh >>= 1;
    CHECK(sh == -1, 52);
    sh = (signed short)rt_long(65535);
    sh /= 2;
    CHECK(sh == 0, 53);
    sh = (signed short)rt_long(65535);
    sh %= 2;
    CHECK(sh == -1, 54);
    sh = (signed short)rt_long(65535);
    sh >>= 2;
    CHECK(sh == -1, 55);
    sh = (signed short)rt_long(65533);
    sh >>= 1;
    CHECK(sh == -2, 56);
    sh = (signed short)rt_long(0 - 1000);
    sh /= 3;
    CHECK(sh == -333, 57);
    sh = (signed short)rt_long(0 - 1000);
    sh %= 3;
    CHECK(sh == -1, 58);
    sh = 20000;
    sh += 10000;
    CHECK(sh == 30000, 59);
    sh = 20000;
    sh -= 10000;
    CHECK(sh == 10000, 60);
    sh = (signed short)rt_long(65535);
    sh *= 3;
    CHECK(sh == -3, 61);
    sh = 1000;
    sh <<= 3;
    CHECK(sh == 8000, 62);
    sh = 2;
    sh <<= 12;
    CHECK(sh == 8192, 63);
    sh = (signed short)rt_long(65535);
    sh &= 0x00FF;
    CHECK(sh == 255, 64);
    sh = 0x1234;
    sh |= 0x00F0;
    CHECK(sh == 0x12F4, 65);
    sh = 0x1234;
    sh ^= 0x00FF;
    CHECK(sh == 0x12CB, 66);
    sh = (signed short)rt_long(65535);
    r = (sh >>= 1);
    CHECK(r == -1, 67);
    sh = 20000;
    r = (sh += 10000);
    CHECK(r == 30000, 68);

    /* unsigned short compound ops; the right operand must not be narrowed to
       the left operand's type before the operation. */
    us = (unsigned short)rt_long(65535);
    us >>= 1;
    CHECK(us == 32767, 69);
    us = (unsigned short)rt_long(65535);
    us /= 2;
    CHECK(us == 32767, 70);
    us = (unsigned short)rt_long(65535);
    us %= 10;
    CHECK(us == 5, 71);
    us = 40000;
    us += 30000;
    CHECK(us == 4464, 72);
    us = 30000;
    us <<= 2;
    CHECK(us == 54464, 73);
    us = (unsigned short)rt_long(65535);
    us -= 2;
    CHECK(us == 65533, 74);
    us = (unsigned short)rt_long(65535);
    us *= 2;
    CHECK(us == 65534, 75);
    us = 0xABCD;
    us &= 0x00FF;
    CHECK(us == 0x00CD, 76);
    us = 0x1234;
    us |= 0x8000;
    CHECK(us == 0x9234, 77);
    us = 0xFFFF;
    us ^= 0x0F0F;
    CHECK(us == 0xF0F0, 78);
    us = 1;
    us -= 2;
    CHECK(us == 65535, 79);
    us = (unsigned short)rt_long(65535);
    r = (us >>= 1);
    CHECK(r == 32767, 80);
    us = 40000;
    r = (us += 30000);
    CHECK(r == 4464, 81);
    us = 40000;
    us /= 70000;
    CHECK(us == 0, 82);
    us = 40000;
    us %= 70000;
    CHECK(us == 40000, 83);

    printf("compound ok\n");
    return failures == 0 ? 0 : 1;
}
