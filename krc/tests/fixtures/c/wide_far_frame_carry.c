/*
 * Wide add/sub carry and borrow across a far KR216 frame slot (G-242).
 *
 * KR216 works on 16-bit words: a 32-/64-bit add or subtract carries from one
 * word to the next in the C flag. SP offsets 0..127 can be named directly, so a
 * deeper slot is addressed through a scratch register. That address setup must
 * not write the flags. When a wide result or operand lands past byte 127, the
 * old `LD R7, #off; ADD R7, SP` store and `MOV/LD/ADD` load between a low word
 * and its ADDC/SUBB/BCC replaced the carry and the high words were computed
 * without it. The frame only grows that deep in a large function, which is why
 * a monolithic block of checks miscompiled the INT_MIN cases while the same
 * expressions in small helpers passed.
 *
 * The fixture also covers the wide-subtract incoming-borrow path: subtracting
 * one from the wrapped low-word difference used to report a borrow only when
 * the two words were equal, missing a < b, so a borrow did not propagate.
 *
 * The deep frame is built from wide temporaries. 15 adds push the following
 * wide slot past byte 127. A failure returns the first failing check's id;
 * success returns 0.
 */

static int failures;
static void check(int condition, int id) {
    if (!condition && failures == 0) {
        failures = id;
    }
}
#define CHECK(expression, id) check((expression), (id))

#if !defined(__kr232__)
/* The minimal reported case: one expression makes the frame past 127 bytes,
 * and the INT_MIN shift then lowers a wide subtraction whose low-word result
 * lives in a far slot. Pre-fix this exits 30. */
static void check_minimal_64(void) {
    unsigned long long a = 0x123456789ABCDEF0ull;
    a = a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a; /* 16 copies = 0x23456789ABCDEF00 */
    CHECK(a == 0x23456789ABCDEF00ull, 1);
    CHECK(((-2147483647L - 1) >> 31L) == -1L, 30);
    CHECK((((long)0x80000000) >> 31L) == -1L, 31);
}

/* 64-bit add carry and subtract borrow with the results in far slots. */
static void check_boundaries_64(void) {
    unsigned long long a = 0x123456789ABCDEF0ull;
    a = a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a; /* 17 copies = 0x3579BE02468ACDF0 */
    CHECK(a == 0x3579BE02468ACDF0ull, 40);
    CHECK((a + 0x41FDB9753210ull) == 0x357A000000000000ull, 41);
    CHECK((a + 0x00000000FFFFFFFFull) == 0x3579BE03468ACDEFull, 42);
    CHECK((a - 0xBE02468AFFFFull) == 0x3578FFFFFFFFCDF1ull, 43);
    /* Low word borrows, then a word with a < b: the borrow must keep going. */
    CHECK((a - 0x0000FFFFFFFFFFFFull) == 0x3578BE02468ACDF1ull, 44);
    CHECK((a - 1ull) == 0x3579BE02468ACDEFull, 45);
    CHECK((((long long)0x8000000000000000ull) >> 63) == -1LL, 46);
    CHECK((0x8000000000000000ull >> 63) == 1ull, 47);
    CHECK((0xFFFFFFFFFFFFFFFFull + 1ull) == 0ull, 48);
    CHECK((0ull - 1ull) == 0xFFFFFFFFFFFFFFFFull, 49);
}

/* The incoming-borrow defect does not need a far frame: these small
 * subtractions already fail when a word has a < b behind an incoming borrow. */
static void check_borrow_64(void) {
    unsigned long long a = 0x0000000100000000ull;
    unsigned long long b = 0x0000000200000002ull;
    CHECK((a - b) == 0xFFFFFFFEFFFFFFFEull, 70);
    CHECK((0x0000000100000000ull - 1ull) == 0x00000000FFFFFFFFull, 71);
    CHECK((0x0000000000000000ull - 1ull) == 0xFFFFFFFFFFFFFFFFull, 72);
}
#endif

/* Portable 32-bit wide checks: 32 adds push the next wide slot past byte 127. */
static void check_boundaries_32(void) {
    unsigned long a = 0x12345678UL;
    a = a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a+a;
    /* 33 copies = 0x58BF2578 */
    CHECK(a == 0x58BF2578UL, 60);
    CHECK((a + 0xA740DA88UL) == 0UL, 61);
    CHECK((a + 0x0000DA88UL) == 0x58C00000UL, 62);
    CHECK((a - 0x58BFDA88UL) == 0xFFFF4AF0UL, 63);
    CHECK((a - 0x0000FFFFUL) == 0x58BE2579UL, 64);
    CHECK((a - 1UL) == 0x58BF2577UL, 65);
    CHECK(((-2147483647L - 1) >> 31L) == -1L, 66);
    CHECK((((long)0x80000000) >> 31L) == -1L, 67);
    CHECK((0x80000000UL - 1UL) == 0x7FFFFFFFUL, 68);
    CHECK((0xFFFFFFFFUL + 1UL) == 0UL, 69);
}

/* The same borrow defect in 32-bit words, without a far frame. */
static void check_borrow_32(void) {
    unsigned long p = 0x00010000UL;
    unsigned long q = 0x00020002UL;
    CHECK((p - q) == 0xFFFEFFFEUL, 73);
    CHECK((p - 1UL) == 0x0000FFFFUL, 74);
    CHECK((0UL - 1UL) == 0xFFFFFFFFUL, 75);
}

int main(void) {
#if !defined(__kr232__)
    check_minimal_64();
    check_boundaries_64();
    check_borrow_64();
#endif
    check_boundaries_32();
    check_borrow_32();
    return failures;
}
