// <atomic> on KR32: std::atomic<T> load, store, exchange, compare_exchange and
// the fetch family for the 1/2/4-byte integer, 64-bit integer, pointer and
// floating instances; atomic_flag and its free helpers; the aliases (including
// the 64-bit ones) with assignment and conversion; is_lock_free; the fences;
// atomic_init; pointer atomics through a pointer typedef and directly as
// std::atomic<int*>; and spinlock/refcount patterns. 8-byte atomics use the
// runtime lock and are not lock-free. Returns 42 when every check holds and a
// distinct nonzero code for the first failure.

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

    // atomic_init stores into an already constructed object, and deduces the
    // instance from the object's own type: a wrong instance would show up as a
    // wrong width here. The value passed must have the atomic's type (as the
    // standard's deduction requires).
    std::atomic<int> late;
    std::atomic_init(&late, 21);
    if (late.load() != 21) {
        return 27;
    }
    std::atomic<short> late_short;
    std::atomic_init(&late_short, (short)5);
    if (late_short.load() != 5) {
        return 141;
    }
    std::atomic_bool late_bool;
    std::atomic_init(&late_bool, true);
    if (!late_bool.load()) {
        return 142;
    }
    std::atomic<long long> late_wide;
    std::atomic_init(&late_wide, 0x100000001LL);
    if (late_wide.load() != 0x100000001LL) {
        return 143;
    }
    std::atomic_ullong late_uwide;
    std::atomic_init(&late_uwide, 0xFFFFFFFF00000000ULL);
    if (late_uwide.load() != 0xFFFFFFFF00000000ULL) {
        return 144;
    }
    std::atomic<float> late_float;
    std::atomic_init(&late_float, 1.5f);
    if (late_float.load() != 1.5f) {
        return 145;
    }
    std::atomic<double> late_double;
    std::atomic_init(&late_double, 2.5);
    if (late_double.load() != 2.5) {
        return 146;
    }
    int late_target = 3;
    std::atomic<int*> late_pointer;
    std::atomic_init(&late_pointer, &late_target);
    if (late_pointer.load() != &late_target) {
        return 147;
    }
    std::atomic_int64_t late_int64;
    std::atomic_init(&late_int64, 0x200000002LL);
    if (late_int64.load() != 0x200000002LL) {
        return 148;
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

    // 64-bit integers: the value spans two words, so every operation is
    // bracketed by the runtime lock around ordinary 64-bit loads, stores and
    // arithmetic. The constants cross the 32-bit boundary, so a value that only
    // moved one word would fail the checks.
    std::atomic<long long> wide(0xFFFFFFFFLL);
    if (wide.load() != 0xFFFFFFFFLL) {
        return 70;
    }
    wide.store(0x100000000LL, std::memory_order_release);
    if (wide.load(std::memory_order_acquire) != 0x100000000LL) {
        return 71;
    }
    if (wide.exchange(0x200000001LL, std::memory_order_acq_rel) != 0x100000000LL) {
        return 72;
    }
    long long wide_expected = 0x200000001LL;
    if (!wide.compare_exchange_strong(wide_expected, 0x300000002LL)) {
        return 73;
    }
    if (wide.load() != 0x300000002LL) {
        return 74;
    }
    wide_expected = 7LL;
    if (wide.compare_exchange_strong(wide_expected, 9LL)) {
        return 75;
    }
    if (wide_expected != 0x300000002LL) {
        return 76;
    }
    if (wide.load() != 0x300000002LL) {
        return 77;
    }
    // The weak form behaves strongly and writes the observed value through
    // expected on failure as well.
    wide_expected = 11LL;
    if (wide.compare_exchange_weak(wide_expected, 12LL)) {
        return 78;
    }
    if (wide_expected != 0x300000002LL) {
        return 79;
    }

    // fetch_add/fetch_sub return the old value and carry across the word split;
    // a 64-bit delta is not truncated to 32 bits.
    std::atomic<long long> carry(0xFFFFFFFFLL);
    if (carry.fetch_add(1LL) != 0xFFFFFFFFLL) {
        return 80;
    }
    if (carry.load() != 0x100000000LL) {
        return 81;
    }
    if (carry.fetch_sub(1LL) != 0x100000000LL) {
        return 82;
    }
    if (carry.load() != 0xFFFFFFFFLL) {
        return 83;
    }
    if (carry.fetch_add(0x100000000LL) != 0xFFFFFFFFLL) {
        return 84;
    }
    if (carry.load() != 0x1FFFFFFFFLL) {
        return 85;
    }
    if (carry.fetch_and(0xFFFFFFFFLL) != 0x1FFFFFFFFLL) {
        return 86;
    }
    if (carry.load() != 0xFFFFFFFFLL) {
        return 87;
    }
    if (carry.fetch_or(0x100000000LL) != 0xFFFFFFFFLL) {
        return 88;
    }
    if (carry.load() != 0x1FFFFFFFFLL) {
        return 89;
    }
    if (carry.fetch_xor(0x1FFFFFFFFLL) != 0x1FFFFFFFFLL) {
        return 90;
    }
    if (carry.load() != 0LL) {
        return 91;
    }
    // An 8-byte atomic is not lock-free on KR32: it is bracketed by the runtime
    // lock around ordinary 64-bit instructions.
    if (carry.is_lock_free()) {
        return 92;
    }

    // The standard 64-bit aliases; the unsigned one wraps from all-ones to zero
    // across the word split.
    std::atomic_llong signed_wide(5LL);
    if (signed_wide.load() != 5LL) {
        return 93;
    }
    if (signed_wide.fetch_add(1LL) != 5LL) {
        return 94;
    }
    if (signed_wide.load() != 6LL) {
        return 95;
    }
    std::atomic_ullong unsigned_wide(0xFFFFFFFFFFFFFFFFULL);
    if (unsigned_wide.fetch_add(1ULL) != 0xFFFFFFFFFFFFFFFFULL) {
        return 96;
    }
    if (unsigned_wide.load() != 0ULL) {
        return 97;
    }
    std::atomic_int64_t int64_value(0x100000000LL);
    std::atomic_uint64_t uint64_value(7ULL);
    std::atomic_intmax_t intmax_value(0x200000000LL);
    std::atomic_uintmax_t uintmax_value(9ULL);
    if (int64_value.load() != 0x100000000LL) {
        return 98;
    }
    if (uint64_value.load() != 7ULL) {
        return 99;
    }
    if (intmax_value.load() != 0x200000000LL) {
        return 100;
    }
    if (uintmax_value.load() != 9ULL) {
        return 101;
    }

    // std::atomic<int*>: the parser keeps the pointer indirection in the
    // template argument, so no pointer typedef is needed. fetch_add steps by
    // sizeof(int), and a failed CAS writes the observed pointer through
    // expected.
    int cells[4];
    cells[0] = 10;
    cells[1] = 20;
    cells[2] = 30;
    cells[3] = 40;
    std::atomic<int*> cursor(&cells[0]);
    if (cursor.load() != &cells[0]) {
        return 102;
    }
    cursor.store(&cells[1]);
    if (cursor.load() != &cells[1]) {
        return 103;
    }
    if (cursor.exchange(&cells[2]) != &cells[1]) {
        return 104;
    }
    if (cursor.fetch_add(1) != &cells[2]) {
        return 105;
    }
    if (cursor.load() != &cells[3]) {
        return 106;
    }
    int* expected_cursor = 0;
    if (cursor.compare_exchange_strong(expected_cursor, &cells[0])) {
        return 107;
    }
    if (expected_cursor != &cells[3]) {
        return 108;
    }
    expected_cursor = &cells[3];
    if (!cursor.compare_exchange_strong(expected_cursor, &cells[0])) {
        return 109;
    }
    if (cursor.load() != &cells[0]) {
        return 110;
    }

    // Floating-point atomics: the 4-byte float instance uses the word path and
    // the 8-byte double instance the runtime lock; both convert to and from
    // their own type and do floating fetch_add/fetch_sub. Bitwise fetch
    // operations are not part of the specialization, as they are not meaningful
    // for a floating value.
    std::atomic<double> ratio(1.5);
    double ratio_value = ratio;
    if (ratio_value != 1.5) {
        return 120;
    }
    ratio.store(2.25, std::memory_order_release);
    if (ratio.load(std::memory_order_acquire) != 2.25) {
        return 121;
    }
    if (ratio.exchange(3.75) != 2.25) {
        return 122;
    }
    double expected_ratio = 1.0;
    if (ratio.compare_exchange_strong(expected_ratio, 4.5)) {
        return 123;
    }
    if (expected_ratio != 3.75) {
        return 124;
    }
    expected_ratio = 3.75;
    if (!ratio.compare_exchange_strong(expected_ratio, 4.5)) {
        return 125;
    }
    if (ratio.load() != 4.5) {
        return 126;
    }
    if (ratio.fetch_add(0.5) != 4.5) {
        return 127;
    }
    if (ratio.load() != 5.0) {
        return 128;
    }
    if (ratio.fetch_sub(0.25) != 5.0) {
        return 129;
    }
    if (ratio.load() != 4.75) {
        return 130;
    }
    if (ratio.is_lock_free()) {
        return 131;
    }
    std::atomic<float> tiny(0.5f);
    float tiny_value = tiny;
    if (tiny_value != 0.5f) {
        return 132;
    }
    tiny.store(1.25f);
    if (tiny.load() != 1.25f) {
        return 133;
    }
    if (tiny.exchange(2.5f) != 1.25f) {
        return 134;
    }
    float expected_tiny = 1.0f;
    if (tiny.compare_exchange_strong(expected_tiny, 3.5f)) {
        return 135;
    }
    if (expected_tiny != 2.5f) {
        return 136;
    }
    expected_tiny = 2.5f;
    if (!tiny.compare_exchange_strong(expected_tiny, 3.5f)) {
        return 137;
    }
    if (tiny.fetch_add(0.25f) != 3.5f) {
        return 138;
    }
    if (tiny.load() != 3.75f) {
        return 139;
    }
    if (!tiny.is_lock_free()) {
        return 140;
    }

    return 42;
}
