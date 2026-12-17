/*
 * C11 6.4.4.1 integer literal typing for values above INT64_MAX, per target.
 *
 * A hexadecimal or octal literal may take the unsigned type of the same width,
 * so 0xFFFFFFFFFFFFFFFF is unsigned long long where the profile has a 64-bit
 * long long (KR32, KR216). Unsuffixed decimal literals are signed-only; a
 * decimal value above INT64_MAX has no type and is diagnosed. KR232 has no
 * 64-bit integer type, so its largest unsuffixed literal type is 32-bit
 * unsigned long and 0xFFFFFFFF is the largest accepted hexadecimal value.
 *
 * The negative cases (decimal above INT64_MAX, values above UINT64_MAX, and
 * out-of-range suffixed forms) are pinned by the Sema unit tests. This fixture
 * is the accepted matrix; main uses no huge literal, so it exercises literal
 * typing without depending on IRGen literal lowering.
 */

#if defined(__kr232__)
_Static_assert(0xFFFFFFFF == 4294967295u, "hex max is unsigned int");
_Static_assert(0x80000000 == 2147483648u, "high bit is unsigned int");
_Static_assert(0xFFFFFFFF > 0, "unsigned comparison");
_Static_assert(sizeof(0xFFFFFFFF) == sizeof(unsigned int), "unsigned int size");
#else
/* Unsuffixed hex and octal values above INT64_MAX take unsigned long long. */
_Static_assert(0xFFFFFFFFFFFFFFFF == 18446744073709551615ull,
               "hex max is unsigned long long");
_Static_assert(0x8000000000000000 > 0x7FFFFFFFFFFFFFFF,
               "signed boundary is unsigned long long");
_Static_assert(01000000000000000000000 > 0x7FFFFFFFFFFFFFFF,
               "octal 2^63 is unsigned long long");
_Static_assert(0xFFFFFFFFFFFFFFFF > 0, "unsigned comparison");
_Static_assert((0xFFFFFFFFFFFFFFFF >> 63) == 1, "unsigned shift");
_Static_assert(~0xFFFFFFFFFFFFFFFF == 0, "unsigned complement");
_Static_assert(sizeof(0xFFFFFFFFFFFFFFFF) == sizeof(long long), "literal size");

/* Unsuffixed decimal values up to INT64_MAX take long long. */
_Static_assert(9223372036854775807 == 9223372036854775807LL,
               "decimal INT64_MAX");
_Static_assert(0x7FFFFFFFFFFFFFFF == 9223372036854775807LL, "signed max");

/* Suffixed forms must fit the type the suffix names (ADR 0034). */
_Static_assert(18446744073709551615ULL == 0xFFFFFFFFFFFFFFFFULL,
               "ULL suffix");
#endif

int main(void) {
    return 0;
}
