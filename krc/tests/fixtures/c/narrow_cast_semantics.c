/*
 * Sub-word integer conversions on the KR machines: truncation, zero extension
 * and sign extension for i8, i16 and i1. The opening printf is the regression
 * reproducer: KR216 and KR232 used to print a=-1 b=256 c=257 and exit 1.
 * Later lines check casts of runtime values, of memory and through varargs.
 * A failed check prints a FAIL line and makes main return nonzero.
 *
 * `long` is 32 bits on every target. KR232 has no 64-bit integer, so the
 * long-long cases compile on KR32 and KR216 only.
 */

#include <stdio.h>

#if defined(__kr216__) || defined(__kr32__)
#define CHECK_LONG_LONG 1
#else
#define CHECK_LONG_LONG 0
#endif

static int failures;

static void check(int condition, int line) {
    if (condition == 0) {
        failures++;
        printf("FAIL line %d\n", line);
    }
}

#define CHECK(expression, line) check((expression), (line))

/* Keep an operand out of the constant path: a volatile store and load makes
   the cast lower from a register rather than from a literal. */
static int runtime_int(int value) {
    volatile int stored = value;
    return stored;
}

static long runtime_long(long value) {
    volatile long stored = value;
    return stored;
}

struct mixed_bytes {
    unsigned char u;
    signed char s;
    short ss;
    unsigned short us;
};

