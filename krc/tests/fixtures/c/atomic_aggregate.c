// C11 aggregate atomics on KR32: `_Atomic struct` and `_Atomic union` objects
// are byte images. Load, store, exchange and compare-exchange copy or compare
// the whole object under the runtime hash lock, so an aggregate atomic is never
// lock-free whatever its width; direct assignment and lvalue conversion of an
// atomic aggregate use the same operations. An `_Atomic` aggregate member, a
// global aggregate atomic with a brace initializer, and the true size of a
// union whose largest member has no 8-byte multiple are covered. Returns 42
// when every check holds and a distinct nonzero code for the first failure.

#include <stdatomic.h>

struct Pair {
    int first;
    int second;
};

struct Big {
    int a;
    int b;
    int c;
};

union Bits {
    unsigned int word;
    unsigned char bytes[4];
};

// A char followed by an int: the union is four bytes with a four-byte
// alignment, and its members sit at offset zero, not at sequential offsets.
union Gap {
    char tag;
    int word;
};

// The largest member is 12 bytes with an 8-byte alignment, so the union's size
// is 16 -- the byte image must span the whole object, padding included.
union Wide {
    long long word;
    unsigned char bytes[12];
};

struct Holder {
    int tag;
    _Atomic struct Pair pair;
};

_Atomic struct Pair global_pair = {1, 2};
_Atomic union Bits global_bits = {.word = 0x11223344u};

