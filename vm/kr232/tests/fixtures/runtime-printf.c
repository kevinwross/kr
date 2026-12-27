/* RT-02 printf regression for KR232: fixed-point precision < 10 overflow,
 * |value| >= 2^32, inf/nan, length modifiers, and vfprintf/vdprintf length.
 * KR232 has no long long, so the %lld case is covered on KR32 only.
 *
 * Prints "printf ok" and returns 0 when every check holds; otherwise the
 * return value names the first failing case.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int is_nan(double value) {
    return value != value;
}

static double positive_infinity(void) {
    return 1e308 * 10.0;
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
    char buffer[128];
    char big[1201];
    int fd;

    snprintf(buffer, sizeof buffer, "%.10f", 1.5);
    if (strcmp(buffer, "1.5000000000") != 0) return 1;
    snprintf(buffer, sizeof buffer, "%.15f", 0.5);
    if (strcmp(buffer, "0.500000000000000") != 0) return 2;
    snprintf(buffer, sizeof buffer, "%.2f", 4294967296.25);
    if (strcmp(buffer, "4294967296.25") != 0) return 3;
    snprintf(buffer, sizeof buffer, "%.1f", -4294967296.5);
    if (strcmp(buffer, "-4294967296.5") != 0) return 4;
    snprintf(buffer, sizeof buffer, "%.1f", 1e20);
    if (strcmp(buffer, "100000000000000000000.0") != 0) return 5;
    snprintf(buffer, sizeof buffer, "%.0f", 2.5);
    if (strcmp(buffer, "2") != 0) return 6;
    snprintf(buffer, sizeof buffer, "%.0f", 3.5);
    if (strcmp(buffer, "4") != 0) return 7;
    snprintf(buffer, sizeof buffer, "%08.2f", 1.5);
    if (strcmp(buffer, "00001.50") != 0) return 8;
    snprintf(buffer, sizeof buffer, "%e", 1234.5);
    if (strcmp(buffer, "1.234500e+03") != 0) return 9;
    snprintf(buffer, sizeof buffer, "%g", 0.5);
    if (strcmp(buffer, "0.5") != 0) return 10;

    {
        double inf = positive_infinity();
        double nan = from_high_word(0x7FF8u);
        if (is_nan(inf)) return 11;
        snprintf(buffer, sizeof buffer, "%f", inf);
        if (strcmp(buffer, "inf") != 0) return 12;
        snprintf(buffer, sizeof buffer, "%F", inf);
        if (strcmp(buffer, "INF") != 0) return 13;
        snprintf(buffer, sizeof buffer, "%f", -inf);
        if (strcmp(buffer, "-inf") != 0) return 14;
        snprintf(buffer, sizeof buffer, "%f", nan);
        if (strcmp(buffer, "nan") != 0) return 15;
        snprintf(buffer, sizeof buffer, "%e", inf);
        if (strcmp(buffer, "inf") != 0) return 16;
        snprintf(buffer, sizeof buffer, "%E", inf);
        if (strcmp(buffer, "INF") != 0) return 17;
        snprintf(buffer, sizeof buffer, "%g", nan);
        if (strcmp(buffer, "nan") != 0) return 18;
    }

    snprintf(buffer, sizeof buffer, "%hd|%hu|%hhd|%hx", -3, 65535, -5,
             0xABCDE);
    if (strcmp(buffer, "-3|65535|-5|bcde") != 0) return 20;
    snprintf(buffer, sizeof buffer, "%jd|%td|%zu", (intmax_t)123456789L,
             (ptrdiff_t)-42, sizeof buffer);
    if (strcmp(buffer, "123456789|-42|128") != 0) return 21;
    snprintf(buffer, sizeof buffer, "%Lf", (long double)1.5);
    if (strcmp(buffer, "1.500000") != 0) return 22;

    for (int index = 0; index < 1200; index++) {
        big[index] = 'A';
    }
    big[1200] = 0;

    FILE *stream = fopen("printf-long.txt", "wb");
    if (stream == 0) return 30;
    if (fprintf(stream, "%s", big) != 1200) return 31;
    if (fclose(stream) != 0) return 32;
    stream = fopen("printf-long.txt", "rb");
    if (stream == 0) return 33;
    if (fseek(stream, 0, 2) != 0) return 34;
    if (ftell(stream) != 1200) return 35;
    fclose(stream);

    fd = open("printf-dlong.txt", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return 36;
    if (dprintf(fd, "%s", big) != 1200) return 37;
    if (seek(fd, 0, 1) != 1200) return 38;
    close(fd);

    printf("printf ok\n");
    return 0;
}
