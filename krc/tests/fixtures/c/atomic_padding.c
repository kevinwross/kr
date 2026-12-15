// Aggregate atomic compare-exchange compares value bits, not padding bits.
// A struct with whole padding bytes, a struct with a nested padded struct, a
// bit-field struct whose unused bits in the storage unit are padding, and a
// union with trailing alignment padding each pass a compare-exchange whose
// expected object agrees on every value bit while every padding bit differs.
// A differing value bit still fails the compare-exchange and writes the
// observed image through expected. Returns 42 when every check holds and a
// distinct nonzero code for the first failure.

#include <stdatomic.h>

struct Padded {
    char c;
    int i;
};

struct Inner {
    char c;
    int i;
};

struct Outer {
    char tag;
    struct Inner inner;
};

struct Flags {
    unsigned a : 3;
    unsigned b : 2;
};

union Wide {
    long long word;
    unsigned char bytes[12];
};

int main(void) {
    if (sizeof(struct Padded) != 8 || sizeof(struct Outer) != 12 ||
        sizeof(union Wide) != 16) {
        return 1;
    }

    // A struct with three padding bytes between `c` and `i`.
    struct Padded padded = {1, 2};
    _Atomic struct Padded padded_object;
    atomic_store(&padded_object, padded);
    const unsigned char *padded_bytes =
        (const unsigned char *)&padded_object;
    struct Padded padded_expected;
    padded_expected.c = 1;
    padded_expected.i = 2;
    unsigned char *padded_expected_bytes =
        (unsigned char *)&padded_expected;
    padded_expected_bytes[1] = (unsigned char)(padded_bytes[1] ^ 0xFF);
    padded_expected_bytes[2] = (unsigned char)(padded_bytes[2] ^ 0xFF);
    padded_expected_bytes[3] = (unsigned char)(padded_bytes[3] ^ 0xFF);
    struct Padded padded_desired;
    padded_desired.c = 3;
    padded_desired.i = 4;
    if (!atomic_compare_exchange_strong(&padded_object, &padded_expected,
                                        padded_desired)) {
        return 2;
    }
    struct Padded padded_loaded = atomic_load(&padded_object);
    if (padded_loaded.c != 3 || padded_loaded.i != 4) {
        return 3;
    }

    // A differing value bit still fails, and the observed image is written
    // through expected.
    struct Padded wrong;
    wrong.c = 1;
    wrong.i = 99;
    struct Padded unreachable;
    unreachable.c = 5;
    unreachable.i = 6;
    if (atomic_compare_exchange_strong(&padded_object, &wrong, unreachable)) {
        return 4;
    }
    if (wrong.c != 3 || wrong.i != 4) {
        return 5;
    }
    padded_loaded = atomic_load(&padded_object);
    if (padded_loaded.c != 3 || padded_loaded.i != 4) {
        return 6;
    }

    // Nested struct: Outer has padding after `tag` (bytes 1..3) and after
    // inner.c (bytes 5..7); Inner's own padding is padding of Outer too.
    struct Outer outer;
    outer.tag = 7;
    outer.inner.c = 8;
    outer.inner.i = 9;
    _Atomic struct Outer outer_object;
    atomic_store(&outer_object, outer);
    const unsigned char *outer_bytes = (const unsigned char *)&outer_object;
    struct Outer outer_expected;
    outer_expected.tag = 7;
    outer_expected.inner.c = 8;
    outer_expected.inner.i = 9;
    unsigned char *outer_expected_bytes =
        (unsigned char *)&outer_expected;
    outer_expected_bytes[1] = (unsigned char)(outer_bytes[1] ^ 0xFF);
    outer_expected_bytes[2] = (unsigned char)(outer_bytes[2] ^ 0xFF);
    outer_expected_bytes[3] = (unsigned char)(outer_bytes[3] ^ 0xFF);
    outer_expected_bytes[5] = (unsigned char)(outer_bytes[5] ^ 0xFF);
    outer_expected_bytes[6] = (unsigned char)(outer_bytes[6] ^ 0xFF);
    outer_expected_bytes[7] = (unsigned char)(outer_bytes[7] ^ 0xFF);
    struct Outer outer_desired;
    outer_desired.tag = 10;
    outer_desired.inner.c = 11;
    outer_desired.inner.i = 12;
    if (!atomic_compare_exchange_strong(&outer_object, &outer_expected,
                                        outer_desired)) {
        return 7;
    }
    struct Outer outer_loaded = atomic_load(&outer_object);
    if (outer_loaded.tag != 10 || outer_loaded.inner.c != 11 ||
        outer_loaded.inner.i != 12) {
        return 8;
    }

    // Bit-fields: a:3 and b:2 occupy five bits of the first storage unit; the
    // remaining three bits of that byte are padding and do not compare.
    struct Flags flags;
    flags.a = 5;
    flags.b = 2;
    _Atomic struct Flags flags_object;
    atomic_store(&flags_object, flags);
    const unsigned char *flags_bytes = (const unsigned char *)&flags_object;
    struct Flags flags_expected;
    flags_expected.a = 5;
    flags_expected.b = 2;
    unsigned char *flags_expected_bytes =
        (unsigned char *)&flags_expected;
    flags_expected_bytes[0] = (unsigned char)(
        (flags_bytes[0] & 0x1F) | ((flags_bytes[0] ^ 0xFF) & 0xE0));
    struct Flags flags_desired;
    flags_desired.a = 1;
    flags_desired.b = 3;
    if (!atomic_compare_exchange_strong(&flags_object, &flags_expected,
                                        flags_desired)) {
        return 9;
    }
    struct Flags flags_loaded = atomic_load(&flags_object);
    if (flags_loaded.a != 1 || flags_loaded.b != 3) {
        return 10;
    }

    // A union's trailing alignment padding (bytes 12..15 of the 16-byte Wide)
    // is padding; the first twelve bytes are the value span all members share.
    union Wide wide;
    for (int index = 0; index < 12; ++index) {
        wide.bytes[index] = (unsigned char)(index + 1);
    }
    _Atomic union Wide wide_object;
    atomic_store(&wide_object, wide);
    const unsigned char *wide_bytes = (const unsigned char *)&wide_object;
    union Wide wide_expected;
    for (int index = 0; index < 12; ++index) {
        wide_expected.bytes[index] = wide.bytes[index];
    }
    unsigned char *wide_expected_bytes = (unsigned char *)&wide_expected;
    for (int index = 12; index < 16; ++index) {
        wide_expected_bytes[index] = (unsigned char)(wide_bytes[index] ^ 0xFF);
    }
    union Wide wide_desired;
    for (int index = 0; index < 12; ++index) {
        wide_desired.bytes[index] = (unsigned char)(100 + index);
    }
    if (!atomic_compare_exchange_strong(&wide_object, &wide_expected,
                                        wide_desired)) {
        return 11;
    }
    union Wide wide_loaded = atomic_load(&wide_object);
    for (int index = 0; index < 12; ++index) {
        if (wide_loaded.bytes[index] != (unsigned char)(100 + index)) {
            return 12;
        }
    }

    // A difference inside the union's value span still fails.
    union Wide wrong_wide;
    for (int index = 0; index < 12; ++index) {
        wrong_wide.bytes[index] = wide_desired.bytes[index];
    }
    wrong_wide.bytes[11] = (unsigned char)(wrong_wide.bytes[11] ^ 0xFF);
    union Wide unreachable_wide;
    for (int index = 0; index < 12; ++index) {
        unreachable_wide.bytes[index] = 0;
    }
    if (atomic_compare_exchange_strong(&wide_object, &wrong_wide,
                                       unreachable_wide)) {
        return 13;
    }
    if (wrong_wide.bytes[11] != wide_desired.bytes[11]) {
        return 14;
    }

    return 42;
}
