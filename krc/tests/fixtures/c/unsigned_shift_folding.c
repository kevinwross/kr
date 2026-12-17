/*
 * Constant-folded right shifts of 32-bit unsigned long values.
 *
 * C 6.5.7: a right shift of an unsigned operand is logical, and the result
 * type is the promoted left operand, regardless of a later cast to long. The
 * IR constant-folding pass used to sign-extend a 32-bit unsigned left operand
 * before shifting, so `(long)(0xFEDCBA98ul >> 13)` folded to -2331 and `>> 19`
 * to -37 on KR32/KR232 while the runtime and KR216 produced 521957 and 8155.
 * The literal-count forms (`>> 13ul`) reach the i32 fold on every target too.
 *
 * The fixture checks those exact expressions, signed arithmetic shifts,
 * target-dependent int widths (16-bit int on KR216, 32-bit elsewhere), and
 * counts at 0/1/7/8/15/16/17/30/31 plus 32/63 for 64-bit values. A failure
 * returns the first failing check's id; success returns 0.
 */

static int failures;
static void check(int condition, int id) {
    if (!condition && failures == 0) {
        failures = id;
    }
}
#define CHECK(expression, id) check((expression), (id))

static void check_reported(void) {
    /* The reported expressions: unsigned long shifts logically, even cast to long. */
    CHECK((0xFEDCBA98ul >> 13) == 521957ul, 1);
    CHECK((long)(0xFEDCBA98ul >> 13) == 521957L, 2);
    CHECK((0xFEDCBA98ul >> 19) == 8155ul, 3);
    CHECK((long)(0xFEDCBA98ul >> 19) == 8155L, 4);
    CHECK((0xFEDCBA98LU >> 13) == 521957ul, 5);
    CHECK((0xFEDCBA98ul >> 13ul) == 521957ul, 6);
    CHECK((long)(0xFEDCBA98ul >> 13ul) == 521957L, 7);
    CHECK((0xFEDCBA98ul >> 19ul) == 8155ul, 8);
    CHECK((long)(0xFEDCBA98ul >> 19ul) == 8155L, 9);
}

static void check_unsigned_boundaries(void) {
    /* Boundary counts for the 32-bit unsigned word. */
    CHECK((0xFEDCBA98ul >> 0ul) == 0xFEDCBA98ul, 10);
    CHECK((0xFEDCBA98ul >> 1ul) == 0x7F6E5D4Cul, 11);
    CHECK((0xFEDCBA98ul >> 7ul) == 0x01FDB975ul, 12);
    CHECK((0xFEDCBA98ul >> 8ul) == 0x00FEDCBAul, 13);
    CHECK((0xFEDCBA98ul >> 15ul) == 0x0001FDB9ul, 14);
    CHECK((0xFEDCBA98ul >> 16ul) == 0x0000FEDCul, 15);
    CHECK((0xFEDCBA98ul >> 17ul) == 0x00007F6Eul, 16);
    CHECK((0xFEDCBA98ul >> 30ul) == 3ul, 17);
    CHECK((0xFEDCBA98ul >> 31ul) == 1ul, 18);
    CHECK((0xFFFFFFFFul >> 31ul) == 1ul, 19);
    CHECK((0x80000000ul >> 31ul) == 1ul, 20);
    CHECK((0x7FFFFFFFul >> 31ul) == 0ul, 21);
    CHECK((0x80000000ul >> 30ul) == 2ul, 22);
}

static void check_signed(void) {
    /* Signed right shifts stay arithmetic; -1985229329L is 0x89ABCDEF. */
    CHECK((((long)0xFEDCBA98ul) >> 13) == -2331L, 23);
    CHECK((((long)0xFEDCBA98ul) >> 19) == -37L, 24);
    CHECK((-1985229329L >> 13) == -242338L, 25);
    CHECK((-1985229329L >> 13L) == -242338L, 26);
    CHECK((-1985229329L >> 19) == -3787L, 27);
    CHECK((-1L >> 31) == -1L, 28);
    CHECK((-8L >> 1L) == -4L, 29);
    CHECK(((-2147483647L - 1) >> 31L) == -1L, 30);
    CHECK((((long)0x80000000) >> 31L) == -1L, 31);

    /* Signed i8/i16 operands promote to int before the shift. */
    CHECK(((signed char)0x80 >> 1) == -64, 42);
    CHECK(((signed char)0x80 >> 7) == -1, 43);
    CHECK(((signed char)0x7F >> 7) == 0, 44);
    CHECK(((signed short)0x8000 >> 1) == -16384, 45);
    CHECK(((signed short)0x8000 >> 15) == -1, 46);
    CHECK(((unsigned char)0x80 >> 1) == 64, 47);
    CHECK(((unsigned short)0x8000 >> 1) == 16384, 48);
}

static void check_small_widths(void) {
    /* Signed i8/i16 left shifts promote to int first; keep values in range
       for the 16-bit-int KR216 target. */
    CHECK(((signed char)0x40 << 1) == 128, 49);
    CHECK(((signed char)0x7F << 1) == 254, 50);
    CHECK(((signed short)0x1000 << 2) == 16384, 51);
    CHECK(((unsigned char)0x80 << 1) == 256, 52);
    CHECK(((unsigned short)0x4000 << 1) == 32768, 53);
    CHECK(((unsigned short)0x0001 << 15) == 32768, 54);
}

static void check_target_widths(void) {
    /* Target widths: int is 16 bits on KR216 and 32 bits on KR32/KR232. */
#if defined(__kr216__)
    CHECK(((int)0x8000 >> 1) == -16384, 32);
    CHECK(((unsigned int)0x80000000 >> 15) == 0, 33);
#else
    CHECK(((int)0x8000 >> 1) == 16384, 34);
    CHECK(((unsigned int)0x80000000 >> 15) == 65536, 35);
#endif
}

#if !defined(__kr232__)
static void check_long_long(void) {
    /* 64-bit unsigned long long shifts (KR32 and KR216 only). */
    CHECK((0xFEDCBA9876543210ull >> 0ull) == 0xFEDCBA9876543210ull, 36);
    CHECK((0xFEDCBA9876543210ull >> 32ull) == 0xFEDCBA98ull, 37);
    CHECK((0xFEDCBA9876543210ull >> 32) == 0xFEDCBA98ull, 38);
    CHECK((0xFEDCBA9876543210ull >> 63ull) == 1ull, 39);
    CHECK((0xFFFFFFFFFFFFFFFFull >> 32ull) == 0xFFFFFFFFull, 40);
    CHECK((0x8000000000000000ull >> 63ull) == 1ull, 41);
}
#endif

int main(void) {
    check_reported();
    check_unsigned_boundaries();
    check_signed();
    check_small_widths();
    check_target_widths();
#if !defined(__kr232__)
    check_long_long();
#endif
    return failures;
}
