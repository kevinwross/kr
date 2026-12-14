/* Values that live across the runtime lock calls must survive the CALL
   clobber: a first load result used after a second atomic load, a result passed
   to a helper, loop-local accumulators, and an atomic member address computed
   once for lock and unlock. Run at -O0, -O1 and -O2. */
#include <stdatomic.h>

_Atomic long long wide_a = 0;
_Atomic long long wide_b = 0;

struct WideCell {
    long long padding;
    _Atomic long long value;
};

long long combine(long long x, long long y) {
    return x * 100 + y;
}

int main(void) {
    __atomic_store_n(&wide_a, 0x100000001LL, 0);
    __atomic_store_n(&wide_b, 0x200000002LL, 0);

    long long sum = __atomic_load_n(&wide_a, 0) + __atomic_load_n(&wide_b, 0);
    if (sum != 0x300000003LL) return 1;

    long long combined = combine(__atomic_load_n(&wide_a, 0), __atomic_load_n(&wide_b, 0));
    if (combined != 0x100000001LL * 100 + 0x200000002LL) return 2;

    long long total = 0;
    for (int i = 0; i < 8; i++) {
        total += __atomic_load_n(&wide_a, 0);
    }
    if (total != 8 * 0x100000001LL) return 3;

    _Atomic long long counter = 0;
    for (int i = 0; i < 8; i++) {
        counter += 3;
    }
    if (counter != 24) return 4;

    struct WideCell cell;
    cell.padding = 0;
    cell.value = 0x100000000LL;
    cell.value += 1;
    if (cell.value != 0x100000001LL) return 5;
    if (__atomic_load_n(&cell.value, 0) != 0x100000001LL) return 6;

    _Atomic long long *pointer = &cell.value;
    *pointer += 2;
    if (cell.value != 0x100000003LL) return 7;

    long long old = __atomic_fetch_add(&cell.value, 0x100000001LL, 0);
    if (old != 0x100000003LL) return 8;
    if (__atomic_load_n(&cell.value, 0) != 0x200000004LL) return 9;
    return 42;
}
