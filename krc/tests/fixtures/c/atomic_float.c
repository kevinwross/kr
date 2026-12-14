/* _Atomic float/double and the floating GCC __atomic_* surface. A 4-byte float
   is bitcast to i32 and stays on the lock-free path; a double uses the runtime
   lock and compares its bit pattern for compare-exchange. */
#include <stdatomic.h>

_Atomic float gf = 0.0f;
_Atomic double gd = 0.0;

int main(void) {
    if (atomic_load(&gf) != 0.0f) return 1;
    atomic_store(&gf, 1.5f);
    if (atomic_load(&gf) != 1.5f) return 2;

    float oldf = atomic_fetch_add(&gf, 0.5f);
    if (oldf != 1.5f || atomic_load(&gf) != 2.0f) return 3;
    float newf = __atomic_add_fetch(&gf, 1.25f, 0);
    if (newf != 3.25f || atomic_load(&gf) != 3.25f) return 4;
    oldf = atomic_fetch_sub(&gf, 0.25f);
    if (oldf != 3.25f || atomic_load(&gf) != 3.0f) return 5;
    oldf = atomic_exchange(&gf, 5.0f);
    if (oldf != 3.0f || atomic_load(&gf) != 5.0f) return 6;

    float expectedf = 3.0f;
    if (atomic_compare_exchange_strong(&gf, &expectedf, 6.0f)) return 7;
    if (expectedf != 5.0f) return 8;
    expectedf = 5.0f;
    if (!atomic_compare_exchange_strong(&gf, &expectedf, 6.0f)) return 9;
    if (atomic_load(&gf) != 6.0f) return 10;

    gf += 1.5f;
    gf -= 0.5f;
    gf *= 2.0f;
    gf /= 4.0f;
    gf++;
    ++gf;
    gf--;
    if (gf != 4.5f) return 11;

    if (atomic_load(&gd) != 0.0) return 12;
    atomic_store(&gd, 2.5);
    if (atomic_load(&gd) != 2.5) return 13;
    double oldd = atomic_fetch_add(&gd, 1.25);
    if (oldd != 2.5 || atomic_load(&gd) != 3.75) return 14;
    double newd = __atomic_sub_fetch(&gd, 0.75, 0);
    if (newd != 3.0 || atomic_load(&gd) != 3.0) return 15;
    oldd = atomic_exchange(&gd, 8.5);
    if (oldd != 3.0 || atomic_load(&gd) != 8.5) return 16;

    double expectedd = 1.0;
    if (atomic_compare_exchange_strong(&gd, &expectedd, 9.5)) return 17;
    if (expectedd != 8.5) return 18;
    expectedd = 8.5;
    if (!atomic_compare_exchange_strong(&gd, &expectedd, 9.5)) return 19;
    if (atomic_load(&gd) != 9.5) return 20;

    gd += 0.5;
    gd -= 0.25;
    gd *= 2.0;
    gd /= 4.0;
    gd++;
    --gd;
    if (gd != 4.875) return 21;

    float sourcef = 7.25f;
    float destinationf = 0.0f;
    __atomic_load(&gf, &destinationf, 0);
    if (destinationf != 4.5f) return 22;
    __atomic_store(&gf, &sourcef, 0);
    if (__atomic_load_n(&gf, 0) != 7.25f) return 23;
    __atomic_exchange(&gf, &sourcef, &destinationf, 0);
    if (destinationf != 7.25f || __atomic_load_n(&gf, 0) != 7.25f) return 24;

    double source_d = 12.5;
    double destination_d = 0.0;
    __atomic_load(&gd, &destination_d, 0);
    if (destination_d != 4.875) return 25;
    __atomic_store(&gd, &source_d, 0);
    if (__atomic_load_n(&gd, 0) != 12.5) return 26;
    __atomic_exchange(&gd, &source_d, &destination_d, 0);
    if (destination_d != 12.5 || __atomic_load_n(&gd, 0) != 12.5) return 27;
    return 42;
}