int main(void) {
    if (sizeof(struct Pair) != 8 || sizeof(struct Big) != 12 ||
        sizeof(union Bits) != 4 || sizeof(union Gap) != 4 ||
        sizeof(union Wide) != 16) {
        return 1;
    }

    // Construction, atomic_init, load, store and the lock-free query.
    struct Pair pair = {3, 4};
    _Atomic struct Pair object;
    atomic_init(&object, pair);
    struct Pair loaded = atomic_load(&object);
    if (loaded.first != 3 || loaded.second != 4) {
        return 2;
    }
    struct Pair next = {5, 6};
    atomic_store(&object, next);
    loaded = atomic_load(&object);
    if (loaded.first != 5 || loaded.second != 6) {
        return 3;
    }
    if (atomic_is_lock_free(&object)) {
        return 4;
    }

    // Direct assignment to and lvalue conversion of an atomic aggregate use the
    // atomic byte operations, not a plain field copy.
    _Atomic struct Pair assigned = {7, 8};
    struct Pair direct = {9, 10};
    assigned = direct;
    struct Pair read_back = assigned;
    if (read_back.first != 9 || read_back.second != 10) {
        return 5;
    }

    // exchange swaps the whole image and returns the old value.
    struct Pair old = atomic_exchange(&object, next);
    if (old.first != 5 || old.second != 6) {
        return 6;
    }
    loaded = atomic_load(&object);
    if (loaded.first != 5 || loaded.second != 6) {
        return 7;
    }

    // compare_exchange compares the whole representation: a mismatched expected
    // value is replaced by the observed image, and a matching one installs the
    // desired image.
    struct Pair expected = {100, 100};
    struct Pair desired = {11, 12};
    if (atomic_compare_exchange_strong(&object, &expected, desired)) {
        return 8;
    }
    if (expected.first != 5 || expected.second != 6) {
        return 9;
    }
    if (!atomic_compare_exchange_strong(&object, &expected, desired)) {
        return 10;
    }
    loaded = atomic_load(&object);
    if (loaded.first != 11 || loaded.second != 12) {
        return 11;
    }
    // The weak form behaves strongly on KR32 and reports the source on failure.
    struct Pair wrong = {1, 1};
    struct Pair later = {13, 14};
    if (atomic_compare_exchange_weak(&object, &wrong, later)) {
        return 12;
    }
    if (wrong.first != 11 || wrong.second != 12) {
        return 13;
    }
    if (!atomic_compare_exchange_weak(&object, &wrong, later)) {
        return 14;
    }
    loaded = atomic_load(&object);
    if (loaded.first != 13 || loaded.second != 14) {
        return 15;
    }

    // More than eight bytes: every operation spans three words plus the byte
    // count, so a value that moved only one word would fail here.
    struct Big big = {21, 22, 23};
    _Atomic struct Big blob;
    atomic_store(&blob, big);
    struct Big big_loaded = atomic_load(&blob);
    if (big_loaded.a != 21 || big_loaded.b != 22 || big_loaded.c != 23) {
        return 16;
    }
    struct Big big_next = {31, 32, 33};
    struct Big big_old = atomic_exchange(&blob, big_next);
    if (big_old.a != 21 || big_old.b != 22 || big_old.c != 23) {
        return 17;
    }
    struct Big big_expected = {31, 32, 33};
    struct Big big_desired = {41, 42, 43};
    if (!atomic_compare_exchange_strong(&blob, &big_expected, big_desired)) {
        return 18;
    }
    big_loaded = atomic_load(&blob);
    if (big_loaded.a != 41 || big_loaded.b != 42 || big_loaded.c != 43) {
        return 19;
    }
    if (atomic_is_lock_free(&blob)) {
        return 20;
    }

    // A four-byte union atomic is lock-based too: the lock-free predicate
    // follows the aggregate representation, not the width.
    union Bits bits;
    bits.word = 0x12345678u;
    _Atomic union Bits flag;
    atomic_store(&flag, bits);
    union Bits bits_back = atomic_load(&flag);
    if (bits_back.word != 0x12345678u) {
        return 21;
    }
    if (atomic_is_lock_free(&flag)) {
        return 22;
    }
    union Bits expected_bits;
    expected_bits.word = 0xFFFFFF00u;
    union Bits desired_bits;
    desired_bits.word = 0xDEADBEEFu;
    if (atomic_compare_exchange_strong(&flag, &expected_bits, desired_bits)) {
        return 23;
    }
    if (expected_bits.word != 0x12345678u) {
        return 24;
    }
    if (!atomic_compare_exchange_strong(&flag, &expected_bits, desired_bits)) {
        return 25;
    }
    bits_back = atomic_load(&flag);
    if (bits_back.word != 0xDEADBEEFu) {
        return 26;
    }
    union Bits exchanged = atomic_exchange(&flag, bits);
    if (exchanged.word != 0xDEADBEEFu) {
        return 27;
    }

    // The union whose first member is smaller than the widest one: the whole
    // object is still the stored image, and the active member reads from the
    // start of the union.
    union Gap gap;
    gap.word = 0x41424344;
    _Atomic union Gap gapped;
    atomic_store(&gapped, gap);
    union Gap gap_back = atomic_load(&gapped);
    if (gap_back.word != 0x41424344) {
        return 28;
    }
    if (atomic_is_lock_free(&gapped)) {
        return 29;
    }

    // The wide union: sixteen bytes, a value in the first word and zero in the
    // tail after the eight-byte word, read from another active member.
    union Wide wide;
    wide.word = 0x1122334455667788LL;
    _Atomic union Wide broad;
    atomic_store(&broad, wide);
    union Wide wide_back = atomic_load(&broad);
    if (wide_back.word != 0x1122334455667788LL) {
        return 30;
    }
    if (wide_back.bytes[0] != 0x88 || wide_back.bytes[7] != 0x11 ||
        wide_back.bytes[8] != 0) {
        return 31;
    }
    if (atomic_is_lock_free(&broad)) {
        return 32;
    }

    // An `_Atomic` aggregate member inside a struct: its address is the member
    // address, and the atomic operations act on the aggregate image there.
    struct Holder holder;
    holder.tag = 7;
    struct Pair held = {51, 52};
    atomic_store(&holder.pair, held);
    struct Pair held_back = atomic_load(&holder.pair);
    if (holder.tag != 7 || held_back.first != 51 || held_back.second != 52) {
        return 33;
    }
    struct Pair held_next = {61, 62};
    struct Pair held_old = atomic_exchange(&holder.pair, held_next);
    if (held_old.first != 51 || held_old.second != 52) {
        return 34;
    }
    held_back = atomic_load(&holder.pair);
    if (holder.tag != 7 || held_back.first != 61 || held_back.second != 62) {
        return 35;
    }

    // A file-scope atomic aggregate with a brace initializer.
    struct Pair global_loaded = atomic_load(&global_pair);
    if (global_loaded.first != 1 || global_loaded.second != 2) {
        return 36;
    }
    struct Pair global_next = {71, 72};
    atomic_store(&global_pair, global_next);
    global_loaded = atomic_load(&global_pair);
    if (global_loaded.first != 71 || global_loaded.second != 72) {
        return 37;
    }
    union Bits global_back = atomic_load(&global_bits);
    if (global_back.word != 0x11223344u) {
        return 38;
    }

    // The pointer forms of the builtins -- load/exchange with an output
    // pointer, store/compare-exchange with source pointers -- carry the same
    // byte image and the same expected writeback.
    struct Pair out_old;
    struct Pair out_next = {81, 82};
    __atomic_exchange(&global_pair, &out_next, &out_old, 0);
    if (out_old.first != 71 || out_old.second != 72) {
        return 43;
    }
    struct Pair out_expected = {81, 82};
    struct Pair out_desired = {83, 84};
    if (!__atomic_compare_exchange(&global_pair, &out_expected, &out_desired, 0,
                                   0, 0)) {
        return 44;
    }
    struct Pair out_loaded;
    __atomic_load(&global_pair, &out_loaded, 0);
    if (out_loaded.first != 83 || out_loaded.second != 84) {
        return 45;
    }
    struct Pair out_wrong = {1, 1};
    if (__atomic_compare_exchange(&global_pair, &out_wrong, &out_desired, 0, 0,
                                  0)) {
        return 46;
    }
    if (out_wrong.first != 83 || out_wrong.second != 84) {
        return 47;
    }
    struct Pair out_weak = {77, 78};
    struct Pair out_target = {85, 86};
    if (__atomic_compare_exchange(&global_pair, &out_weak, &out_target, 1, 0,
                                  0)) {
        return 48;
    }
    if (out_weak.first != 83 || out_weak.second != 84) {
        return 49;
    }
    if (!__atomic_compare_exchange(&global_pair, &out_weak, &out_target, 1, 0,
                                   0)) {
        return 50;
    }
    __atomic_load(&global_pair, &out_loaded, 0);
    if (out_loaded.first != 85 || out_loaded.second != 86) {
        return 51;
    }

    return 42;
}
