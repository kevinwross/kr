#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <krc/display.h>

/* Focused coverage for the KR216 runtime additions: strdup/strcat, the wider
 * string surface, printf flags/width/precision/`*`, the %o/%X/%p conversions,
 * fixed-point %f (including rounding, signs, the precision cap), %F and %n,
 * %e/%E/%g/%G/%a/%A and snprintf/sprintf/vsnprintf/vsprintf. An unknown
 * conversion is echoed literally. The first two output lines are the Batch 2
 * transcript the existing row already asserts. */
static double make_double(unsigned int w0, unsigned int w1, unsigned int w2,
                          unsigned int w3) {
    double value;
    unsigned int *words = (unsigned int *)&value;
    words[0] = w0;
    words[1] = w1;
    words[2] = w2;
    words[3] = w3;
    return value;
}

static int call_vsnprintf(char *buffer, unsigned int size, const char *format,
                          ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vsnprintf(buffer, size, format, arguments);
    va_end(arguments);
    return written;
}

static int call_vsprintf(char *buffer, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vsprintf(buffer, format, arguments);
    va_end(arguments);
    return written;
}

int main(void) {
    if (display_set_grid(48, 80, 0) != DISPLAY_OK) {
        return 39;
    }
    char* copy = strdup("hello");
    char joined[64];
    joined[0] = '\0';
    strcat(joined, "ab");
    strcat(joined, "cde");
    char clipped[8];
    strncpy(clipped, "xyz", 3);
    clipped[3] = '\0';
    char appended[8];
    appended[0] = '\0';
    strncat(appended, "wxyz", 2);

    if (copy == NULL || strcmp(copy, "hello") != 0 ||
        strcmp(joined, "abcde") != 0 || strcmp(clipped, "xyz") != 0 ||
        strcmp(appended, "wx") != 0) {
        return 1;
    }
    printf("copy=%s cat=%s n=%s n2=%s\n", copy, joined, clipped, appended);
    printf("fmt=%02d|%-6s|%5d|%*d|%-*s|%.3s\n", 7, "xy", 9, 4, 9, 6, "z",
           "abcdef");

    char tokenized[] = "a,b,c";
    char* first = strtok(tokenized, ",");
    char* second = strtok(NULL, ",");
    if (first == NULL || second == NULL || strcmp(first, "a") != 0 ||
        strcmp(second, "b") != 0 || strchr(joined, 'c') == NULL ||
        strrchr(joined, 'd') == NULL || strstr(joined, "bcd") == NULL ||
        memcmp("abc", "abd", 2) != 0 || memchr("abc", 'b', 3) == NULL) {
        return 2;
    }
    free(copy);

    /* %o and %X: alternate form, precision, zero padding, and the long/long
     * long lengths. The expected text is asserted through exit status by the
     * returned character count and, for the CTest row, the transcript. */
    const char* oct_expected = "oct=10,010,0,00010,00010\n";
    if (printf("oct=%o,%#o,%#.0o,%#.5o,%#05o\n", 8, 8, 0, 8, 8) !=
        (int)strlen(oct_expected)) {
        return 3;
    }
    const char* hex_expected = "hex=FF,0XFF,0X0000FF,000000FF ptr=0x0,       0x0\n";
    if (printf("hex=%X,%#X,%#08X,%08X ptr=%p,%10p\n", 255, 255, 255, 255,
               (void*)0, (void*)0) != (int)strlen(hex_expected)) {
        return 4;
    }
    if (printf("[%lo][%lX][%llo][%llX][%#llo]\n", 8L, 255L, 8LL, 255LL, 8LL) !=
        (int)strlen("[10][FF][10][FF][010]\n")) {
        return 5;
    }

    /* %f: default and explicit precision, sign and width flags, ties to even,
     * the alternate decimal point at precision 0, and integer-part rounding. */
    const char* fmtf_expected =
        "fmtf=[1.500000][2.67][2][2.][00003.50][3.50    ][   +2.2]\n";
    if (printf("fmtf=[%f][%.2f][%.0f][%#.0f][%08.2f][%-8.2f][%+7.1f]\n", 1.5,
               2.675, 2.5, 2.0, 3.5, 3.5, 2.25) !=
        (int)strlen(fmtf_expected)) {
        return 6;
    }
    if (printf("ties=[%.0f][%.0f][%.0f][%.0f][%.1f][%.1f]\n", 0.5, 1.5, 2.5,
               3.5, 0.25, 0.75) !=
        (int)strlen("ties=[0][2][2][4][0.2][0.8]\n")) {
        return 7;
    }
    if (printf("big=[%.2f][%.2f]\n", 1e19, 1234567890123456789.0) !=
        (int)strlen("big=[10000000000000000000.00][1234567890123456768.00]\n")) {
        return 8;
    }
    if (printf("small=[%f][%f][%f]\n", 0.0000005, 0.0000015, 999999.5) !=
        (int)strlen("small=[0.000000][0.000002][999999.500000]\n")) {
        return 9;
    }
    /* The precision guard clamps %f to 15 fractional digits (the family
     * print_fixed cap); %lf is the same conversion as %f. */
    if (printf("wide=[%lf][%.15f][%.20f]\n", 0.1, 0.1, 1.5) !=
        (int)strlen("wide=[0.100000][0.100000000000000][1.500000000000000]\n")) {
        return 10;
    }
    /* A sign bit set on zero prints as -0.000000; the + and space flags and
     * widths apply to infinity and NaN, where the 0 flag is ignored. */
    if (printf("negz=[%f]\n", make_double(0, 0, 0, 0x8000u)) !=
        (int)strlen("negz=[-0.000000]\n")) {
        return 11;
    }
    if (printf("special=[%f][%f][%f][%+f][% f][%08f][%-8f]\n",
               make_double(0, 0, 0, 0x7FF0u), make_double(0, 0, 0, 0xFFF0u),
               make_double(0, 0, 0, 0x7FF8u), make_double(0, 0, 0, 0x7FF0u),
               make_double(0, 0, 0, 0x7FF0u), make_double(0, 0, 0, 0x7FF0u),
               make_double(0, 0, 0, 0x7FF0u)) !=
        (int)strlen("special=[inf][-inf][nan][+inf][ inf][     inf][inf     ]\n")) {
        return 12;
    }
    /* %F is %f with upper-case infinity and NaN; the width and sign flags
     * still apply, and the 0 flag is ignored for them. */
    if (printf("upper=[%F][%F][%F][%+F][%-8F][%08F]\n",
               make_double(0, 0, 0, 0x7FF0u), make_double(0, 0, 0, 0xFFF0u),
               make_double(0, 0, 0, 0x7FF8u), make_double(0, 0, 0, 0x7FF0u),
               make_double(0, 0, 0, 0x7FF0u), make_double(0, 0, 0, 0x7FF0u)) !=
        (int)strlen("upper=[INF][-INF][NAN][+INF][INF     ][     INF]\n")) {
        return 13;
    }
    /* %n stores the characters written so far; the l and ll lengths store
     * through long and long long targets. */
    int n1 = -1;
    int n2 = -1;
    if (printf("na%n", &n1) != 2 || n1 != 2) {
        return 14;
    }
    printf(" n1=%d\n", n1);
    if (printf("%5d%n", 42, &n2) != 5 || n2 != 5) {
        return 15;
    }
    printf(" n2=%d\n", n2);
    long ln = -1;
    long long lln = -1;
    if (printf("l%ln", &ln) != 1 || ln != 1) {
        return 16;
    }
    printf(" ln=%ld\n", ln);
    if (printf("ll%lln", &lln) != 2 || lln != 2) {
        return 17;
    }
    printf(" lln=%lld\n", lln);
    /* snprintf/sprintf share the formatter with printf; snprintf reports the
     * would-be length, truncates with a terminator, and leaves a zero-sized
     * buffer untouched. vsnprintf/vsprintf take the same path. */
    char sbuf[32];
    int sn = snprintf(sbuf, sizeof sbuf, "s=%d,%s,%.2f", 7, "ok", 1.25);
    if (sn != 11 || strcmp(sbuf, "s=7,ok,1.25") != 0) {
        return 18;
    }
    char tbuf[6];
    int tn = snprintf(tbuf, sizeof tbuf, "abcdefgh");
    if (tn != 8 || strcmp(tbuf, "abcde") != 0) {
        return 19;
    }
    char zbuf[2] = {'Z', 'Z'};
    if (snprintf(zbuf, 0, "abc") != 3 || zbuf[0] != 'Z' || zbuf[1] != 'Z') {
        return 20;
    }
    char pbuf[32];
    int sp = sprintf(pbuf, "sp=%u,%X", 10u, 255u);
    if (sp != 8 || strcmp(pbuf, "sp=10,FF") != 0) {
        return 21;
    }
    char vbuf[16];
    int vn = call_vsnprintf(vbuf, sizeof vbuf, "v=%d,%s", 9, "ok");
    if (vn != 6 || strcmp(vbuf, "v=9,ok") != 0) {
        return 22;
    }
    char vpbuf[16];
    int vp = call_vsprintf(vpbuf, "vp=%d,%s", 8, "hi");
    if (vp != 7 || strcmp(vpbuf, "vp=8,hi") != 0) {
        return 23;
    }
    printf("sn=[%s] ret=%d\n", sbuf, sn);
    printf("trunc=[%s] ret=%d\n", tbuf, tn);
    printf("sp=[%s] ret=%d\n", pbuf, sp);
    printf("vsn=[%s] ret=%d vsp=[%s] ret=%d\n", vbuf, vn, vpbuf, vp);

    /* %e/%E and %g/%G: normalization, rounding carry, flags/width/zero,
     * trailing-zero trimming, alternate form, and special values. */
    if (printf("e1=[%e][%.2e][%E][%012.3e]\n", 1.5, 12345.678, 1.5, 1.23456) !=
        (int)strlen("e1=[1.500000e+00][1.23e+04][1.500000E+00][0001.235e+00]\n")) return 24;
    if (printf("e2=[%12.3e][%-12.3e][%+10.2e][%.0e]\n", 1.23456, 1.23456,
               -1.23456, 9.5) !=
        (int)strlen("e2=[   1.235e+00][1.235e+00   ][ -1.23e+00][1e+01]\n")) return 25;
    if (printf("e3=[%e][%e][%E][%e]\n", 0.0, -0.0, 1.0, 9.9999) !=
        (int)strlen("e3=[0.000000e+00][-0.000000e+00][1.000000E+00][9.999900e+00]\n")) return 26;
    if (printf("e4=[%e][%e][%e][%e]\n", 1e20, 1e-20, 1e308,
               make_double(0, 0, 0, 0x7FF0u)) !=
        (int)strlen("e4=[1.000000e+20][1.000000e-20][1.000000e+308][inf]\n")) return 27;
    if (printf("e5=[%E][%e][%e]\n", make_double(0, 0, 0, 0x7FF0u),
               make_double(0, 0, 0, 0xFFF0u), make_double(0, 0, 0, 0x7FF8u)) !=
        (int)strlen("e5=[INF][-inf][nan]\n")) return 28;
    if (printf("g1=[%g][%g][%g][%g][%g]\n", 1.5, 0.0, -0.0, 100.0, 0.0001) !=
        (int)strlen("g1=[1.5][0][-0][100][0.0001]\n")) return 29;
    if (printf("g2=[%g][%g][%g][%g]\n", 0.00001, 1000000.0, 999999.9, 9.999999) !=
        (int)strlen("g2=[1e-05][1e+06][1e+06][10]\n")) return 30;
    if (printf("g3=[%G][%.0g][%.1g][%.3g][%10.4g]\n", 1.5, 0.0, 123.0,
               12345.678, 1.2345) !=
        (int)strlen("g3=[1.5][0][1e+02][1.23e+04][     1.234]\n")) return 31;
    if (printf("g4=[%-10.4g][%#g][%#.1g][%012.4g]\n", 1.2345, 1.5, 1.0,
               1.2345) !=
        (int)strlen("g4=[1.234     ][1.50000][1.][00000001.234]\n")) return 32;
    if (printf("g5=[%g][%g][%g]\n", 1e308, 5e-324, 1e-300) !=
        (int)strlen("g5=[1e+308][4.94066e-324][1e-300]\n")) return 33;
    if (printf("g6=[%.15g][%.15g]\n", 0.000123456789012345,
               12345.6789012345) !=
        (int)strlen("g6=[0.000123456789012345][12345.6789012345]\n")) return 38;
    /* %a/%A: exact hex fraction, alternate form, explicit precision with
     * half-even rounding and carry, zero padding, subnormal and specials. */
    if (printf("a1=[%a][%a][%#a][%.0a][%.2a]\n", 1.5, 1.0, 1.0, 1.5, 1.9999) !=
        (int)strlen("a1=[0x1.8p+0][0x1p+0][0x1.0000000000000p+0][0x2p+0][0x2.00p+0]\n")) return 34;
    if (printf("a2=[%A][%.3a][%012.2a][%.2A]\n", 1.5, 1.9999, -1.5, 1.9999) !=
        (int)strlen("a2=[0X1.8P+0][0x2.000p+0][-0x001.80p+0][0X2.00P+0]\n")) return 35;
    if (printf("a3=[%a][%a][%a][%a]\n", 0.0, -0.0, 5e-324, 1e308) !=
        (int)strlen("a3=[0x0p+0][-0x0p+0][0x0.0000000000001p-1022][0x1.1ccf385ebc8ap+1023]\n")) return 36;
    if (printf("a4=[%a][%a]\n", make_double(0, 0, 0, 0x7FF0u),
               make_double(0, 0, 0, 0x7FF8u)) !=
        (int)strlen("a4=[inf][nan]\n")) return 37;
    /* A trailing bare % is still emitted literally and consumes no argument. */
    if (printf("tail%") != (int)strlen("tail%")) {
        return 40;
    }
    return 0;
}
