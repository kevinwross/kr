// <atomic> on KR32: std::atomic<T> load, store, exchange, compare_exchange and
// the fetch family for the 1/2/4-byte integer, 64-bit integer, pointer and
// floating instances; atomic_flag and its member/free helpers; the non-member
// operations (with _explicit forms) and lock-free queries; the aliases
// (including 64-bit, least and fast); assignment and conversion; the fences;
// atomic_init; pointer atomics through a pointer typedef and directly as
// std::atomic<int*>; spinlock/refcount patterns; and the ATOMIC_*_LOCK_FREE
// macros. 8-byte atomics use the runtime lock and are not lock-free. Returns 42
// when every check holds and a distinct nonzero code for the first failure.

#include <atomic>

// The lock-free macros describe the KR32 paths: 2 = always lock-free (the LL/SC
// word path: 1/2/4-byte integers, pointers and float), 0 = never (the
// runtime-lock 8-byte long long, double and long double, and the unsupported
// char8_t, char16_t and char32_t types). std::atomic<long double> and the
// aggregate instances are exercised by cxx_atomic_long_double.cpp and
// cxx_atomic_aggregate.cpp.
#if !defined(ATOMIC_BOOL_LOCK_FREE) || ATOMIC_BOOL_LOCK_FREE != 2
#error "ATOMIC_BOOL_LOCK_FREE must be 2"
#endif
#if !defined(ATOMIC_CHAR_LOCK_FREE) || ATOMIC_CHAR_LOCK_FREE != 2
#error "ATOMIC_CHAR_LOCK_FREE must be 2"
#endif
#if !defined(ATOMIC_WCHAR_T_LOCK_FREE) || ATOMIC_WCHAR_T_LOCK_FREE != 2
#error "ATOMIC_WCHAR_T_LOCK_FREE must be 2"
#endif
#if !defined(ATOMIC_SHORT_LOCK_FREE) || ATOMIC_SHORT_LOCK_FREE != 2
#error "ATOMIC_SHORT_LOCK_FREE must be 2"
#endif
#if !defined(ATOMIC_INT_LOCK_FREE) || ATOMIC_INT_LOCK_FREE != 2
#error "ATOMIC_INT_LOCK_FREE must be 2"
#endif
#if !defined(ATOMIC_LONG_LOCK_FREE) || ATOMIC_LONG_LOCK_FREE != 2
#error "ATOMIC_LONG_LOCK_FREE must be 2"
#endif
#if !defined(ATOMIC_LLONG_LOCK_FREE) || ATOMIC_LLONG_LOCK_FREE != 0
#error "ATOMIC_LLONG_LOCK_FREE must be 0"
#endif
#if !defined(ATOMIC_POINTER_LOCK_FREE) || ATOMIC_POINTER_LOCK_FREE != 2
#error "ATOMIC_POINTER_LOCK_FREE must be 2"
#endif
#if !defined(ATOMIC_FLOAT_LOCK_FREE) || ATOMIC_FLOAT_LOCK_FREE != 2
#error "ATOMIC_FLOAT_LOCK_FREE must be 2"
#endif
#if !defined(ATOMIC_DOUBLE_LOCK_FREE) || ATOMIC_DOUBLE_LOCK_FREE != 0
#error "ATOMIC_DOUBLE_LOCK_FREE must be 0"
#endif
#if !defined(ATOMIC_LONG_DOUBLE_LOCK_FREE) || ATOMIC_LONG_DOUBLE_LOCK_FREE != 0
#error "ATOMIC_LONG_DOUBLE_LOCK_FREE must be 0"
#endif
#if !defined(ATOMIC_CHAR8_T_LOCK_FREE) || ATOMIC_CHAR8_T_LOCK_FREE != 0
#error "ATOMIC_CHAR8_T_LOCK_FREE must be 0"
#endif
#if !defined(ATOMIC_CHAR16_T_LOCK_FREE) || ATOMIC_CHAR16_T_LOCK_FREE != 0
#error "ATOMIC_CHAR16_T_LOCK_FREE must be 0"
#endif
#if !defined(ATOMIC_CHAR32_T_LOCK_FREE) || ATOMIC_CHAR32_T_LOCK_FREE != 0
#error "ATOMIC_CHAR32_T_LOCK_FREE must be 0"
#endif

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
    // expected pointer. The pointer partial specialization also converts to
    // and assigns from T* like the standard's atomic<T*>.
    int target = 77;
    std::atomic<intptr> slot;
    if (slot.load() != 0) {
        return 55;
    }
    slot.store(&target);
    if (slot.load() != &target) {
        return 56;
    }
    slot = &target;
    if (slot.load() != &target) {
        return 266;
    }
    int* converted_pointer = slot;
    if (converted_pointer != &target) {
        return 267;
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

    // The non-member operations on atomic<int>, both the plain and the _explicit
    // forms: each delegates to the member and returns what the member returns.
    // The compare-exchanges report the observed value through expected on
    // failure, and the fetch forms return the value they replaced.
    std::atomic<int> free_int(10);
    if (std::atomic_load(&free_int) != 10) {
        return 160;
    }
    if (std::atomic_load_explicit(&free_int, std::memory_order_acquire) != 10) {
        return 161;
    }
    std::atomic_store(&free_int, 11);
    if (std::atomic_load(&free_int) != 11) {
        return 162;
    }
    std::atomic_store_explicit(&free_int, 12, std::memory_order_release);
    if (std::atomic_load(&free_int) != 12) {
        return 163;
    }
    if (std::atomic_exchange(&free_int, 13) != 12) {
        return 164;
    }
    if (std::atomic_exchange_explicit(&free_int, 14, std::memory_order_acq_rel) != 13) {
        return 165;
    }
    int free_expected = 14;
    if (!std::atomic_compare_exchange_strong(&free_int, &free_expected, 15)) {
        return 166;
    }
    free_expected = 100;
    if (std::atomic_compare_exchange_strong(&free_int, &free_expected, 200)) {
        return 167;
    }
    if (free_expected != 15) {
        return 168;
    }
    if (std::atomic_load(&free_int) != 15) {
        return 169;
    }
    free_expected = 100;
    if (std::atomic_compare_exchange_strong_explicit(
            &free_int, &free_expected, 16, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        return 170;
    }
    if (free_expected != 15) {
        return 171;
    }
    free_expected = 15;
    if (!std::atomic_compare_exchange_strong_explicit(
            &free_int, &free_expected, 16, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        return 172;
    }
    if (std::atomic_load(&free_int) != 16) {
        return 173;
    }
    free_expected = 16;
    if (!std::atomic_compare_exchange_weak(&free_int, &free_expected, 17)) {
        return 174;
    }
    free_expected = 100;
    if (std::atomic_compare_exchange_weak(&free_int, &free_expected, 200)) {
        return 175;
    }
    if (free_expected != 17) {
        return 176;
    }
    free_expected = 100;
    if (std::atomic_compare_exchange_weak_explicit(
            &free_int, &free_expected, 18, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        return 177;
    }
    if (free_expected != 17) {
        return 178;
    }
    free_expected = 17;
    if (!std::atomic_compare_exchange_weak_explicit(
            &free_int, &free_expected, 18, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        return 179;
    }
    if (std::atomic_fetch_add(&free_int, 2) != 18) {
        return 180;
    }
    if (std::atomic_load(&free_int) != 20) {
        return 181;
    }
    if (std::atomic_fetch_sub(&free_int, 4) != 20) {
        return 182;
    }
    if (std::atomic_load(&free_int) != 16) {
        return 183;
    }
    if (std::atomic_fetch_or(&free_int, 3) != 16) {
        return 184;
    }
    if (std::atomic_load(&free_int) != 19) {
        return 185;
    }
    if (std::atomic_fetch_and(&free_int, 17) != 19) {
        return 186;
    }
    if (std::atomic_load(&free_int) != 17) {
        return 187;
    }
    if (std::atomic_fetch_xor(&free_int, 5) != 17) {
        return 188;
    }
    if (std::atomic_load(&free_int) != 20) {
        return 189;
    }
    if (std::atomic_fetch_add_explicit(&free_int, 1, std::memory_order_relaxed) != 20) {
        return 190;
    }
    if (std::atomic_fetch_sub_explicit(&free_int, 1, std::memory_order_relaxed) != 21) {
        return 191;
    }
    if (std::atomic_fetch_or_explicit(&free_int, 1, std::memory_order_relaxed) != 20) {
        return 192;
    }
    if (std::atomic_fetch_and_explicit(&free_int, 21, std::memory_order_relaxed) != 21) {
        return 193;
    }
    if (std::atomic_fetch_xor_explicit(&free_int, 7, std::memory_order_relaxed) != 21) {
        return 194;
    }
    if (std::atomic_load(&free_int) != 18) {
        return 195;
    }
    if (!std::atomic_is_lock_free(&free_int)) {
        return 196;
    }

    // The free forms on a 64-bit instance: the runtime-lock path, a 64-bit
    // fetch_add delta and expected writeback on a failed compare-exchange.
    std::atomic<long long> free_wide(1LL);
    std::atomic_store(&free_wide, 0x100000001LL);
    if (std::atomic_load(&free_wide) != 0x100000001LL) {
        return 197;
    }
    long long free_wide_expected = 0x100000001LL;
    if (!std::atomic_compare_exchange_strong(&free_wide, &free_wide_expected,
                                             0x200000002LL)) {
        return 198;
    }
    free_wide_expected = 5LL;
    if (std::atomic_compare_exchange_strong(&free_wide, &free_wide_expected, 6LL)) {
        return 199;
    }
    if (free_wide_expected != 0x200000002LL) {
        return 200;
    }
    if (std::atomic_exchange(&free_wide, 0xFFFFFFFFLL) != 0x200000002LL) {
        return 201;
    }
    if (std::atomic_fetch_add(&free_wide, 0x100000000LL) != 0xFFFFFFFFLL) {
        return 202;
    }
    if (std::atomic_load(&free_wide) != 0x1FFFFFFFFLL) {
        return 203;
    }
    if (std::atomic_fetch_sub(&free_wide, 0x100000000LL) != 0x1FFFFFFFFLL) {
        return 204;
    }
    if (std::atomic_load(&free_wide) != 0xFFFFFFFFLL) {
        return 205;
    }
    free_wide_expected = 0xFFFFFFFFLL;
    if (!std::atomic_compare_exchange_weak(&free_wide, &free_wide_expected, 7LL)) {
        return 206;
    }
    if (free_wide_expected != 0xFFFFFFFFLL) {
        return 207;
    }
    if (std::atomic_load(&free_wide) != 7LL) {
        return 208;
    }
    if (std::atomic_is_lock_free(&free_wide)) {
        return 209;
    }

    // The free forms on a direct pointer atomic: fetch_add/fetch_sub step by
    // sizeof(int), the failed compare-exchange writes the observed pointer, and
    // the 4-byte pointer instance is lock-free.
    int free_cells[3];
    free_cells[0] = 1;
    free_cells[1] = 2;
    free_cells[2] = 3;
    std::atomic<int*> free_pointer(&free_cells[0]);
    if (std::atomic_load(&free_pointer) != &free_cells[0]) {
        return 210;
    }
    std::atomic_store(&free_pointer, &free_cells[1]);
    if (std::atomic_load_explicit(&free_pointer, std::memory_order_acquire) !=
        &free_cells[1]) {
        return 211;
    }
    if (std::atomic_exchange(&free_pointer, &free_cells[0]) != &free_cells[1]) {
        return 212;
    }
    int* free_expected_pointer = 0;
    if (std::atomic_compare_exchange_strong(&free_pointer, &free_expected_pointer,
                                            &free_cells[1])) {
        return 213;
    }
    if (free_expected_pointer != &free_cells[0]) {
        return 214;
    }
    free_expected_pointer = &free_cells[0];
    if (!std::atomic_compare_exchange_strong(&free_pointer, &free_expected_pointer,
                                             &free_cells[1])) {
        return 215;
    }
    if (std::atomic_fetch_add(&free_pointer, 1) != &free_cells[1]) {
        return 216;
    }
    if (std::atomic_load(&free_pointer) != &free_cells[2]) {
        return 217;
    }
    if (std::atomic_fetch_sub(&free_pointer, 1) != &free_cells[2]) {
        return 218;
    }
    if (std::atomic_load(&free_pointer) != &free_cells[1]) {
        return 219;
    }
    if (!std::atomic_is_lock_free(&free_pointer)) {
        return 220;
    }
    if (std::atomic_fetch_add_explicit(&free_pointer, 1, std::memory_order_relaxed) !=
        &free_cells[1]) {
        return 221;
    }
    if (std::atomic_fetch_sub_explicit(&free_pointer, 2, std::memory_order_relaxed) !=
        &free_cells[2]) {
        return 222;
    }
    if (std::atomic_load(&free_pointer) != &free_cells[0]) {
        return 223;
    }

    // The free forms on the floating specializations: a floating fetch_add and
    // fetch_sub, not an integer delta; float is lock-free and double is not.
    std::atomic<float> free_float(0.5f);
    std::atomic_store(&free_float, 1.5f);
    if (std::atomic_load(&free_float) != 1.5f) {
        return 224;
    }
    float free_expected_float = 1.5f;
    if (!std::atomic_compare_exchange_strong(&free_float, &free_expected_float,
                                             2.5f)) {
        return 225;
    }
    if (std::atomic_fetch_add(&free_float, 0.5f) != 2.5f) {
        return 226;
    }
    if (std::atomic_load(&free_float) != 3.0f) {
        return 227;
    }
    if (std::atomic_fetch_sub(&free_float, 0.25f) != 3.0f) {
        return 228;
    }
    if (std::atomic_load(&free_float) != 2.75f) {
        return 229;
    }
    float free_expected_small = 2.75f;
    if (!std::atomic_compare_exchange_weak(&free_float, &free_expected_small,
                                           4.0f)) {
        return 230;
    }
    if (!std::atomic_is_lock_free(&free_float)) {
        return 231;
    }
    std::atomic<double> free_double(0.5);
    std::atomic_store_explicit(&free_double, 1.5, std::memory_order_release);
    if (std::atomic_load(&free_double) != 1.5) {
        return 232;
    }
    double free_expected_double = 1.5;
    if (!std::atomic_compare_exchange_strong_explicit(
            &free_double, &free_expected_double, 2.5, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        return 233;
    }
    if (std::atomic_fetch_add(&free_double, 0.5) != 2.5) {
        return 234;
    }
    if (std::atomic_load(&free_double) != 3.0) {
        return 235;
    }
    if (std::atomic_fetch_sub(&free_double, 0.25) != 3.0) {
        return 236;
    }
    if (std::atomic_load(&free_double) != 2.75) {
        return 237;
    }
    if (std::atomic_exchange(&free_double, 1.5) != 2.75) {
        return 238;
    }
    if (std::atomic_is_lock_free(&free_double)) {
        return 239;
    }

    // The free forms on atomic<bool>.
    std::atomic<bool> free_bool;
    std::atomic_store(&free_bool, true);
    if (!std::atomic_load(&free_bool)) {
        return 240;
    }
    bool free_expected_bool = true;
    if (!std::atomic_compare_exchange_strong(&free_bool, &free_expected_bool, false)) {
        return 241;
    }
    if (std::atomic_load(&free_bool)) {
        return 242;
    }
    if (!std::atomic_is_lock_free(&free_bool)) {
        return 243;
    }

    // The free flag helpers, non-explicit and _explicit: test is a plain
    // load, test_and_set sets the flag and returns the old state, clear resets.
    std::atomic_flag free_flag = ATOMIC_FLAG_INIT;
    if (atomic_flag_test(&free_flag)) {
        return 244;
    }
    if (atomic_flag_test_explicit(&free_flag, std::memory_order_acquire)) {
        return 245;
    }
    if (atomic_flag_test_and_set(&free_flag)) {
        return 246;
    }
    if (!atomic_flag_test(&free_flag)) {
        return 247;
    }
    if (!atomic_flag_test_and_set_explicit(&free_flag, std::memory_order_acq_rel)) {
        return 248;
    }
    if (!atomic_flag_test_explicit(&free_flag, std::memory_order_relaxed)) {
        return 249;
    }
    atomic_flag_clear(&free_flag);
    if (atomic_flag_test(&free_flag)) {
        return 250;
    }
    atomic_flag_test_and_set(&free_flag);
    atomic_flag_clear_explicit(&free_flag, std::memory_order_release);
    if (atomic_flag_test_explicit(&free_flag, std::memory_order_acquire)) {
        return 251;
    }

    // The least-width and fast aliases: 64-bit ones name long long/unsigned long
    // long; the fast 8/16/32 ones name int and the least ones the narrow type.
    std::atomic_int_least64_t least_wide(0xFFFFFFFFLL);
    if (least_wide.fetch_add(1LL) != 0xFFFFFFFFLL) {
        return 252;
    }
    if (least_wide.load() != 0x100000000LL) {
        return 253;
    }
    std::atomic_uint_least64_t uleast_wide(0xFFFFFFFF00000000ULL);
    if (uleast_wide.load() != 0xFFFFFFFF00000000ULL) {
        return 254;
    }
    std::atomic_int_fast64_t fast_wide(1LL);
    if (std::atomic_fetch_add(&fast_wide, 0x100000000LL) != 1LL) {
        return 255;
    }
    if (fast_wide.load() != 0x100000001LL) {
        return 256;
    }
    std::atomic_uint_fast64_t ufast_wide(5ULL);
    if (std::atomic_load(&ufast_wide) != 5ULL) {
        return 257;
    }
    std::atomic_int_least8_t least_byte((signed char)1);
    if (least_byte.load() != 1) {
        return 258;
    }
    std::atomic_int_fast16_t fast_half(2);
    if (fast_half.load() != 2) {
        return 259;
    }
    std::atomic_uint_least32_t uleast32(3U);
    if (uleast32.load() != 3U) {
        return 260;
    }

    // The value-taking free forms convert a different but convertible value in
    // the member call: an int for atomic<short> or atomic<bool>, a null constant
    // for a pointer atomic. A repeated-T deduction would have fallen back to the
    // all-int instance and stored the wrong width.
    std::atomic<short> converted_short;
    std::atomic_init(&converted_short, 5);
    if (converted_short.load() != 5) {
        return 261;
    }
    std::atomic_store(&converted_short, 7);
    short converted_expected = 7;
    if (!std::atomic_compare_exchange_strong(&converted_short, &converted_expected,
                                             9)) {
        return 262;
    }
    if (converted_short.load() != 9) {
        return 263;
    }
    std::atomic<int*> null_pointer;
    std::atomic_init(&null_pointer, 0);
    if (null_pointer.load() != 0) {
        return 264;
    }
    std::atomic_store(&null_pointer, &free_cells[0]);
    if (std::atomic_load(&null_pointer) != &free_cells[0]) {
        return 265;
    }

    return 42;
}
