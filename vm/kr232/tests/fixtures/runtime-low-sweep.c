/* RT-03 runtime Low sweep: strtod inf/nan and bounded exponents, atoi/atol
 * whitespace and ERANGE, getdelim caller-buffer handling, vfscanf past 4096
 * bytes, mktime normalisation, and perror on stderr.
 * Prints "low sweep ok" and returns 0 when every check holds. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

int main(void) {
    char *end = 0;
    double value = 0.0;

    value = strtod("inf", &end);
    if (!(value > 1e308) || *end != 0) return 1;
    value = strtod("-INFINITYx", &end);
    if (!(value < -1e308) || strcmp(end, "x") != 0) return 2;
    value = strtod("nan", &end);
    if (value == value) return 3;
    value = strtod("nan(abc)x", &end);
    if (value == value || strcmp(end, "x") != 0) return 4;
    value = strtod("1e2000000000", &end);
    if (!(value > 1e308)) return 5;
    value = strtod("1e-2000000000", &end);
    if (value != 0.0) return 6;
    value = strtod("1e308", &end);
    if (!(value > 1e307 && value < 1e309)) return 7;
    value = strtod("1e-400", &end);
    if (value != 0.0) return 8;
    value = strtod("1e400", &end);
    if (!(value > 1e308)) return 9;
    value = strtod("2.5e2", &end);
    if (value != 250.0) return 10;

    if (atoi(" \t\n\v\f\r-42") != -42) return 11;
    errno = 0;
    if (atoi("999999999999999999") != 2147483647 || errno != ERANGE) return 12;
    errno = 0;
    if (atol("999999999999999999") != 2147483647L || errno != ERANGE)
        return 13;

    /* A caller-supplied buffer with capacity zero must be grown with realloc,
     * not replaced by a fresh allocation. */
    {
        FILE *stream = tmpfile();
        if (stream == 0) return 14;
        fputs("abc\n", stream);
        fseek(stream, 0, 0);
        char *line = (char *)malloc(4);
        if (line == 0) return 15;
        line[0] = 0;
        size_t capacity = 0;
        const int length = getline(&line, &capacity, stream);
        if (length != 4 || strcmp(line, "abc\n") != 0) return 16;
        fclose(stream);
    }

    /* vfscanf used to look at only the first 4096 bytes; this value sits past
     * 6000 spaces in the file. */
    {
        FILE *stream = tmpfile();
        if (stream == 0) return 17;
        char spaces[32];
        memset(spaces, ' ', sizeof spaces);
        for (int index = 0; index < 200; index++) {
            fwrite(spaces, 1, sizeof spaces, stream);
        }
        fputs("42", stream);
        fseek(stream, 0, 0);
        int scanned = 0;
        if (fscanf(stream, "%d", &scanned) != 1 || scanned != 42) return 18;
        fclose(stream);
    }

    /* mktime normalises out-of-range fields and fills tm_wday/tm_yday. */
    {
        struct tm broken;
        memset(&broken, 0, sizeof broken);
        broken.tm_year = 124; /* 2024 */
        broken.tm_mon = 0;
        broken.tm_mday = 32;
        broken.tm_hour = 25;
        const long seconds = (long)mktime(&broken);
        if (broken.tm_year != 124 || broken.tm_mon != 1 ||
            broken.tm_mday != 2 || broken.tm_hour != 1 ||
            broken.tm_min != 0 || broken.tm_sec != 0) return 19;
        if (broken.tm_wday != 5 || broken.tm_yday != 32) return 20;
        if (seconds != 1706835600L) return 21;
    }

    /* perror goes to stderr; the row checks it is absent from stdout. */
    errno = ENOENT;
    perror("perror-probe");

    printf("low sweep ok\n");
    return 0;
}
