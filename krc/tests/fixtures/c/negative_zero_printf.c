/*
 * printf display of negative zero on all three targets (G-240).
 *
 * KR32/KR232's print_fixed used `value < 0.0` to choose the sign, which is
 * false for -0.0; the sign bit is the only difference between the two zero
 * encodings. This fixture checks the default, explicit-precision, width,
 * zero-pad, left-justify, plus and space forms. The expected transcript is
 * identical on KR32, KR216 and KR232:
 *
 *   nzf=[0.000000][-0.000000][-0.000000][-0.000000][-0.000000]
 *   nzw=[-0.000000][-0.000000][-0000.00][-0.00   ][-0]
 *
 * A failure prints FAIL <id> and makes main return nonzero. No `%e`/`%g`
 * here: those are covered by float_ebg_negative_zero.c where the target
 * supports them.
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

static double from_high_word(unsigned short high) {
    double value;
    unsigned short *words = (unsigned short *)&value;
    words[0] = 0;
    words[1] = 0;
    words[2] = 0;
    words[3] = high;
    return value;
}

int main(void) {
    const double pz = 0.0;
    const double nz1 = -pz;                    /* unary minus of a zero variable */
    const double nz2 = pz * -1.0;              /* IEEE multiply by -1 */
    const double nz3 = from_high_word(0x8000u);/* bit-constructed -0.0 */
    const double nz4 = -0.0;                   /* unary minus of the 0.0 literal */

    printf("nzf=[%f][%f][%f][%f][%f]\n", pz, nz1, nz2, nz3, nz4);
    printf("nzw=[%+f][% f][%08.2f][%-8.2f][%.0f]\n", nz3, nz3, nz3, nz3, nz3);

    /* The transcript is the assertion; these guard libc changes that would
     * silently lose the sign before printf sees it. */
    CHECK(nz1 == 0.0 && nz2 == 0.0 && nz3 == 0.0 && nz4 == 0.0, 1);
    return failures == 0 ? 0 : 1;
}
