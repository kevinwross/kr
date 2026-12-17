/*
 * Integer printing parity for KR32, KR216 and KR232.
 *
 * The values fit KR216's 16-bit int for %d/%u/%x/%o, and use 32-bit long for
 * the large zero/negative boundaries that all three targets share. The CTest
 * row asserts the transcript below on each target; the fixture stays exit 0
 * because KR232's printf return value does not count converted fields.
 *
 * Expected transcript (identical on all three targets):
 *   zero=[0][0][0][0][0][0]
 *   neg=[-1][-42][-32768][-1]
 *   limits=[32767][-32768][65535][65535][ffff][FFFF][177777]
 *   flags=[000042][+42][ 42][42    ][    42][00042][   00042]
 *   negflags=[-00042][-42][-42][-42   ][-00042]
 *   zeroflags=[+0][ 0][00000][0    ][    0]
 *   longs=[0][-2147483648][4294967295][ffffffff]
 *   widthstar=[    42][42    ][00042]
 */

#include <stdio.h>

int main(void) {
    printf("zero=[%d][%d][%u][%x][%X][%o]\n", 0, 0, 0u, 0u, 0u, 0u);
    printf("neg=[%d][%d][%d][%ld]\n", -1, -42, -32767 - 1, -1L);
    printf("limits=[%d][%d][%u][%u][%x][%X][%o]\n", 32767, -32767 - 1, 65535u,
           65535u, 65535u, 65535u, 65535u);
    printf("flags=[%06d][%+d][% d][%-6d][%6d][%.5d][%8.5d]\n", 42, 42, 42, 42,
           42, 42, 42);
    printf("negflags=[%06d][%+d][% d][%-6d][%.5d]\n", -42, -42, -42, -42, -42);
    printf("zeroflags=[%+d][% d][%05d][%-5d][%5d]\n", 0, 0, 0, 0, 0);
    printf("longs=[%ld][%ld][%lu][%lx]\n", 0L, -2147483647L - 1, 4294967295UL,
           4294967295UL);
    printf("widthstar=[%*d][%-*d][%.*d]\n", 6, 42, 6, 42, 5, 42);
    return 0;
}
