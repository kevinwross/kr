// C++17 std::atomic<long double> and the atomic_flag member/free-helper surface
// on KR32. long double is eight bytes and has its own full specialization: the
// value constructor, conversion to long double, assignment, load, store,
// exchange, compare_exchange and the floating fetch_add/fetch_sub all name long
// double, and the instance is lock-based (not lock-free). The atomic_flag
// member functions and the free helpers are distinct symbols, so each set
// reaches its own body in either call order. Returns 42 when every check holds
// and a distinct nonzero code for the first failure.

#include <atomic>

#if !defined(ATOMIC_LONG_DOUBLE_LOCK_FREE) || ATOMIC_LONG_DOUBLE_LOCK_FREE != 0
#error "ATOMIC_LONG_DOUBLE_LOCK_FREE must be 0"
#endif
#if !defined(ATOMIC_DOUBLE_LOCK_FREE) || ATOMIC_DOUBLE_LOCK_FREE != 0
#error "ATOMIC_DOUBLE_LOCK_FREE must be 0"
#endif

int main() {
    // A default-constructed long double atomic is zero.
    std::atomic<long double> zero;
    if (zero.load() != 0.0L) {
        return 1;
    }
    if (zero.is_lock_free()) {
        return 2;
    }

    // Constructor, conversion, assignment, load and store.
    std::atomic<long double> value(1.5L);
    long double first = value;
    if (first != 1.5L) {
        return 3;
    }
    value.store(2.25L, std::memory_order_release);
    if (value.load(std::memory_order_acquire) != 2.25L) {
        return 4;
    }
    value = 3.75L;
    long double converted = value;
    if (converted != 3.75L) {
        return 5;
    }
    value.store(4.5L);
    if (value.load() != 4.5L) {
        return 6;
    }

    // exchange returns the old value and installs the new one.
    if (value.exchange(5.25L, std::memory_order_acq_rel) != 4.5L) {
        return 7;
    }
    if (value.load(std::memory_order_relaxed) != 5.25L) {
        return 8;
    }

    // compare_exchange writes the observed value through expected on failure
    // and stores desired on success.
    long double expected = 100.0L;
    if (value.compare_exchange_strong(expected, 6.5L)) {
        return 9;
    }
    if (expected != 5.25L) {
        return 10;
    }
    if (!value.compare_exchange_strong(expected, 6.5L)) {
        return 11;
    }
    if (value.load() != 6.5L) {
        return 12;
    }
    long double weak_expected = 100.0L;
    if (value.compare_exchange_weak(weak_expected, 7.5L)) {
        return 13;
    }
    if (weak_expected != 6.5L) {
        return 14;
    }
    if (!value.compare_exchange_weak(weak_expected, 7.5L)) {
        return 15;
    }
    if (value.load() != 7.5L) {
        return 16;
    }

    // The floating fetch family: the delta is long double, and the old value is
    // returned.
    if (value.fetch_add(0.5L) != 7.5L) {
        return 17;
    }
    if (value.load() != 8.0L) {
        return 18;
    }
    if (value.fetch_sub(0.25L, std::memory_order_relaxed) != 8.0L) {
        return 19;
    }
    if (value.load() != 7.75L) {
        return 20;
    }
    if (value.is_lock_free()) {
        return 21;
    }

    // The non-member operations on atomic<long double>, including the
    // lock-free query.
    std::atomic_store(&value, 9.5L);
    if (std::atomic_load(&value) != 9.5L) {
        return 22;
    }
    if (std::atomic_exchange(&value, 10.5L) != 9.5L) {
        return 23;
    }
    long double free_expected = 10.5L;
    if (!std::atomic_compare_exchange_strong(&value, &free_expected, 11.5L)) {
        return 24;
    }
    if (std::atomic_load(&value) != 11.5L) {
        return 25;
    }
    free_expected = 100.0L;
    if (std::atomic_compare_exchange_weak(&value, &free_expected, 12.5L)) {
        return 26;
    }
    if (free_expected != 11.5L) {
        return 27;
    }
    if (std::atomic_fetch_add(&value, 0.5L) != 11.5L) {
        return 28;
    }
    if (std::atomic_fetch_sub(&value, 1.0L) != 12.0L) {
        return 29;
    }
    if (std::atomic_load(&value) != 11.0L) {
        return 30;
    }
    if (std::atomic_is_lock_free(&value)) {
        return 31;
    }

    // atomic_flag: the member test/test_and_set/clear and the free helpers are
    // separate symbols, so calling one after the other reaches each body and
    // neither aliases the other.
    std::atomic_flag flag;
    if (flag.test()) {
        return 32;
    }
    if (flag.test_and_set()) {
        return 33;
    }
    if (!flag.test()) {
        return 34;
    }
    flag.clear();
    if (flag.test()) {
        return 35;
    }
    if (flag.test_and_set(std::memory_order_acq_rel)) {
        return 36;
    }
    flag.clear(std::memory_order_release);
    if (flag.test(std::memory_order_acquire)) {
        return 37;
    }
    if (atomic_flag_test(&flag)) {
        return 38;
    }
    if (atomic_flag_test_and_set(&flag)) {
        return 39;
    }
    if (!atomic_flag_test_explicit(&flag, std::memory_order_acquire)) {
        return 40;
    }
    atomic_flag_clear(&flag);
    if (atomic_flag_test_and_set_explicit(&flag, std::memory_order_acq_rel)) {
        return 41;
    }
    atomic_flag_clear_explicit(&flag, std::memory_order_release);
    if (atomic_flag_test(&flag)) {
        return 43;
    }

    return 42;
}
