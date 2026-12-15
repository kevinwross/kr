// C++17 aggregate atomics on KR32: std::atomic<T> for a trivially copyable
// struct or union is an atomic byte image. Load, store, exchange and
// compare-exchange copy or compare the whole representation under the runtime
// hash lock, so an aggregate atomic is never lock-free; the conversion to T and
// assignment from T use the same operations. The 8-byte Pair, the 12-byte Big,
// a four-byte union whose members start at offset zero, a sixteen-byte union
// with an eight-byte-aligned word, an aggregate atomic member and the
// non-member atomic_* functions are covered. Returns 42 when every check holds
// and a distinct nonzero code for the first failure.

#include <atomic>

struct Pair {
    int first;
    int second;
};

struct Big {
    int a;
    int b;
    int c;
};

union Gap {
    char tag;
    int word;
};

union Wide {
    long long word;
    unsigned char bytes[12];
};

struct Other {
    int value;
};

// Three padding bytes between `c` and `i`; compare-exchange ignores them.
struct Padded {
    char c;
    int i;
};

// Converting special members do not make a record non-trivially copyable: the
// implicit copy constructor and copy assignment remain trivial. std::atomic
// therefore accepts a record that declares a constructor from another type and
// an assignment operator from a scalar.
struct Convertible {
    int value;
    Convertible() : value(0) {}
    Convertible(const Other& other) : value(other.value) {}
    Convertible& operator=(int next) {
        value = next;
        return *this;
    }
};

struct Holder {
    int tag;
    std::atomic<Pair> pair;
};

std::atomic<Pair> global_pair;

