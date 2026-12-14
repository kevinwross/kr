/* The C11 <stdatomic.h> surface on KR32: atomic_int, atomic_flag, memory_order,
   load/store/exchange/compare-exchange/fetch macros, fences and the lock-free
   predicate. Returns 42 when every operation has the expected result. */
#include <stdatomic.h>

atomic_int counter;
atomic_bool ready;
atomic_flag flag = ATOMIC_FLAG_INIT;

int main(void) {
    atomic_init(&counter, 10);
    if (atomic_load(&counter) != 10) return 1;
    if (atomic_load_explicit(&counter, memory_order_relaxed) != 10) return 2;
    atomic_store(&counter, 20);
    if (atomic_exchange(&counter, 30) != 20) return 3;
    if (atomic_fetch_add(&counter, 5) != 30) return 4;
    if (atomic_load(&counter) != 35) return 5;
    if (atomic_fetch_sub(&counter, 3) != 35) return 6;
    if (atomic_load(&counter) != 32) return 7;

    int expected = 32;
    if (!atomic_compare_exchange_strong(&counter, &expected, 40)) return 8;
    if (atomic_load(&counter) != 40) return 9;
    expected = 0;
    if (atomic_compare_exchange_weak(&counter, &expected, 41)) return 10;
    if (expected != 40) return 11;
    if (atomic_load(&counter) != 40) return 12;
    if (!atomic_compare_exchange_strong_explicit(
            &counter, &expected, 41, memory_order_seq_cst, memory_order_seq_cst)) {
        return 13;
    }
    if (atomic_load(&counter) != 41) return 14;

    if (atomic_flag_test_and_set(&flag)) return 15;
    if (!atomic_flag_test_and_set(&flag)) return 16;
    atomic_flag_clear(&flag);
    if (atomic_flag_test_and_set(&flag)) return 17;
    atomic_flag_clear_explicit(&flag, memory_order_relaxed);

    atomic_thread_fence(memory_order_seq_cst);
    atomic_signal_fence(memory_order_seq_cst);
    if (!atomic_is_lock_free(&counter)) return 18;
    atomic_fetch_or(&counter, 1);
    if (atomic_load(&counter) != 41) return 19;
    atomic_fetch_xor(&counter, 8);
    if (atomic_load(&counter) != 33) return 20;
    atomic_fetch_and(&counter, 63);
    if (atomic_load(&counter) != 33) return 21;

    atomic_store(&ready, 1);
    if (!atomic_load(&ready)) return 22;
    if (!atomic_exchange(&ready, 0)) return 23;
    if (atomic_load(&ready)) return 24;
    return 42;
}
