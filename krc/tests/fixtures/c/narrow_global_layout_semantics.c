/*
 * Initialized narrow globals use exactly their declared bytes.
 *
 * The backends emitted a whole data word for every ConstantInt global, so an
 * initialized `unsigned char` or `unsigned short` occupied 4 bytes (2 on
 * KR216) and pushed the following globals away from the offsets their size and
 * `.align` describe. Each initialized scalar now emits its own width: bytes
 * for a narrow remainder, words for the full chunks. The address differences
 * and values below are the observable contract; `signed char`/`signed short`
 * also check that the stored low bytes sign-extend when read back.
 *
 * Expected transcript: narrow 90 107 1 2 1
 * A failure prints FAIL <id> and makes main return nonzero.
 */

#include <stdio.h>

unsigned char n8a = 0x12;
unsigned char n8b = 0x34;
unsigned short n16a = 0x5678;
unsigned short n16b = 0x1234;
unsigned long n32a = 0x11223344ul;
signed char s8 = -2;
signed short s16 = -300;

static int failures;
static void check(int condition, int id) {
    if (condition == 0) {
        failures++;
        printf("FAIL %d\n", id);
    }
}
#define CHECK(expression, id) check((expression), (id))

int main(void) {
    CHECK(sizeof(n8a) == 1 && sizeof(n16a) == 2, 1);
    CHECK(sizeof(n32a) == sizeof(unsigned long), 2);
    CHECK((char *)&n8b - (char *)&n8a == 1, 3);
    CHECK((char *)&n16a - (char *)&n8b == 1, 4);
    CHECK((char *)&n16b - (char *)&n16a == 2, 5);
    CHECK(((unsigned long)&n32a % sizeof(unsigned long)) == 0, 6);
    CHECK(n32a == 0x11223344ul, 7);

    n8a = 0x5A;
    n8b = 0x6B;
    n16a = 0x1234;
    n16b = 0x5678;
    CHECK((int)n8a == 90 && (int)n8b == 107, 8);
    CHECK((int)n16a == 4660 && (int)n16b == 22136, 9);
    CHECK(n32a == 0x11223344ul, 10);
    CHECK((int)s8 == -2 && (int)s16 == -300, 11);

    printf("narrow %d %d %d %d %d\n", (int)n8a, (int)n8b,
           (int)((char *)&n8b - (char *)&n8a),
           (int)((char *)&n16b - (char *)&n16a),
           (int)((char *)&n16a - (char *)&n8b));
    return failures == 0 ? 0 : 1;
}
