/*
 * Target-dependent integer promotion of unary +, - and ~ in C constant
 * expressions. C 6.5.3.3 applies the integer promotions of 6.3.1.1 before the
 * operator, so the result type, not only the numeric value, follows the target:
 *
 *  - char, signed short, _Bool and unsigned char promote to int everywhere;
 *  - unsigned long keeps its own 32-bit unsigned type;
 *  - unsigned short promotes to unsigned int on KR216, whose 16-bit int cannot
 *    represent 0..65535, but to int on KR32 and KR232, whose int is 32 bits.
 *
 * The reproducer is `_Static_assert((~(unsigned short)0x8000) == 32767)`: the
 * result is the unsigned int 0x7FFF on KR216 and the signed int -32769 on
 * KR32/KR232. The same promotion decides unsigned comparisons (`~u16 == -1`),
 * wraparound arithmetic, logical vs arithmetic right shift, `sizeof` (an
 * unsigned 16-bit size_t on KR216), unsigned literals (`0u`, `0x8000`) and
 * 64-bit unsigned long long where it exists (KR32 and KR216; KR232 has no
 * 64-bit integer type). The negative cases are rejected/pinned by the Sema
 * unit tests; this fixture is the compile-time positive matrix.
 */

/* Signed sub-word, _Bool, unsigned char and unsigned long: same on all targets. */
_Static_assert(~0 == -1, "int complement");
_Static_assert(~1 == -2, "int complement one");
enum UnaryPromotionEnum { UnaryOne = 1 };
_Static_assert(~UnaryOne == -2, "enum constant promotes to int");
_Static_assert(-1 == -1, "int negation");
_Static_assert(+1 == 1, "int plus");
_Static_assert(~(unsigned char)0xFF == -256, "unsigned char promotes to int");
_Static_assert(-(unsigned char)0x80 == -128, "unsigned char negation");
_Static_assert(+(unsigned char)0x80 == 128, "unsigned char plus");
_Static_assert(~(signed char)0x80 == 127, "signed char promotes to int");
_Static_assert(-(signed char)0x80 == 128, "signed char negation widens");
_Static_assert(~(_Bool)1 == -2, "_Bool promotes to int");
_Static_assert(-(_Bool)1 == -1, "_Bool negation");
_Static_assert(~(short)0 == -1, "short promotes to int");
_Static_assert(-(short)1 == -1, "short negation");
_Static_assert(~(signed short)0x7FFF == -32768, "signed short complement");
_Static_assert(-(signed short)0x7FFF == -32767, "signed short negation");
_Static_assert(~(unsigned long)0 == 4294967295ul, "unsigned long stays unsigned");
_Static_assert(-(unsigned long)1 == 4294967295ul, "unsigned long negation wraps");
_Static_assert((~(unsigned long)0) == -1L, "unsigned long compares as unsigned");

#if defined(__kr216__)
/* KR216: 16-bit int, so unsigned short promotes to unsigned int. */
_Static_assert((~(unsigned short)0x8000) == 32767,
               "unsigned short is unsigned int on KR216");
_Static_assert((~(unsigned short)0) == 65535, "complement is unsigned 16-bit");
_Static_assert((~(unsigned short)0) == -1, "unsigned int compares as unsigned");
_Static_assert((~(unsigned short)0) > -1L, "signed long represents unsigned int");
_Static_assert((~(unsigned short)0) != -1L, "unsigned int differs from -1L");
_Static_assert((~(unsigned short)0x8000) >> 1 == 16383,
               "logical shift of an unsigned result");
_Static_assert((~(unsigned short)0x8000) + 1 == 32768, "unsigned 16-bit wrap");
_Static_assert((~(unsigned short)0x8000) * 2 == 65534, "unsigned multiply");
_Static_assert(-(unsigned short)0x8000 == 32768, "negated unsigned short");
_Static_assert(-(unsigned short)0xFFFF == 1, "unsigned short negation wraps");
_Static_assert((~(unsigned short)0xFFFF) == 0, "unsigned short complement of max");
_Static_assert(+(unsigned short)0x8000 == 32768, "unsigned short plus");
_Static_assert((unsigned short)0x8000 + (unsigned short)0x8000 == 0,
               "paired unsigned short add wraps");
_Static_assert((~(unsigned int)0) == 65535, "unsigned int wraps at 16 bits");
_Static_assert(-(unsigned int)1 == 65535, "unsigned int negation wraps");
_Static_assert(~0u == 65535u, "unsigned int literal");
_Static_assert(~0x8000 == 32767, "hex literal takes unsigned int");
_Static_assert((~sizeof(int)) == 65533, "sizeof promotes from unsigned short");
#else
/* KR32/KR232: 32-bit int represents every unsigned short value. */
_Static_assert((~(unsigned short)0x8000) == -32769,
               "unsigned short promotes to int");
_Static_assert((~(unsigned short)0) == -1, "signed int result");
_Static_assert((~(unsigned short)0) == -1L, "int converts to long");
_Static_assert(!((~(unsigned short)0) > -1L), "not greater than -1");
_Static_assert((~(unsigned short)0x8000) >> 1 == -16385,
               "arithmetic shift of a signed result");
_Static_assert((~(unsigned short)0x8000) + 1 == -32768, "signed add");
_Static_assert((~(unsigned short)0x8000) * 2 == -65538, "signed multiply");
_Static_assert(-(unsigned short)0x8000 == -32768, "signed int negation");
_Static_assert(-(unsigned short)0xFFFF == -65535, "signed int negation");
_Static_assert((~(unsigned short)0xFFFF) == -65536, "signed int complement");
_Static_assert(+(unsigned short)0x8000 == 32768, "unsigned short plus");
_Static_assert((unsigned short)0x8000 + (unsigned short)0x8000 == 65536,
               "paired unsigned short add is signed int");
_Static_assert(~(unsigned int)0 == 4294967295u, "unsigned int wraps at 32 bits");
_Static_assert(-(unsigned int)1 == 4294967295u, "unsigned int negation wraps");
_Static_assert(~0u == 4294967295u, "unsigned int literal");
_Static_assert(~0x8000 == -32769, "hex literal takes int");
_Static_assert((~sizeof(int)) == 4294967291u, "sizeof is unsigned int");
#endif

#if defined(__kr32__) || defined(__kr216__)
/* KR32 and KR216 have a 64-bit unsigned long long; KR232 has no long long. */
_Static_assert(~(unsigned long long)0 == 18446744073709551615ull,
               "unsigned long long complement");
_Static_assert(-(unsigned long long)1 == 18446744073709551615ull,
               "unsigned long long negation wraps");
_Static_assert((~(unsigned long long)0) == -1LL,
               "unsigned long long compares as unsigned");
#endif

int main(void) {
    return 0;
}
