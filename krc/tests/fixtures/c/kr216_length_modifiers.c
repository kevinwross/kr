/*
 * KR216 length modifiers: h, hh, z, j, t and L on integer and float
 * conversions, plus the matching %n target widths (G-241).
 *
 * int/short/size_t/ptrdiff_t are all 16 bits on KR216, so h/z/t only parse and
 * select the matching argument; hh narrows to 8 bits; j is long long; L is
 * long double (the 64-bit double). The transcript is:
 *   len1=[-1][255][ff][377][-12345][65000][12345]
 *   len2=[-12345][1234567890123][1234567890123][-12345][1.500000]
 *   a b c d e counts=1,3,5,7,9
 */

#include <stdio.h>
#include <string.h>

int main(void) {
    if (printf("len1=[%hhd][%hhu][%hhx][%hho][%hd][%hu][%zu]\n", 255, 511u,
               511u, 511u, -12345, 65000u, 12345u) !=
        (int)strlen("len1=[-1][255][ff][377][-12345][65000][12345]\n")) {
        return 1;
    }
    if (printf("len2=[%zd][%jd][%ju][%td][%Lf]\n", -12345, 1234567890123LL,
               1234567890123ULL, -12345, 1.5) !=
        (int)strlen("len2=[-12345][1234567890123][1234567890123][-12345][1.500000]\n")) {
        return 2;
    }
    signed char hhcount = -1;
    short hcount = -1;
    int zcount = -1;
    long long jcount = -1;
    int tcount = -1;
    if (printf("a%hhn b%hn c%zn d%jn e%tn", &hhcount, &hcount, &zcount,
               &jcount, &tcount) != (int)strlen("a b c d e")) {
        return 3;
    }
    if (hhcount != 1 || hcount != 3 || zcount != 5 || jcount != 7 ||
        tcount != 9) {
        return 4;
    }
    if (printf(" counts=%d,%d,%d,%lld,%d\n", hhcount, hcount, zcount, jcount,
               tcount) != (int)strlen(" counts=1,3,5,7,9\n")) {
        return 5;
    }
    return 0;
}
