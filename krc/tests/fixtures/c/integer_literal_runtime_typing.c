/*
 * Runtime typing of large unsuffixed integer literals (G-232 IRGen half).
 *
 * Sema types an unsuffixed hexadecimal/octal literal above INT64_MAX as
 * unsigned long long where a 64-bit integer exists (KR32/KR216), and a value
 * above UINT64_MAX (or above unsigned long on KR232) is diagnosed. The IRGen
 * literal type must agree: a signed-long-long constant here turns
 * `0xFFFFFFFFFFFFFFFF > 0` and `0x8000000000000000 > 0` false.
 *
 * Expected transcript: lit 1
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

int main(void) {
#if defined(__kr232__)
    /* No 64-bit integer type: 32-bit unsigned literals remain unsigned int. */
    CHECK(0xFFFFFFFF > 0, 1);
    CHECK(0x80000000 > 0, 2);
    CHECK(0x8000 > 0, 3);
    CHECK(0xFFFFFFFF + 1u == 0, 4);
    CHECK((long)0xFFFFFFFF == -1, 5);
#else
    /* Unsuffixed non-decimal values above INT64_MAX are unsigned long long. */
    CHECK(0xFFFFFFFFFFFFFFFF > 0, 1);
    CHECK(0x8000000000000000 > 0, 2);
    CHECK(0x7FFFFFFFFFFFFFFF > 0, 3);
    CHECK(0xFFFFFFFFFFFFFFFF > 0x7FFFFFFFFFFFFFFF, 4);
    CHECK(0xFFFFFFFFFFFFFFFF == -1, 5);
    unsigned long long u = 0xFFFFFFFFFFFFFFFF;
    CHECK(u == (unsigned long long)-1, 6);
    CHECK(u + 1 == 0, 7);
    long long s = 0x7FFFFFFFFFFFFFFF;
    CHECK(s == 9223372036854775807LL, 8);

    /* Width-dependent non-decimal candidates: unsigned long on KR216, or
       unsigned int on the 32-bit-int targets. */
    CHECK(0xFFFFFFFF > 0, 9);
    CHECK(0x80000000 > 0, 10);
    CHECK(0x8000 > 0, 11);
    CHECK(0xFFFFFFFFFFFFFFFFULL == 0xFFFFFFFFFFFFFFFFull, 12);
    /* Octal 2^63 has the same unsigned long long type as hex 0x8000... */
    CHECK(01000000000000000000000 > 0x7FFFFFFFFFFFFFFF, 13);
#endif
    printf("lit %d\n", failures == 0 ? 1 : 0);
    return failures == 0 ? 0 : 1;
}