int main() {
    if (sizeof(Pair) != 8 || sizeof(Big) != 12 || sizeof(Gap) != 4 ||
        sizeof(Wide) != 16) {
        return 1;
    }

    // A default-constructed aggregate atomic is zero.
    std::atomic<Pair> empty;
    Pair zero = empty;
    if (zero.first != 0 || zero.second != 0) {
        return 2;
    }
    if (empty.is_lock_free()) {
        return 3;
    }

    // Value construction, load, store, conversion and assignment from T.
    Pair pair;
    pair.first = 3;
    pair.second = 4;
    std::atomic<Pair> slot(pair);
    Pair loaded = slot.load();
    if (loaded.first != 3 || loaded.second != 4) {
        return 4;
    }
    // Member access on the record returned by the member call reads the
    // returned value's temporary (G-227), not its first word as an address.
    if (slot.load().first != 3 || slot.load().second != 4) {
        return 39;
    }
    if (slot.is_lock_free()) {
        return 5;
    }
    Pair next;
    next.first = 5;
    next.second = 6;
    slot.store(next, std::memory_order_release);
    loaded = slot.load(std::memory_order_acquire);
    if (loaded.first != 5 || loaded.second != 6) {
        return 6;
    }
    if (slot.load().second != 6) {
        return 40;
    }
    Pair converted = slot;
    if (converted.first != 5 || converted.second != 6) {
        return 7;
    }
    Pair assigned;
    assigned.first = 7;
    assigned.second = 8;
    slot = assigned;
    loaded = slot.load();
    if (loaded.first != 7 || loaded.second != 8) {
        return 8;
    }

    // exchange swaps the whole image and returns the old value.
    Pair replacement;
    replacement.first = 9;
    replacement.second = 10;
    Pair old = slot.exchange(replacement, std::memory_order_acq_rel);
    if (old.first != 7 || old.second != 8) {
        return 9;
    }
    loaded = slot.load();
    if (loaded.first != 9 || loaded.second != 10) {
        return 10;
    }

    // compare_exchange compares the whole representation: on failure it writes
    // the observed image through expected, and on success it stores desired.
    Pair expected;
    expected.first = 100;
    expected.second = 100;
    Pair desired;
    desired.first = 11;
    desired.second = 12;
    if (slot.compare_exchange_strong(expected, desired)) {
        return 11;
    }
    if (expected.first != 9 || expected.second != 10) {
        return 12;
    }
    if (!slot.compare_exchange_strong(expected, desired)) {
        return 13;
    }
    loaded = slot.load();
    if (loaded.first != 11 || loaded.second != 12) {
        return 14;
    }
    Pair wrong;
    wrong.first = 1;
    wrong.second = 1;
    Pair later;
    later.first = 13;
    later.second = 14;
    if (slot.compare_exchange_weak(wrong, later)) {
        return 15;
    }
    if (wrong.first != 11 || wrong.second != 12) {
        return 16;
    }
    if (!slot.compare_exchange_weak(wrong, later)) {
        return 17;
    }
    loaded = slot.load();
    if (loaded.first != 13 || loaded.second != 14) {
        return 18;
    }

    // The non-member operations delegate to the members and work for an
    // aggregate image exactly as for a scalar.
    std::atomic_init(&empty, pair);
    Pair initialized = std::atomic_load(&empty);
    if (initialized.first != 3 || initialized.second != 4) {
        return 19;
    }
    std::atomic_store(&slot, pair);
    Pair stored = std::atomic_load_explicit(&slot, std::memory_order_acquire);
    if (stored.first != 3 || stored.second != 4) {
        return 20;
    }
    Pair free_old = std::atomic_exchange(&slot, next);
    if (free_old.first != 3 || free_old.second != 4) {
        return 21;
    }
    Pair free_expected;
    free_expected.first = 5;
    free_expected.second = 6;
    Pair free_desired;
    free_desired.first = 15;
    free_desired.second = 16;
    if (!std::atomic_compare_exchange_strong(&slot, &free_expected, free_desired)) {
        return 22;
    }
    free_expected.first = 100;
    free_expected.second = 100;
    if (std::atomic_compare_exchange_weak(&slot, &free_expected, pair)) {
        return 23;
    }
    if (free_expected.first != 15 || free_expected.second != 16) {
        return 24;
    }
    if (std::atomic_is_lock_free(&slot)) {
        return 25;
    }

    // More than eight bytes: every operation spans three words, so a value that
    // moved only one word would fail.
    Big big;
    big.a = 21;
    big.b = 22;
    big.c = 23;
    std::atomic<Big> blob(big);
    Big big_loaded = blob.load();
    if (big_loaded.a != 21 || big_loaded.b != 22 || big_loaded.c != 23) {
        return 26;
    }
    Big big_next;
    big_next.a = 31;
    big_next.b = 32;
    big_next.c = 33;
    Big big_old = blob.exchange(big_next);
    if (big_old.a != 21 || big_old.b != 22 || big_old.c != 23) {
        return 27;
    }
    Big big_expected;
    big_expected.a = 31;
    big_expected.b = 32;
    big_expected.c = 33;
    Big big_desired;
    big_desired.a = 41;
    big_desired.b = 42;
    big_desired.c = 43;
    if (!blob.compare_exchange_strong(big_expected, big_desired)) {
        return 28;
    }
    big_loaded = blob.load();
    if (big_loaded.a != 41 || big_loaded.b != 42 || big_loaded.c != 43) {
        return 29;
    }
    // Member access on the returned 12-byte image: a memory-class aggregate is
    // materialised before its member is addressed (G-227).
    if (blob.load().a != 41 || blob.load().c != 43) {
        return 41;
    }
    Big big_converted = blob;
    if (big_converted.c != 43 || blob.is_lock_free()) {
        return 30;
    }

    // A union atomic whose narrow member shares offset zero with the widest
    // member, and a sixteen-byte union with an eight-byte-aligned word.
    Gap gap;
    gap.word = 0x41424344;
    std::atomic<Gap> gap_slot(gap);
    Gap gap_loaded = gap_slot.load();
    if (gap_loaded.word != 0x41424344 || gap_slot.is_lock_free()) {
        return 31;
    }
    Wide wide;
    wide.word = 0x1122334455667788LL;
    std::atomic<Wide> wide_slot(wide);
    Wide wide_loaded = wide_slot.load();
    if (wide_loaded.word != 0x1122334455667788LL ||
        wide_loaded.bytes[0] != 0x88 || wide_loaded.bytes[7] != 0x11 ||
        wide_loaded.bytes[8] != 0) {
        return 32;
    }
    Wide wide_next;
    wide_next.word = 0x0102030405060708LL;
    Wide wide_old = wide_slot.exchange(wide_next);
    if (wide_old.word != 0x1122334455667788LL || wide_slot.is_lock_free()) {
        return 33;
    }

    // An aggregate atomic member of an ordinary struct: its address is the
    // member address, so the byte operations act on that subobject.
    Holder holder;
    holder.tag = 7;
    Pair held;
    held.first = 51;
    held.second = 52;
    holder.pair.store(held);
    Pair held_back = holder.pair.load();
    if (holder.tag != 7 || held_back.first != 51 || held_back.second != 52) {
        return 34;
    }
    Pair held_next;
    held_next.first = 61;
    held_next.second = 62;
    Pair held_old = holder.pair.exchange(held_next);
    if (held_old.first != 51 || held_old.second != 52) {
        return 35;
    }
    held_back = holder.pair;
    if (holder.tag != 7 || held_back.first != 61 || held_back.second != 62) {
        return 36;
    }

    // A file-scope default-constructed aggregate atomic starts zero and takes
    // the non-member operations.
    Pair global_loaded = std::atomic_load(&global_pair);
    if (global_loaded.first != 0 || global_loaded.second != 0) {
        return 37;
    }
    std::atomic_store(&global_pair, pair);
    global_loaded = global_pair;
    if (global_loaded.first != 3 || global_loaded.second != 4) {
        return 38;
    }

    // Converting special members do not affect trivial copyability, so a
    // record that declares them is still a valid atomic value type.
    Other other;
    other.value = 55;
    Convertible convertible(other);
    std::atomic<Convertible> converted_slot(convertible);
    Convertible converted_loaded = converted_slot.load();
    if (converted_loaded.value != 55) {
        return 43;
    }
    Convertible converted_next;
    converted_next.value = 66;
    converted_slot.store(converted_next);
    Convertible converted_again = converted_slot;
    if (converted_again.value != 66) {
        return 44;
    }
    converted_slot = convertible;
    if (converted_slot.load().value != 55) {
        return 45;
    }
    if (converted_slot.is_lock_free()) {
        return 46;
    }

    // Compare-exchange compares value bits: a padded struct's padding bytes do
    // not prevent an otherwise equal value from matching.
    if (sizeof(Padded) != 8) {
        return 47;
    }
    Padded padded = {1, 2};
    std::atomic<Padded> padded_slot(padded);
    const unsigned char *padded_raw =
        (const unsigned char *)&padded_slot;
    Padded padded_expected;
    padded_expected.c = 1;
    padded_expected.i = 2;
    unsigned char *padded_expected_raw =
        (unsigned char *)&padded_expected;
    padded_expected_raw[1] = (unsigned char)(padded_raw[1] ^ 0xFF);
    padded_expected_raw[2] = (unsigned char)(padded_raw[2] ^ 0xFF);
    padded_expected_raw[3] = (unsigned char)(padded_raw[3] ^ 0xFF);
    Padded padded_desired;
    padded_desired.c = 3;
    padded_desired.i = 4;
    if (!padded_slot.compare_exchange_strong(padded_expected, padded_desired)) {
        return 48;
    }
    Padded padded_loaded = padded_slot.load();
    if (padded_loaded.c != 3 || padded_loaded.i != 4) {
        return 49;
    }

    return 42;
}
