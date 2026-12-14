// <atomic> on KR32: std::atomic<T> load, store, exchange, compare_exchange and
// the fetch family; atomic_flag and its free helpers; the integer aliases and
// their assignment and conversion; is_lock_free; the fences; atomic_init; and
// pointer atomics through a pointer typedef (krc drops pointer indirection from
// a template argument, so `atomic<int*>` is not spellable). Returns 42 when
// every check holds and a distinct nonzero code for the first failure.

#include <atomic>

typedef int* intptr;

int main() {
    // A default-constructed atomic is zero.
    std::atomic<int> counter;
    if (counter.load() != 0) {
        return 1;
    }

    // Constructor, conversion to int, assignment, and load/store with orders.
    std::atomic<int> value(5);
    int first = value;
    if (first != 5) {
        return 2;
    }
    value = 7;
    if (value.load() != 7) {
        return 3;
    }
    int converted = value;
    if (converted != 7) {
        return 4;
    }
    value.store(9, std::memory_order_release);
    if (value.load(std::memory_order_acquire) != 9) {
        return 5;
    }

    // exchange returns the value it replaced.
    if (value.exchange(11, std::memory_order_acq_rel) != 9) {
        return 6;
    }
    if (value.load(std::memory_order_relaxed) != 11) {
        return 7;
    }

    // compare_exchange_strong: a successful exchange leaves the expected value
    // alone; a failed one writes the observed value through it.
    int expected = 11;
    if (!value.compare_exchange_strong(expected, 13)) {
        return 8;
    }
    if (value.load() != 13) {
        return 9;
    }
    expected = 100;
    if (value.compare_exchange_strong(expected, 200)) {
        return 10;
    }
    if (expected != 13) {
        return 11;
    }
    if (value.load() != 13) {
        return 12;
    }

    // The weak form behaves strongly on KR32 and reports the observed value on
    // failure just as the strong form does.
    expected = 100;
    if (value.compare_exchange_weak(expected, 300, std::memory_order_acq_rel,
                                    std::memory_order_acquire)) {
        return 13;
    }
    if (expected != 13) {
        return 14;
    }
    expected = 13;
    if (!value.compare_exchange_weak(expected, 17)) {
        return 15;
    }
    if (value.load() != 17) {
        return 16;
    }

    // The fetch operations return the value they replaced.
    if (value.fetch_add(3) != 17) {
        return 17;
    }
    if (value.load() != 20) {
        return 18;
    }
    if (value.fetch_sub(5, std::memory_order_relaxed) != 20) {
        return 19;
    }
    if (value.load() != 15) {
        return 20;
    }
    if (value.fetch_or(48) != 15) {
        return 21;
    }
    if (value.load() != 63) {
        return 22;
    }
    if (value.fetch_and(15) != 63) {
        return 23;
    }
    if (value.load() != 15) {
        return 24;
    }
    if (value.fetch_xor(5) != 15) {
        return 25;
    }
    if (value.load() != 10) {
        return 26;
    }

    // atomic_init stores into an already constructed object.
    std::atomic<int> late;
    std::atomic_init(&late, 21);
    if (late.load() != 21) {
        return 27;
    }

    // A fresh flag is clear; test_and_set sets it and reports the old state;
    // clear resets it; test reads it without changing it.
    std::atomic_flag flag;
    if (flag.test()) {
        return 28;
    }
    if (flag.test_and_set()) {
        return 29;
    }
    if (!flag.test()) {
        return 30;
    }
    flag.clear();
    if (flag.test()) {
        return 31;
    }

    // ATOMIC_FLAG_INIT clears it; the free helpers reach the same operations.
    std::atomic_flag ready = ATOMIC_FLAG_INIT;
    if (ready.test_and_set()) {
        return 32;
    }
    if (!atomic_flag_test_and_set(&ready)) {
        return 33;
    }
    atomic_flag_clear(&ready);
    if (ready.test()) {
        return 34;
    }

    // The integer aliases construct, convert and assign.
    std::atomic_int signed_counter(1);
    if (signed_counter.fetch_add(1) != 1) {
        return 35;
    }
    if (signed_counter.load() != 2) {
        return 36;
    }
    int signed_value = signed_counter;
    if (signed_value != 2) {
        return 37;
    }
    std::atomic_uint users(0);
    if (users.fetch_add(2) != 0) {
        return 38;
    }
    unsigned int user_count = users;
    if (user_count != 2) {
        return 39;
    }
    std::atomic_long distance(10);
    long distance_value = distance;
    if (distance_value != 10) {
        return 40;
    }
    std::atomic_ulong total(3);
    unsigned long total_value = total;
    if (total_value != 3) {
        return 41;
    }
    std::atomic_char letter('A');
    char letter_value = letter;
    if (letter_value != 'A') {
        return 43;
    }
    std::atomic_short small(300);
    short small_value = small;
    if (small_value != 300) {
        return 44;
    }
    std::atomic_uchar byte(7);
    unsigned char byte_value = byte;
    if (byte_value != 7) {
        return 45;
    }
    std::atomic_ushort half(500);
    unsigned short half_value = half;
    if (half_value != 500) {
        return 46;
    }
    std::atomic_size_t count(4);
    size_t count_value = count;
    if (count_value != 4) {
        return 47;
    }
    std::atomic_ptrdiff_t offset(5);
    ptrdiff_t offset_value = offset;
    if (offset_value != 5) {
        return 48;
    }

    // A bool needs its own conversion operator, so atomic<bool> is the one
    // explicit specialization.
    std::atomic_bool open;
    open = true;
    bool open_value = open;
    if (!open_value) {
        return 49;
    }
    open = false;
    if (open.load()) {
        return 50;
    }
    bool expected_bool = false;
    if (!open.compare_exchange_strong(expected_bool, true)) {
        return 51;
    }
    if (!open.load()) {
        return 52;
    }

    // Every supported size is lock-free on KR32: 4-byte operations use LL/SC
    // directly and 1- and 2-byte operations are LL/SC read-modify-write loops.
    if (!value.is_lock_free()) {
        return 53;
    }
    if (!letter.is_lock_free()) {
        return 54;
    }

    // The fences lower to the FENCE instruction; the VM is sequentially
    // consistent, so they have no further observable effect.
    atomic_thread_fence(std::memory_order_seq_cst);
    atomic_signal_fence(std::memory_order_acquire);

    // Pointer atomics through a pointer typedef: load, store, exchange and a
    // compare_exchange whose failure writes the observed pointer through the
    // expected pointer. There is no conversion operator for a pointer instance.
    int target = 77;
    std::atomic<intptr> slot;
    if (slot.load() != 0) {
        return 55;
    }
    slot.store(&target);
    if (slot.load() != &target) {
        return 56;
    }
    int* old_pointer = slot.exchange(&target);
    if (old_pointer != &target) {
        return 57;
    }
    int* expected_pointer = 0;
    if (slot.compare_exchange_strong(expected_pointer, &target)) {
        return 58;
    }
    if (expected_pointer != &target) {
        return 59;
    }

    // A spinlock and a refcount built from the primitives above: the lock
    // relies on a weak compare_exchange from the free state, and the refcount
    // on fetch_add/fetch_sub returning the previous count.
    std::atomic<bool> held;
    held.store(false);
    bool expected_free = false;
    while (!held.compare_exchange_weak(expected_free, true)) {
        expected_free = false;
    }
    if (!held.load()) {
        return 60;
    }
    held.store(false);
    if (held.load()) {
        return 61;
    }
    std::atomic<int> references(0);
    if (references.fetch_add(1) != 0) {
        return 62;
    }
    if (references.fetch_add(1) != 1) {
        return 63;
    }
    if (references.fetch_sub(1) != 2) {
        return 64;
    }
    if (references.fetch_sub(1) != 1) {
        return 65;
    }
    if (references.load() != 0) {
        return 66;
    }

    return 42;
}
