/* The GCC __atomic_* surface on 8-byte integer objects: the _n forms and the
   value/expected pointer forms, all through the runtime lock. */
#include <stddef.h>

long long wide_value = 0;
unsigned long long wide_bits = 0;

int main(void) {
    long long *wide = &wide_value;
    unsigned long long *bits = &wide_bits;

    if (__atomic_load_n(wide, 5) != 0) return 1;
    __atomic_store_n(wide, 0x100000000LL, 5);
    if (__atomic_load_n(wide, 0) != 0x100000000LL) return 2;

    long long old = __atomic_fetch_add(wide, 0x100000001LL, 0);
    if (old != 0x100000000LL) return 3;
    if (__atomic_load_n(wide, 0) != 0x200000001LL) return 4;

    old = __atomic_add_fetch(wide, 0x100000001LL, 0);
    if (old != 0x300000002LL) return 5;
    if (__atomic_load_n(wide, 0) != 0x300000002LL) return 6;

    old = __atomic_exchange_n(wide, 0x400000004LL, 0);
    if (old != 0x300000002LL) return 7;

    long long expected = 0x400000004LL;
    if (!__atomic_compare_exchange_n(wide, &expected, 0x500000005LL, 0, 5, 5)) return 8;
    if (__atomic_load_n(wide, 0) != 0x500000005LL) return 9;

    long long stale = 3;
    if (__atomic_compare_exchange_n(wide, &stale, 0, 0, 5, 5)) return 10;
    if (stale != 0x500000005LL) return 11;

    /* Non-_n forms take pointers to the value or expected value. */
    long long source = 0x600000006LL;
    long long destination = 0;
    __atomic_load(wide, &destination, 0);
    if (destination != 0x500000005LL) return 12;
    __atomic_store(wide, &source, 0);
    if (__atomic_load_n(wide, 0) != 0x600000006LL) return 13;
    long long exchanged = 0;
    __atomic_exchange(wide, &source, &exchanged, 0);
    if (exchanged != 0x600000006LL || __atomic_load_n(wide, 0) != 0x600000006LL) return 14;
    expected = 0x600000006LL;
    long long desired = 0x700000007LL;
    if (!__atomic_compare_exchange(wide, &expected, &desired, 0, 0, 0)) return 15;
    if (__atomic_load_n(wide, 0) != 0x700000007LL) return 16;
    stale = 9;
    if (__atomic_compare_exchange(wide, &stale, &desired, 0, 0, 0)) return 17;
    if (stale != 0x700000007LL) return 18;

    __atomic_store_n(bits, 0x0F0F0F0F0F0F0F0FULL, 0);
    if (__atomic_fetch_and(bits, 0x00FF00FF00FF00FFULL, 0) != 0x0F0F0F0F0F0F0F0FULL)
        return 19;
    if (__atomic_load_n(bits, 0) != 0x000F000F000F000FULL) return 20;
    if (__atomic_fetch_or(bits, 0x1010101010101010ULL, 0) != 0x000F000F000F000FULL)
        return 21;
    if (__atomic_fetch_xor(bits, 0xFFFFFFFFFFFFFFFFULL, 0) != 0x101F101F101F101FULL)
        return 22;
    if (__atomic_load_n(bits, 0) != 0xEFE0EFE0EFE0EFE0ULL) return 23;
    if (__atomic_fetch_nand(bits, 0xFFFFFFFFFFFFFFFFULL, 0) != 0xEFE0EFE0EFE0EFE0ULL)
        return 24;
    if (__atomic_load_n(bits, 0) != 0x101F101F101F101FULL) return 25;
    if (__atomic_sub_fetch(bits, 0x101F101F101F101FULL, 0) != 0) return 26;
    return 42;
}
