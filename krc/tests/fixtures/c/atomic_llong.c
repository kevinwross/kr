/* 8-byte integer atomic objects use the runtime hash lock: ordinary 64-bit
   load/store and arithmetic bracketed by __krc_atomic_lock/unlock. The checks
   use values above 2^32 so a 32-bit truncation cannot pass. */
#include <stdatomic.h>

_Static_assert(__atomic_always_lock_free(sizeof(int), 0), "int is lock-free");
_Static_assert(!__atomic_always_lock_free(sizeof(long long), 0), "64-bit is lock-based");

_Atomic long long wide = 0;
_Atomic unsigned long long uwide = 0;

int main(void) {
    if (atomic_load(&wide) != 0) return 1;
    atomic_store(&wide, 0x100000000LL);
    if (atomic_load_explicit(&wide, memory_order_seq_cst) != 0x100000000LL) return 2;

    long long old = atomic_fetch_add(&wide, 0x100000001LL);
    if (old != 0x100000000LL) return 3;
    if (atomic_load(&wide) != 0x200000001LL) return 4;

    long long expected = 0x200000001LL;
    if (!atomic_compare_exchange_strong(&wide, &expected, 0x300000003LL)) return 5;
    if (atomic_load(&wide) != 0x300000003LL) return 6;

    /* A failing compare-exchange writes the observed value through expected. */
    long long stale = 1;
    if (atomic_compare_exchange_strong(&wide, &stale, 0)) return 7;
    if (stale != 0x300000003LL) return 8;

    old = atomic_exchange(&wide, 0x400000004LL);
    if (old != 0x300000003LL) return 9;
    if (atomic_load(&wide) != 0x400000004LL) return 10;

    wide = 0x100000001LL;
    wide += 0x100000001LL;
    if (wide != 0x200000002LL) return 11;
    wide -= 2;
    wide++;
    ++wide;
    if (wide != 0x200000002LL) return 12;
    wide *= 2;
    if (wide != 0x400000004LL) return 13;
    wide /= 2;
    if (wide != 0x200000002LL) return 14;
    wide &= ~1LL;
    wide |= 0x100000000LL;
    wide ^= 2LL;
    if (wide != 0x300000000LL) return 15;
    wide <<= 1;
    wide >>= 2;
    if (wide != 0x180000000LL) return 16;

    atomic_llong value = 0;
    atomic_ullong uvalue = 0xFFFFFFFFFFFFFFFFULL;
    atomic_store(&value, 0x100000000LL);
    if (atomic_fetch_sub(&value, 1) != 0x100000000LL) return 17;
    if (atomic_load(&value) != 0xFFFFFFFFLL) return 18;
    if (atomic_fetch_and(&uvalue, 1) != 0xFFFFFFFFFFFFFFFFULL) return 19;
    if (atomic_load(&uvalue) != 1) return 20;

    /* fetch_nand returns the old value and stores ~(old & arg). */
    atomic_store(&value, 0x100000000LL);
    if (__atomic_fetch_nand(&value, 0xFF, 0) != 0x100000000LL) return 21;
    if (atomic_load(&value) != -1LL) return 22;
    if (atomic_is_lock_free(&value)) return 23;
    if (atomic_is_lock_free(&uvalue)) return 24;
    return 42;
}
