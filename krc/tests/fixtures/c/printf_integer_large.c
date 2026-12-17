/*
 * Zero, negative and 32-bit-limit integer printing on KR232 and KR32.
 *
 * The zero path is the task-206 reproducer: `printf("%d", 0)` traps on KR232
 * in print_integer while writing its first digit, and negative/large values
 * exercise the other digit-buffer writes. KR32 is the parity target; KR216's
 * int is 16 bits, so its 32-bit coverage is the long form in
 * printf_integer_parity.c. The CTest row asserts the transcript below; the
 * fixture itself stays exit 0 (KR232's printf return value does not count
 * converted fields, so it cannot assert lengths the way KR32/KR216 do).
 *
 * Expected transcript:
 *   zero=[0][0][0][0][0][0]
 *   neg=[-1][-42][-2147483648][-2147483648]
 *   large=[2147483647][-2147483648][4294967295][1234567890]
 *   radix=[ffffffff][FFFFFFFF][37777777777]
 *   flags=[000042][+42][ 42][42    ][    42][00042][   00042]
 *   negflags=[-00042][-42][-42][-42   ][-   42][-00042]
 *   zeroflags=[+0][ 0][00000][0    ][    0]
 *   longs=[0][-2147483648][4294967295][ffffffff]
 *   widthstar=[    42][42    ][00042]
 */

#include <stdio.h>

int main(void) {
    printf("zero=[%d][%d][%u][%x][%X][%o]\n", 0, 0, 0u, 0u, 0u, 0u);
    printf("neg=[%d][%d][%d][%ld]\n", -1, -42, -2147483647 - 1,
           -2147483647L - 1);
    printf("large=[%d][%d][%u][%u]\n", 2147483647, -2147483647 - 1,
           4294967295u, 1234567890u);
    printf("radix=[%x][%X][%o]\n", 4294967295u, 4294967295u, 4294967295u);
    printf("flags=[%06d][%+d][% d][%-6d][%6d][%.5d][%8.5d]\n", 42, 42, 42, 42,
           42, 42, 42);
    printf("negflags=[%06d][%+d][% d][%-6d][%6d][%.5d]\n", -42, -42, -42, -42,
           -42, -42);
    printf("zeroflags=[%+d][% d][%05d][%-5d][%5d]\n", 0, 0, 0, 0, 0);
    printf("longs=[%ld][%ld][%lu][%lx]\n", 0L, -2147483647L - 1, 4294967295UL,
           4294967295UL);
    printf("widthstar=[%*d][%-*d][%.*d]\n", 6, 42, 6, 42, 5, 42);
    return 0;
}
