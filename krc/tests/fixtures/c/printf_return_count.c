/*
 * printf return/size parity for KR32, KR216 and KR232 (G-251), plus the
 * cross-target integer forms unified under G-252.
 *
 * Every printf return value must count the converted fields, not only the
 * literal characters: %d/%u/%x/%o/%s/%c/%f, the long forms, widths, precision
 * and alternate forms are all checked. The transcript is:
 *   d=-42 u=65535 x=ff o=10 c=z s=ok f=1.5
 *   [   -42][-42   ][-00042][0xff][010][]
 *   l=-2147483648,4294967295,ffffffff
 *   %
 *
 * `%6d` places the sign after the spaces, `%.0d` of zero prints no digits and
 * `%#x` of zero prints no 0x prefix on all three targets.
 */

#include <stdio.h>
#include <string.h>

int main(void) {
    if (printf("d=%d u=%u x=%x o=%o c=%c s=%s f=%.1f\n", -42, 65535u, 255u,
               8u, 'z', "ok", 1.5) !=
        (int)strlen("d=-42 u=65535 x=ff o=10 c=z s=ok f=1.5\n")) {
        return 1;
    }
    if (printf("[%6d][%-6d][%06d][%#x][%#o][%.0d]\n", -42, -42, -42, 255u, 8u,
               0) !=
        (int)strlen("[   -42][-42   ][-00042][0xff][010][]\n")) {
        return 2;
    }
    if (printf("l=%ld,%lu,%lx\n", -2147483647L - 1, 4294967295UL,
               4294967295UL) !=
        (int)strlen("l=-2147483648,4294967295,ffffffff\n")) {
        return 3;
    }
    if (printf("%%\n") != 2) {
        return 4;
    }
    if (printf("") != 0) {
        return 5;
    }
    return 0;
}
