/*
 * IEEE negative zero from unary minus and floating literals.
 *
 * KR216's old unary-minus lowering computed 0.0 - x, which rounds
 * +0.0 - +0.0 to +0.0 and lost the sign of -0.0, -(0.0) and -0.0. Negating
 * the sign bit must preserve zero signs: +0.0 -> -0.0 and -0.0 -> +0.0.
 * The tests inspect the high-word sign bit, so they are independent of how a
 * target's printf renders negative zero.
 *
 * Expected transcript: nzb 1 1 1 1 1 0 0 1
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

static int sign_bit(double value) {
    unsigned short *words = (unsigned short *)&value;
    return (words[3] & 0x8000u) != 0;
}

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
    const double nz1 = -pz;             /* unary minus of a zero variable */
    const double nz2 = pz * -1.0;       /* IEEE multiply by -1 */
    const double nz3 = from_high_word(0x8000u); /* bit-constructed -0.0 */
    const double nz4 = -0.0;            /* unary minus of the 0.0 literal */
    const double nz5 = -(0.0);          /* parenthesized literal */
    const double pp1 = -nz1;            /* -(-0.0) -> +0.0 */
    const double pp2 = -nz4;            /* -(-0.0) -> +0.0 */
    const double neg1 = -1.0;
    const double pos1 = -neg1;

    const int s1 = sign_bit(nz1);
    const int s2 = sign_bit(nz2);
    const int s3 = sign_bit(nz3);
    const int s4 = sign_bit(nz4);
    const int s5 = sign_bit(nz5);
    printf("nzb %d %d %d %d %d %d %d %d\n", s1, s2, s3, s4, s5,
           sign_bit(pp1), sign_bit(pp2), sign_bit(neg1));

    CHECK(s1 == 1, 1);
    CHECK(s2 == 1, 2);
    CHECK(s3 == 1, 3);
    CHECK(s4 == 1, 4);
    CHECK(s5 == 1, 5);
    CHECK(sign_bit(pp1) == 0, 6);
    CHECK(sign_bit(pp2) == 0, 7);
    CHECK(sign_bit(neg1) == 1, 8);
    CHECK(sign_bit(pos1) == 0, 9);
    /* The sign bit is the only difference between the zero encodings. */
    CHECK(nz1 == 0.0 && nz4 == 0.0 && pp1 == 0.0, 10);

    return failures == 0 ? 0 : 1;
}
