/* Atomic pointer objects: __atomic_load/store/exchange, compare-exchange, and
   fetch_add/sub with an integer pointer delta. Returns 42 when every pointer
   value and the scaled arithmetic are exact. */
int *slot = 0;
int values[4] = {10, 20, 30, 40};

int main(void) {
    slot = values;
    int *old = __atomic_fetch_add(&slot, 1, 0);
    if (old != values || slot != values + 1) return 1;
    int *next = __atomic_add_fetch(&slot, 2, 0);
    if (next != values + 3 || slot != values + 3) return 2;
    int *previous = __atomic_fetch_sub(&slot, 1, 0);
    if (previous != values + 3 || slot != values + 2) return 3;
    int *back = __atomic_sub_fetch(&slot, 2, 0);
    if (back != values || slot != values) return 4;

    int *expected = values;
    if (!__atomic_compare_exchange_n(&slot, &expected, values + 2, 0, 0, 0)) return 5;
    if (slot != values + 2 || __atomic_load_n(&slot, 0) != values + 2) return 6;
    expected = values;
    if (__atomic_compare_exchange_n(&slot, &expected, values + 3, 0, 0, 0)) return 7;
    if (expected != values + 2) return 8;
    int *exchanged = __atomic_exchange_n(&slot, values + 1, 0);
    if (exchanged != values + 2 || slot != values + 1) return 9;
    __atomic_store_n(&slot, values + 3, 0);
    if (__atomic_load_n(&slot, 0) != values + 3) return 10;
    return 42;
}
