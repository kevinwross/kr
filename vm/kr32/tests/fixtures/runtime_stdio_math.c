/* RT-02 runtime regression: ungetc/fread/fseek, tmpfile cleanup, floor/ceil/sqrt.
 *
 * - fread used to ignore the pushback byte and fseek did not clear it, so a
 *   pushed-back byte was lost (or survived a seek).
 * - tmpfile never deleted its file; the row's host check sees kr32_tmp_* left
 *   behind after fclose.
 * - floor/ceil converted through a 32-bit long (UB at >= 2^31), and sqrt
 *   returned 0 for negatives and NaN for infinity instead of EDOM/NaN and inf.
 *
 * Prints "stdio math ok" and returns 0 when every check holds; otherwise the
 * return value names the first failing case.
 */
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int is_nan(double value) {
    return value != value;
}

int main(void) {
    char buffer[16];

    /* tmpfile: write, seek, read, then close; the row checks the file is gone. */
    FILE *temporary = tmpfile();
    if (temporary == 0) return 1;
    if (fputs("temporary", temporary) < 0) return 2;
    if (fseek(temporary, 0, 0) != 0) return 3;
    if (fgets(buffer, sizeof buffer, temporary) == 0) return 4;
    if (strcmp(buffer, "temporary") != 0) return 5;
    if (fclose(temporary) != 0) return 6;

    /* fread consumes a pushed-back byte before reading the file. */
    temporary = tmpfile();
    if (temporary == 0) return 10;
    if (fputs("hello", temporary) < 0) return 11;
    if (fseek(temporary, 0, 0) != 0) return 12;
    if (ungetc('X', temporary) != 'X') return 13;
    memset(buffer, 0, sizeof buffer);
    if (fread(buffer, 1, 6, temporary) != 6) return 14;
    if (strcmp(buffer, "Xhello") != 0) return 15;

    /* fseek clears the pushback byte, so the same read now sees "hello". */
    if (ungetc('Y', temporary) != 'Y') return 16;
    if (fseek(temporary, 0, 0) != 0) return 17;
    memset(buffer, 0, sizeof buffer);
    if (fread(buffer, 1, 5, temporary) != 5) return 18;
    if (strcmp(buffer, "hello") != 0) return 19;
    fclose(temporary);

    /* floor/ceil keep working past the 32-bit long range and at the edges. */
    if (floor(-1.25) != -2.0) return 20;
    if (ceil(1.25) != 2.0) return 21;
    if (floor(4294967296.5) != 4294967296.0) return 22;
    if (ceil(4294967296.25) != 4294967297.0) return 23;
    if (floor(-4294967296.5) != -4294967297.0) return 24;
    if (ceil(-4294967296.5) != -4294967296.0) return 25;
    if (floor(0.5) != 0.0 || ceil(-0.5) != 0.0) return 26;

    /* sqrt: exact root, infinity stays infinity, negative sets EDOM and is NaN. */
    if (sqrt(2.25) != 1.5) return 27;
    {
        double infinity = 1e308 * 10.0;
        if (is_nan(infinity) || infinity <= 0.0) return 28;
        if (sqrt(infinity) != infinity) return 29;
        if (floor(infinity) != infinity || ceil(infinity) != infinity) return 30;
        if (is_nan(floor(infinity)) || is_nan(ceil(infinity))) return 31;
    }
    errno = 0;
    {
        double root = sqrt(-4.0);
        if (!is_nan(root)) return 32;
        if (errno != EDOM) return 33;
    }
    {
        double nan_value = 0.0 / 0.0;
        if (!is_nan(sqrt(nan_value))) return 34;
        if (!is_nan(floor(nan_value))) return 35;
        if (!is_nan(ceil(nan_value))) return 36;
    }

    printf("stdio math ok\n");
    return 0;
}
