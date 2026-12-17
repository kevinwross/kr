// Legacy bit-field record shapes: pointers, virtual dispatch, user constructors
// and destructors, explicit member alignment and default member initializers.
// Their IR layout keeps one field per member (pointers stay visible for
// relocations) while matching Sema's packed offsets, object size and array
// stride.

#include <stddef.h>
#include <stdio.h>

static int target = 1234;
static int dtor_count = 0;

struct PtrBits {
    unsigned a : 3;
    unsigned b : 5;
    int *p;
    int x;
};

struct AlignBits {
    char c;
    alignas(8) int x;
    unsigned b : 3;
};

struct DefaultBits {
    unsigned a : 3 = 5;
    unsigned b : 5 = 17;
    int x = 42;
};

struct CtorBits {
    unsigned a : 3;
    unsigned b : 5;
    int x;
    CtorBits(unsigned aa, unsigned bb, int xx) : a(aa), b(bb), x(xx) {}
    ~CtorBits() { dtor_count++; }
};

struct OddCtor {
    unsigned char a : 3;
    unsigned char b : 2;
    OddCtor(unsigned aa, unsigned bb) : a(aa), b(bb) {}
    ~OddCtor() {}
};

struct OddBase {
    unsigned char a : 3;
};

struct OddDerived : OddBase {
    unsigned char b : 2;
};

struct BaseBits {
    unsigned a : 3;
    unsigned b : 5;
    int x;
};

struct DerivedBits : BaseBits {
    unsigned c : 4;
    int y;
};

struct VBase {
    virtual int ping() { return 1; }
    unsigned a : 3;
    int x;
};

struct VDerived : VBase {
    unsigned b : 5;
    int y;
    int ping() override { return 2; }
};

PtrBits g_ptr_bits = {3, 21, &target, 42};
AlignBits g_align_bits = {7, 99, 5};
DefaultBits g_default_bits;
CtorBits g_ctor_bits(6, 22, 43);

static int check_pointer_member() {
    int failures = 0;
    if (sizeof(PtrBits) != sizeof(unsigned int) + sizeof(int *) + sizeof(int))
        failures |= 1;
    if (g_ptr_bits.a != 3 || g_ptr_bits.b != 21 ||
        g_ptr_bits.p != &target || g_ptr_bits.x != 42)
        failures |= 2;
    PtrBits local = {1, 2, &target, 3};
    PtrBits arr[2] = {{4, 5, &target, 6}, {7, 8, &target, 9}};
    if (local.a != 1 || local.b != 2 || local.p != &target || local.x != 3)
        failures |= 4;
    if (arr[1].a != 7 || arr[1].b != 8 || arr[1].p != &target ||
        arr[1].x != 9)
        failures |= 8;
    return failures;
}

static int check_explicit_alignment() {
    int failures = 0;
    if (sizeof(AlignBits) != 16 || alignof(AlignBits) != 8 ||
        offsetof(AlignBits, x) != 8)
        failures |= 1;
    AlignBits local = {7, 99, 5};
    if (local.c != 7 || local.x != 99 || local.b != 5) failures |= 2;
    if (g_align_bits.c != 7 || g_align_bits.x != 99 ||
        g_align_bits.b != 5)
        failures |= 4;
    return failures;
}

static int check_default_member_init() {
    int failures = 0;
    if (sizeof(DefaultBits) != 2 * sizeof(int)) failures |= 1;
    DefaultBits local;
    if (local.a != 5 || local.b != 17 || local.x != 42) failures |= 2;
    if (g_default_bits.a != 5 || g_default_bits.b != 17 ||
        g_default_bits.x != 42)
        failures |= 4;
    return failures;
}

static int check_constructor_destructor() {
    int failures = 0;
    if (sizeof(CtorBits) != 2 * sizeof(int)) failures |= 1;
    if (g_ctor_bits.a != 6 || g_ctor_bits.b != 22 || g_ctor_bits.x != 43)
        failures |= 2;
    const int before = dtor_count;
    {
        CtorBits local(5, 17, 42);
        if (local.a != 5 || local.b != 17 || local.x != 42) failures |= 4;
    }
    if (dtor_count != before + 1) failures |= 8;
    return failures;
}

static OddCtor make_odd(unsigned aa, unsigned bb) {
    OddCtor value(aa, bb);
    return value;
}

static int check_odd_size() {
    int failures = 0;
    if (sizeof(OddCtor) != 1 || sizeof(OddDerived) != 2) failures |= 1;
    OddCtor local(5, 2);
    OddCtor arr[2] = {OddCtor(1, 2), OddCtor(3, 1)};
    OddCtor copy = make_odd(6, 3);
    OddDerived derived;
    derived.a = 4;
    derived.b = 3;
    if (local.a != 5 || local.b != 2) failures |= 2;
    if (arr[0].a != 1 || arr[0].b != 2 || arr[1].a != 3 || arr[1].b != 1)
        failures |= 4;
    if (copy.a != 6 || copy.b != 3) failures |= 8;
    if (derived.a != 4 || derived.b != 3) failures |= 16;
    return failures;
}

static int check_base_class() {
    int failures = 0;
    if (sizeof(BaseBits) != 2 * sizeof(int) ||
        sizeof(DerivedBits) != 4 * sizeof(int) ||
        offsetof(DerivedBits, y) != 3 * sizeof(int))
        failures |= 1;
    DerivedBits derived;
    derived.a = 5;
    derived.b = 17;
    derived.x = 42;
    derived.c = 3;
    derived.y = 4;
    if (derived.a != 5 || derived.b != 17 || derived.x != 42 ||
        derived.c != 3 || derived.y != 4)
        failures |= 2;
    DerivedBits arr[2];
    arr[1].a = 1;
    arr[1].b = 2;
    arr[1].x = 3;
    arr[1].c = 4;
    arr[1].y = 5;
    if (arr[1].a != 1 || arr[1].b != 2 || arr[1].x != 3 ||
        arr[1].c != 4 || arr[1].y != 5)
        failures |= 4;
    return failures;
}

static int check_virtual() {
    int failures = 0;
    if (sizeof(VBase) != sizeof(void *) + 2 * sizeof(int) ||
        sizeof(VDerived) != sizeof(void *) + 4 * sizeof(int))
        failures |= 1;
    VBase base;
    base.a = 3;
    base.x = 9;
    if (base.ping() != 1 || base.a != 3 || base.x != 9) failures |= 2;
    VDerived derived;
    derived.a = 4;
    derived.b = 6;
    derived.x = 10;
    derived.y = 11;
    if (derived.ping() != 2 || derived.a != 4 || derived.b != 6 ||
        derived.x != 10 || derived.y != 11)
        failures |= 4;
    VDerived arr[2];
    arr[1].a = 1;
    arr[1].b = 2;
    arr[1].x = 3;
    arr[1].y = 4;
    if (arr[1].ping() != 2 || arr[1].a != 1 || arr[1].b != 2 ||
        arr[1].x != 3 || arr[1].y != 4)
        failures |= 8;
    return failures;
}

int main() {
    int failures = 0;
    if (check_pointer_member() != 0) failures |= 1;
    if (check_explicit_alignment() != 0) failures |= 2;
    if (check_default_member_init() != 0) failures |= 4;
    if (check_constructor_destructor() != 0) failures |= 8;
    if (check_base_class() != 0) failures |= 16;
    if (check_virtual() != 0) failures |= 32;
    if (check_odd_size() != 0) failures |= 64;
    if (failures == 0) printf("legacy bitfield ok\n");
    return failures;
}
