/* RT-02 runtime regression: 64-bit integer conversion, ERANGE, and sscanf.
 *
 * The runtime used to implement atoll/strtoll/strtoull by calling the 32-bit
 * strtol/strtoul and casting, so every value past 2^32 was truncated. strtol
 * and strtoul also never reported overflow through errno. sscanf ignored field
 * widths for integers, had no base detection for %i, rejected 0x under %x, and
 * had no %o, %f or %[...] conversions.
 *
 * Prints "convert scan ok" and returns 0 when every check holds; otherwise the
 * return value names the first failing case.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
    char *end = 0;

    /* 64-bit parsing, not a truncated long. */
    if (atoll("9223372036854775807") != 9223372036854775807LL) return 1;
    if (atoll("-9223372036854775807") != -9223372036854775807LL) return 2;
    if (strtoll("4294967296", 0, 10) != 4294967296LL) return 3;
    if (strtoll("1234567890123", 0, 10) != 1234567890123LL) return 4;
    if (strtoull("18446744073709551615", 0, 10) !=
        18446744073709551615ULL) return 5;
    if (strtoull("0x100000000", 0, 0) != 4294967296ULL) return 6;

    /* strtoll end pointer and base handling survive the 64-bit path. */
    end = 0;
    if (strtoll("  -42xyz", &end, 10) != -42LL || end == 0 ||
        strcmp(end, "xyz") != 0) return 7;
    if (strtoll("ff", 0, 16) != 255LL) return 8;

    /* Overflow reports ERANGE and clamps. */
    errno = 0;
    if (strtoll("9223372036854775808", 0, 10) != 9223372036854775807LL ||
        errno != ERANGE) return 9;
    errno = 0;
    if (strtoll("-9223372036854775809", 0, 10) !=
            (-9223372036854775807LL - 1) || errno != ERANGE) return 10;
    errno = 0;
    if (strtoull("18446744073709551616", 0, 10) !=
            18446744073709551615ULL || errno != ERANGE) return 11;
    errno = 0;
    if (strtol("999999999999999999", 0, 10) != 2147483647L ||
        errno != ERANGE) return 12;
    errno = 0;
    if (strtol("-999999999999999999", 0, 10) != (-2147483647L - 1) ||
        errno != ERANGE) return 13;
    errno = 0;
    if (strtoul("4294967296", 0, 10) != 4294967295UL || errno != ERANGE)
        return 14;

    /* %i detects the base from the prefix. */
    {
        int value = 0;
        if (sscanf("0x10", "%i", &value) != 1 || value != 16) return 20;
        if (sscanf("010", "%i", &value) != 1 || value != 8) return 21;
        if (sscanf("10", "%i", &value) != 1 || value != 10) return 22;
    }

    /* %x accepts an 0x prefix (and still accepts bare hex). */
    {
        unsigned int value = 0;
        if (sscanf("0x1f", "%x", &value) != 1 || value != 31u) return 23;
        if (sscanf("ff", "%x", &value) != 1 || value != 255u) return 24;
    }

    /* Field width bounds integer conversion. */
    {
        int value = 0;
        if (sscanf("12345", "%3d", &value) != 1 || value != 123) return 25;
        if (sscanf("12345", "%2d", &value) != 1 || value != 12) return 26;
    }

    /* %o and %[ are supported. */
    {
        unsigned int value = 0;
        if (sscanf("755", "%o", &value) != 1 || value != 493u) return 27;
    }
    {
        char word[16];
        int value = 0;
        if (sscanf("abc123", "%[a-z]%d", word, &value) != 2 ||
            strcmp(word, "abc") != 0 || value != 123) return 28;
    }

    /* %lf scans a double (%f stores a float, per the C scanf rules). */
    {
        double value = 0.0;
        if (sscanf("1.5", "%lf", &value) != 1) return 29;
        if (value != 1.5) return 30;
    }

    printf("convert scan ok\n");
    return 0;
}
