/*
 * C integer promotions for unary +, - and ~ on sub-word operands. C 6.5.3.3
 * applies the integer promotions of 6.3.1.1 before the operator, so a char,
 * short or _Bool operand is widened to int (or unsigned int where int cannot
 * represent all its values) before the result is formed. The bug this pins ran
 * the operator in the storage type: `~(unsigned char)0` was a zero-extended
 * 255 rather than -1, and `-(signed char)-128` stayed -128.
 *
 * The signed/unsigned short expectations differ on KR216 because its 16-bit
 * int cannot represent all unsigned short values, so unsigned short promotes
 * to unsigned int there. The cross-block CSE regression shape lives in
 * cross_block_cse.c.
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

/* C's integer promotions determine the type, not merely the value, of a unary
   expression: char, short and _Bool operands yield int-sized results. */
_Static_assert(sizeof(+(unsigned char)0) == sizeof(int), "unary plus promotes");
_Static_assert(sizeof(~(unsigned char)0) == sizeof(int), "bitwise not promotes");
_Static_assert(sizeof(-(signed char)0) == sizeof(int), "unary minus promotes");
_Static_assert(sizeof(~(_Bool)1) == sizeof(int), "bool bitwise not promotes");
_Static_assert(sizeof(-(unsigned short)0) == sizeof(int), "short minus promotes");
_Static_assert(sizeof(+(signed short)0) == sizeof(int), "short plus promotes");

int main(void) {
    unsigned char u0 = (unsigned char)rt_int(0);
    unsigned char u80 = (unsigned char)rt_int(0x80);
    unsigned char uff = (unsigned char)rt_int(0xFF);
    signed char s0 = (signed char)rt_int(0);
    signed char sneg1 = (signed char)rt_int(0xFF);
    signed char smin = (signed char)rt_int(0x80);
    signed char s127 = (signed char)rt_int(127);
    _Bool bt = (_Bool)rt_int(1);
    _Bool bf = (_Bool)rt_int(0);
    signed short ssmin = (signed short)rt_long(0x8000);
    signed short ssneg1 = (signed short)rt_long(0xFFFF);
    signed short sspos = (signed short)rt_long(0x7FFF);
    unsigned short us0 = (unsigned short)rt_long(0);
    unsigned short us8000 = (unsigned short)rt_long(0x8000);
    unsigned short usffff = (unsigned short)rt_long(0xFFFF);

    /* unsigned char: the result is an int, so a zero-extended byte cannot
       stand in for the arithmetic value. */
    CHECK((int)(~u0) == -1, 1);
    CHECK((int)(~u80) == -129, 2);
    CHECK((int)(~uff) == -256, 3);
    CHECK((int)(-u0) == 0, 4);
    CHECK((int)(-u80) == -128, 5);
    CHECK((int)(-uff) == -255, 6);
    CHECK((int)(+u80) == 128, 7);

    /* signed char: sign extension precedes the operator, so the minimum byte
       negates to 128 rather than staying -128. */
    CHECK((int)(~s0) == -1, 8);
    CHECK((int)(~sneg1) == 0, 9);
    CHECK((int)(~smin) == 127, 10);
    CHECK((int)(~s127) == -128, 11);
    CHECK((int)(-s0) == 0, 12);
    CHECK((int)(-sneg1) == 1, 13);
    CHECK((int)(-smin) == 128, 14);
    CHECK((int)(-s127) == -127, 15);
    CHECK((int)(+smin) == -128, 16);

    /* _Bool promotes to int: ~true is -2, not a one-bit complement. */
    CHECK((int)(~bt) == -2, 17);
    CHECK((int)(-bt) == -1, 18);
    CHECK((int)(+bt) == 1, 19);
    CHECK((int)(~bf) == -1, 20);
    CHECK((int)(-bf) == 0, 21);
    CHECK((int)(+bf) == 0, 22);

    /* signed short promotes to int. Avoid negating -32768 on KR216, where int
       is 16 bits and the result would not be representable. */
    CHECK((int)(~ssmin) == 32767, 23);
    CHECK((int)(-ssneg1) == 1, 24);
    CHECK((int)(-sspos) == -32767, 25);
    CHECK((int)(~sspos) == -32768, 26);
    CHECK((int)(+ssneg1) == -1, 27);

    /* unsigned short promotes to unsigned int on KR216 and to int on the
       32-bit targets, so the same operand has a target-dependent result. */
#if defined(__kr216__)
    CHECK((long)(~us0) == 65535L, 28);
    CHECK((long)(-us0) == 0L, 29);
    CHECK((long)(+us0) == 0L, 30);
    CHECK((long)(-us8000) == 32768L, 31);
    CHECK((long)(~us8000) == 32767L, 32);
    CHECK((long)(-usffff) == 1L, 33);
    CHECK((long)(~usffff) == 0L, 34);
    CHECK((long)(+usffff) == 65535L, 35);
#else
    CHECK((long)(~us0) == -1L, 28);
    CHECK((long)(-us0) == 0L, 29);
    CHECK((long)(+us0) == 0L, 30);
    CHECK((long)(-us8000) == -32768L, 31);
    CHECK((long)(~us8000) == -32769L, 32);
    CHECK((long)(-usffff) == -65535L, 33);
    CHECK((long)(~usffff) == -65536L, 34);
    CHECK((long)(+usffff) == 65535L, 35);
#endif

    printf("unary %d %d %d %d %d %d\n", (int)(~u0), (int)(~u80),
           (int)(-u80), (int)(-smin), (int)(~smin), (int)(-bt));
    return failures == 0 ? 0 : 1;
}
