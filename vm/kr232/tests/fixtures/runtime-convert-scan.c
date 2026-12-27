/* RT-02 runtime regression for KR232: 32-bit strtol/strtoul ERANGE and the
 * sscanf conversions that used to be missing or wrong (base detection, 0x,
 * field widths, %o, %f and %[...]). KR232 has no long long, so the 64-bit
 * atoll/strtoll/strtoull part is covered on KR32 only.
 *
 * Prints "convert scan ok" and returns 0 when every check holds; otherwise the
 * return value names the first failing case.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

int main(void) {
    errno = 0;
    if (strtol("999999999999999999", 0, 10) != 2147483647L || errno != ERANGE)
        return 1;
    errno = 0;
    if (strtol("-999999999999999999", 0, 10) != (-2147483647L - 1) ||
        errno != ERANGE)
        return 2;
    errno = 0;
    if (strtoul("4294967296", 0, 10) != 4294967295UL || errno != ERANGE)
        return 3;
    if (strtol("0x1f", 0, 0) != 31L) return 4;
    if (strtol("010", 0, 0) != 8L) return 5;

    {
        int value = 0;
        if (sscanf("0x10", "%i", &value) != 1 || value != 16) return 10;
        if (sscanf("010", "%i", &value) != 1 || value != 8) return 11;
        if (sscanf("10", "%i", &value) != 1 || value != 10) return 12;
    }
    {
        unsigned int value = 0;
        if (sscanf("0x1f", "%x", &value) != 1 || value != 31u) return 13;
        if (sscanf("ff", "%x", &value) != 1 || value != 255u) return 14;
    }
    {
        int value = 0;
        if (sscanf("12345", "%3d", &value) != 1 || value != 123) return 15;
        if (sscanf("12345", "%2d", &value) != 1 || value != 12) return 16;
    }
    {
        unsigned int value = 0;
        if (sscanf("755", "%o", &value) != 1 || value != 493u) return 17;
    }
    {
        char word[16];
        int value = 0;
        if (sscanf("abc123", "%[a-z]%d", word, &value) != 2 ||
            strcmp(word, "abc") != 0 || value != 123) return 18;
    }
    {
        double value = 0.0;
        if (sscanf("1.5", "%lf", &value) != 1) return 19;
        if (value != 1.5) return 20;
    }

    printf("convert scan ok\n");
    return 0;
}
