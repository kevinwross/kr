#ifndef KRC_LIMITS_H
#define KRC_LIMITS_H

/*
 * One header for the family; the target profile chooses the values.
 *
 * krc predefines the target macro (__kr32__, __kr64__, __kr216__, __kr232__)
 * from TargetProfile::macro before any header is read, and the driver puts
 * sysroot/include ahead of sysroot/<target>/include, so a per-target copy could
 * not override this file anyway. Guarding by the profile keeps these limits
 * tied to the same target table that sets the type widths:
 *
 *   kr32  ILP32: char 8, short 16, int 32, long 32, long long 64
 *   kr64  LP64:  char 8, short 16, int 32, long 64, long long 64
 *   kr216 IP16:  char 8, short 16, int 16, long 32, long long 64
 *   kr232 ILP32: char 8, short 16, int 32, long 32, no long long
 */
#define CHAR_BIT 8
#define SCHAR_MIN (-128)
#define SCHAR_MAX 127
#define UCHAR_MAX 255
#define CHAR_MIN (-128)
#define CHAR_MAX 127
#define SHRT_MIN (-32767 - 1)
#define SHRT_MAX 32767
#define USHRT_MAX 65535

#if defined(__kr216__)
/* KR216 has a 16-bit int and pointer, and a 32-bit long. */
#define INT_MIN (-32767 - 1)
#define INT_MAX 32767
#define UINT_MAX 65535U
#define LONG_MIN (-2147483647L - 1)
#define LONG_MAX 2147483647L
#define ULONG_MAX 4294967295UL
#define PTRDIFF_MIN (-32767 - 1)
#define PTRDIFF_MAX 32767
#define SIZE_MAX 65535U
#elif defined(__kr64__)
/* KR64 is LP64: int stays 32 bits and long is 64 bits. */
#define INT_MIN (-2147483647 - 1)
#define INT_MAX 2147483647
#define UINT_MAX 4294967295U
#define LONG_MIN (-9223372036854775807L - 1)
#define LONG_MAX 9223372036854775807L
#define ULONG_MAX 18446744073709551615UL
#define PTRDIFF_MIN (-9223372036854775807L - 1)
#define PTRDIFF_MAX 9223372036854775807L
#define SIZE_MAX 18446744073709551615UL
#else
/* KR32 and KR232 are ILP32: int and long are 32 bits. */
#define INT_MIN (-2147483647 - 1)
#define INT_MAX 2147483647
#define UINT_MAX 4294967295U
#define LONG_MIN (-2147483647L - 1)
#define LONG_MAX 2147483647L
#define ULONG_MAX 4294967295UL
#define PTRDIFF_MIN (-2147483647L - 1)
#define PTRDIFF_MAX 2147483647L
#define SIZE_MAX 4294967295U
#endif

/* KR232 has no long long type (long_long_bits is zero), so the C11 limits
 * that name long long are not defined there. */
#if !defined(__kr232__)
#define LLONG_MIN (-9223372036854775807LL - 1)
#define LLONG_MAX 9223372036854775807LL
#define ULLONG_MAX 18446744073709551615ULL
#endif

#endif
