/* The GCC __atomic_* surface on plain int objects: load/store/exchange,
   compare-exchange (strong and weak), fetch and *_fetch forms, and the
   non-_n pointer forms. Returns 42 when every result matches. */
int main(void) {
    int value = 0;
    int expected = 0;
    int destination = 0;

    __atomic_store_n(&value, 10, 0);
    if (__atomic_load_n(&value, 0) != 10) return 1;
    if (__atomic_exchange_n(&value, 20, 0) != 10) return 2;
    if (__atomic_fetch_add(&value, 5, 0) != 20) return 3;
    if (__atomic_add_fetch(&value, 5, 0) != 30) return 4;
    if (__atomic_fetch_sub(&value, 2, 0) != 30) return 5;
    if (__atomic_sub_fetch(&value, 2, 0) != 26) return 6;
    if (__atomic_fetch_and(&value, 15, 0) != 26) return 7;
    if (__atomic_fetch_or(&value, 16, 0) != 10) return 8;
    if (__atomic_fetch_xor(&value, 8, 0) != 26) return 9;
    if (__atomic_load_n(&value, 0) != 18) return 10;

    /* 18 & 15 == 2, ~2 == -3; then -3 & 15 == 13, ~13 == -14. fetch_nand
       returns the old value and nand_fetch returns the new one. */
    if (__atomic_fetch_nand(&value, 15, 0) != 18) return 11;
    if (__atomic_load_n(&value, 0) != -3) return 12;
    if (__atomic_nand_fetch(&value, 15, 0) != -14) return 13;
    if (__atomic_load_n(&value, 0) != -14) return 14;

    expected = -14;
    if (!__atomic_compare_exchange_n(&value, &expected, 7, 0, 0, 0)) return 15;
    if (__atomic_load_n(&value, 0) != 7) return 16;
    expected = 100;
    if (__atomic_compare_exchange_n(&value, &expected, 9, 1, 0, 0)) return 17;
    if (expected != 7) return 18;
    if (__atomic_load_n(&value, 0) != 7) return 19;

    int source = 42;
    int replacement = 50;
    int desired = 60;
    __atomic_store(&value, &source, 0);
    __atomic_load(&value, &destination, 0);
    if (destination != 42) return 20;
    __atomic_exchange(&value, &replacement, &destination, 0);
    if (destination != 42 || __atomic_load_n(&value, 0) != 50) return 21;
    expected = 50;
    if (!__atomic_compare_exchange(&value, &expected, &desired, 0, 0, 0)) return 22;
    if (__atomic_load_n(&value, 0) != 60) return 24;

    __atomic_thread_fence(0);
    __atomic_signal_fence(0);
    if (!__atomic_always_lock_free(sizeof(int), 0)) return 25;
    if (__atomic_always_lock_free(sizeof(long long), 0)) return 26;
    return 42;
}