int main(void) {
    /* The reproducer. */
    unsigned char a = (unsigned char)(0 - 1);
    unsigned char b = (unsigned char)256;
    unsigned char c = (unsigned char)257;
    printf("a=%d b=%d c=%d\n", (int)a, (int)b, (int)c);
    CHECK(a == 255 && b == 0 && c == 1, __LINE__);

    /* Constant truncation to char and short. */
    unsigned char cu0 = (unsigned char)256;
    unsigned char cu1 = (unsigned char)257;
    unsigned char cu2 = (unsigned char)(0 - 1);
    signed char sc0 = (signed char)255;
    signed char sc1 = (signed char)128;
    unsigned short us0 = (unsigned short)65536;
    unsigned short us1 = (unsigned short)65537;
    unsigned short us2 = (unsigned short)(0 - 1);
    signed short ss0 = (signed short)32768;
    signed short ss1 = (signed short)65535;
    CHECK(cu0 == 0, __LINE__);
    CHECK(cu1 == 1, __LINE__);
    CHECK(cu2 == 255, __LINE__);
    CHECK(sc0 == -1, __LINE__);
    CHECK(sc1 == -128, __LINE__);
    CHECK(us0 == 0, __LINE__);
    CHECK(us1 == 1, __LINE__);
    CHECK(us2 == 65535, __LINE__);
    CHECK(ss0 == -32768, __LINE__);
    CHECK(ss1 == -1, __LINE__);

    /* Constant zero and sign extension, including to 32 and 64 bits. */
    CHECK((int)(unsigned char)255 == 255, __LINE__);
    CHECK((int)(signed char)255 == -1, __LINE__);
    CHECK((long)(unsigned char)255 == 255L, __LINE__);
    CHECK((long)(signed char)255 == -1L, __LINE__);
    CHECK((long)(unsigned short)65535 == 65535L, __LINE__);
    CHECK((long)(signed short)65535 == -1L, __LINE__);
    CHECK((unsigned long)(signed char)255 == 0xFFFFFFFFUL, __LINE__);
    CHECK((unsigned long)(signed short)65535 == 0xFFFFFFFFUL, __LINE__);
    CHECK((unsigned long)(unsigned short)65535 == 65535UL, __LINE__);

    /* Runtime truncation to char and short. */
    int neg = runtime_int(0 - 1);
    int v256 = runtime_int(256);
    int v257 = runtime_int(257);
    int v511 = runtime_int(511);
    long big0 = runtime_long(65536);
    long big1 = runtime_long(65537);
    long bigneg = runtime_long(0 - 1);
    long bigmask = runtime_long(65535);
    unsigned char rcu0 = (unsigned char)neg;
    unsigned char rcu1 = (unsigned char)v256;
    unsigned char rcu2 = (unsigned char)v257;
    unsigned char rcu3 = (unsigned char)v511;
    signed char rsc0 = (signed char)v256;
    signed char rsc1 = (signed char)v511;
    unsigned short rus0 = (unsigned short)big0;
    unsigned short rus1 = (unsigned short)big1;
    unsigned short rus2 = (unsigned short)bigneg;
    signed short rss0 = (signed short)big0;
    signed short rss1 = (signed short)bigmask;
    CHECK(rcu0 == 255, __LINE__);
    CHECK(rcu1 == 0, __LINE__);
    CHECK(rcu2 == 1, __LINE__);
    CHECK(rcu3 == 255, __LINE__);
    CHECK(rsc0 == 0, __LINE__);
    CHECK(rsc1 == -1, __LINE__);
    CHECK(rus0 == 0, __LINE__);
    CHECK(rus1 == 1, __LINE__);
    CHECK(rus2 == 65535, __LINE__);
    CHECK(rss0 == 0, __LINE__);
    CHECK(rss1 == -1, __LINE__);

    /* Runtime zero and sign extension to int and long. */
    signed char rs = (signed char)runtime_int(255);
    unsigned char ru = (unsigned char)runtime_int(255);
    signed short rss = (signed short)runtime_long(65535);
    unsigned short rus = (unsigned short)runtime_long(65535);
    CHECK(rs == -1, __LINE__);
    CHECK(ru == 255, __LINE__);
    CHECK((int)rs == -1, __LINE__);
    CHECK((int)ru == 255, __LINE__);
    CHECK((long)rs == -1L, __LINE__);
    CHECK((long)ru == 255L, __LINE__);
    CHECK((int)rss == -1, __LINE__);
    CHECK((long)rss == -1L, __LINE__);
    CHECK((long)rus == 65535L, __LINE__);
    CHECK((unsigned long)rs == 0xFFFFFFFFUL, __LINE__);
    CHECK((unsigned long)ru == 255UL, __LINE__);
    CHECK((unsigned long)rss == 0xFFFFFFFFUL, __LINE__);
    CHECK((unsigned long)rus == 65535UL, __LINE__);

    /* Plain char is signed on all three targets. */
    char plain_char = (char)runtime_int(255);
    CHECK((int)plain_char == -1, __LINE__);

#if CHECK_LONG_LONG
    /* Runtime extension to long long. */
    CHECK((long long)rs == -1LL, __LINE__);
    CHECK((long long)ru == 255LL, __LINE__);
    CHECK((long long)rss == -1LL, __LINE__);
    CHECK((long long)rus == 65535LL, __LINE__);
    CHECK((long long)(signed char)runtime_int(255) == -1LL, __LINE__);
    CHECK((long long)(unsigned char)runtime_int(255) == 255LL, __LINE__);
    CHECK((long long)(signed short)runtime_long(65535) == -1LL, __LINE__);
    CHECK((long long)(unsigned short)runtime_long(65535) == 65535LL, __LINE__);

    /* 32-bit to 64-bit extension, signed and unsigned. */
    long negative_long = runtime_long(-100000);
    unsigned long large_unsigned = (unsigned long)runtime_long(0 - 1);
    CHECK((long long)negative_long == -100000LL, __LINE__);
    CHECK((long long)negative_long < 0LL, __LINE__);
    CHECK((long long)large_unsigned == 4294967295LL, __LINE__);

    /* Runtime truncation from 64 bits to char, short and long. */
    long long wide =
        ((long long)runtime_long(0x1234) << 16) |
        (long long)runtime_long(0x89AB);
    long long negative_wide = (long long)runtime_long(0 - 1);
    unsigned char wc = (unsigned char)wide;
    signed char wsc = (signed char)wide;
    unsigned short ws = (unsigned short)wide;
    signed short wss = (signed short)wide;
    unsigned long wl = (unsigned long)wide;
    CHECK(wc == 171, __LINE__);
    CHECK(wsc == -85, __LINE__);
    CHECK(ws == 35243, __LINE__);
    CHECK(wss == -30293, __LINE__);
    CHECK(wl == 305433003UL, __LINE__);
    CHECK((unsigned char)negative_wide == 255, __LINE__);
    CHECK((signed char)negative_wide == -1, __LINE__);
    CHECK((unsigned short)negative_wide == 65535, __LINE__);
    CHECK((signed short)negative_wide == -1, __LINE__);
    CHECK((unsigned long)negative_wide == 0xFFFFFFFFUL, __LINE__);
#endif

    /* Signed versus unsigned char comparisons and cast-then-compare. */
    signed char cmp_s = (signed char)runtime_int(255);
    unsigned char cmp_u = (unsigned char)runtime_int(255);
    CHECK(cmp_s < 0, __LINE__);
    CHECK(cmp_s < cmp_u, __LINE__);
    CHECK(cmp_u > 0, __LINE__);
    CHECK(cmp_s != cmp_u, __LINE__);
    CHECK((signed char)cmp_u == -1, __LINE__);
    CHECK((unsigned char)cmp_s == 255, __LINE__);
    CHECK((signed char)runtime_int(0 - 1) < 0, __LINE__);
    CHECK((unsigned char)runtime_int(0 - 1) == 255, __LINE__);
    CHECK((signed char)runtime_int(0 - 1) <
          (unsigned char)runtime_int(0 - 1), __LINE__);
    int values[] = {runtime_int(0),   runtime_int(1),   runtime_int(255),
                    runtime_int(256), runtime_int(257), runtime_int(0 - 1)};
    CHECK((unsigned char)values[0] == 0, __LINE__);
    CHECK((unsigned char)values[1] == 1, __LINE__);
    CHECK((unsigned char)values[2] == 255, __LINE__);
    CHECK((unsigned char)values[3] == 0, __LINE__);
    CHECK((unsigned char)values[4] == 1, __LINE__);
    CHECK((unsigned char)values[5] == 255, __LINE__);
    CHECK((int)(signed char)values[2] == -1, __LINE__);
    CHECK((int)(signed char)values[3] == 0, __LINE__);
    CHECK((int)(signed char)values[4] == 1, __LINE__);
    CHECK((int)(signed char)values[5] == -1, __LINE__);
    CHECK(!((signed char)values[2] > 0), __LINE__);

    /* Casts feeding logical operators, conditions and short-circuiting. */
    CHECK(((unsigned char)values[1] == 1) &&
          ((unsigned char)values[3] == 0), __LINE__);
    CHECK(((signed char)values[5] == -1) ||
          ((unsigned char)values[5] == 0), __LINE__);
    CHECK((((unsigned char)values[2] == 255) ? 1 : 0) == 1, __LINE__);
    CHECK(((signed char)values[3] == 0) ? 1 : 0, __LINE__);

    /* i1: comparison and logical results widen as 0/1, and bool memory keeps
       that representation. The `_Bool` casts of odd values exercise the i1
       truncation itself; a low-bit mask must leave 1, not the source word. */
    _Bool from_cmp = (a == 255);
    _Bool from_logic = (b == 0) && (c == 1);
    _Bool false_bool = (a == 0);
    _Bool odd_bool = (_Bool)runtime_int(255);
    _Bool negative_bool = (_Bool)runtime_int(0 - 1);
    _Bool zero_bool = (_Bool)runtime_int(0);
    _Bool flags[2];
    flags[0] = (a == 255);
    flags[1] = (b == 0);
    CHECK((int)from_cmp == 1, __LINE__);
    CHECK((long)from_cmp == 1L, __LINE__);
    CHECK((int)from_logic == 1, __LINE__);
    CHECK((int)false_bool == 0, __LINE__);
    CHECK((int)odd_bool == 1, __LINE__);
    CHECK((long)odd_bool == 1L, __LINE__);
    CHECK((int)negative_bool == 1, __LINE__);
    CHECK((int)zero_bool == 0, __LINE__);
    CHECK((int)(a == 255) == 1, __LINE__);
    CHECK((long)(b == 0) == 1L, __LINE__);
    CHECK((unsigned char)from_cmp == 1, __LINE__);
    CHECK((int)flags[0] == 1, __LINE__);
    CHECK((int)flags[1] == 1, __LINE__);
    CHECK((a == 255) ? 1 : 0, __LINE__);

    /* Varargs promotion: signed char, unsigned char, short and bool promote to
       int; unsigned short is widened to long explicitly so the check holds
       where a 16-bit int cannot represent it. */
    signed char psc = (signed char)runtime_int(255);
    unsigned char puc = (unsigned char)runtime_int(255);
    signed short pss = (signed short)runtime_long(65535);
    unsigned short pus = (unsigned short)runtime_long(65535);
    _Bool pb = (a == 255);
    printf("promote sc=%d uc=%d ss=%d us=%ld bool=%d\n", psc, puc, pss,
           (long)pus, (int)pb);
    CHECK(psc == -1, __LINE__);
    CHECK(puc == 255, __LINE__);
    CHECK(pss == -1, __LINE__);
    CHECK((long)pus == 65535L, __LINE__);
    CHECK((int)pb == 1, __LINE__);

    /* Byte and halfword memory: stores keep their neighbours and loads extend
       by element type. */
    unsigned char bytes[4] = {0x11, 0x22, 0x33, 0x44};
    int byte_index = runtime_int(1);
    bytes[1] = (unsigned char)runtime_int(0xAA);
    CHECK(bytes[0] == 0x11, __LINE__);
    CHECK(bytes[1] == 0xAA, __LINE__);
    CHECK(bytes[2] == 0x33, __LINE__);
    CHECK(bytes[3] == 0x44, __LINE__);
    CHECK((int)bytes[byte_index] == 0xAA, __LINE__);
    signed char sbytes[3] = {-1, -128, 127};
    CHECK((int)sbytes[0] == -1, __LINE__);
    CHECK((int)sbytes[1] == -128, __LINE__);
    CHECK((int)sbytes[2] == 127, __LINE__);
    CHECK((int)sbytes[byte_index] == -128, __LINE__);
    unsigned short halves[3] = {0, 1, 65535};
    halves[1] = (unsigned short)runtime_long(0x10000);
    halves[2] = (unsigned short)runtime_long(0xFFFE);
    CHECK(halves[0] == 0, __LINE__);
    CHECK(halves[1] == 0, __LINE__);
    CHECK((long)halves[byte_index + 1] == 65534L, __LINE__);
    CHECK((long)(short)halves[byte_index + 1] == -2L, __LINE__);
    signed short signed_halves[2] = {-2, -32768};
    CHECK((long)signed_halves[runtime_int(0)] == -2L, __LINE__);
    CHECK((long)signed_halves[runtime_int(1)] == -32768L, __LINE__);

    struct mixed_bytes m;
    struct mixed_bytes records[2];
    m.u = (unsigned char)runtime_int(0xFF);
    m.s = (signed char)runtime_int(0x180);
    m.ss = (short)runtime_long(0x1FFFF);
    m.us = (unsigned short)runtime_long(0x1FFFF);
    records[0] = m;
    struct mixed_bytes *record = &records[0];
    CHECK(m.u == 255, __LINE__);
    CHECK((int)m.s == -128, __LINE__);
    CHECK(m.ss == -1, __LINE__);
    CHECK((long)m.us == 65535L, __LINE__);
    CHECK(record->u == 255, __LINE__);
    CHECK((int)record->s == -128, __LINE__);
    CHECK(record->ss == -1, __LINE__);
    CHECK((long)record->us == 65535L, __LINE__);

    return failures == 0 ? 0 : 1;
}
