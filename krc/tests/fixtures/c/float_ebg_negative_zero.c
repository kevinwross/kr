/*
 * `%e` and `%g` display of negative zero on KR32 and KR232 (G-240).
 *
 * The `%f` fix is shared with KR216; this fixture covers the other two float
 * paths that choose the sign before formatting: print_exponent and
 * print_general. Expected transcript:
 *
 *   nze=[-0.000000e+00][0.000000e+00][-0e+00][0e+00]
 *   nzg=[-0][0]
 *
 * This fixture was originally for KR32 and KR232. KR216 now implements
 * `%e`/`%g` (G-241/G-262, task-21) and produces the same transcript.
 */

#include <stdio.h>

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
    const double nz = from_high_word(0x8000u);

    printf("nze=[%e][%e][%.0e][%.0e]\n", nz, pz, nz, pz);
    printf("nzg=[%g][%g]\n", nz, pz);
    return 0;
}
