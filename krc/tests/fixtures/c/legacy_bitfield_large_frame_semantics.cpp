// All legacy bit-field record shapes in one large-frame function. The char
// store into AlignBits lands after enough temporaries that its value home is
// beyond the direct KR232 frame displacement; the folded address must be
// re-formed after the value because materializing the value uses R7.

#include <stddef.h>
#include <stdio.h>

static int target = 77;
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

struct OffsetAlign {
    unsigned a : 3;
    char c;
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

int main() {
    int status = 0;
    const int int_size = (int)sizeof(int);
    if ((int)sizeof(PtrBits) != 3 * int_size) status |= 1;
    if ((int)sizeof(AlignBits) != 16 || alignof(AlignBits) != 8) status |= 2;
    if ((int)offsetof(AlignBits, x) != 8) status |= 4;
    if ((int)sizeof(DefaultBits) != 2 * int_size) status |= 8;
    if ((int)sizeof(CtorBits) != 2 * int_size) status |= 16;
    if ((int)sizeof(BaseBits) != 2 * int_size) status |= 32;
    if ((int)sizeof(DerivedBits) != 4 * int_size) status |= 64;
    if ((int)offsetof(DerivedBits, y) != 3 * int_size) status |= 128;
    if ((int)sizeof(VBase) != (int)sizeof(void *) + 2 * int_size) status |= 256;
    if ((int)sizeof(VDerived) != (int)sizeof(void *) + 4 * int_size) status |= 512;

    struct PtrBits local = {1, 2, &target, 3};
    struct PtrBits arr[2] = {{4, 5, &target, 6}, {7, 8, &target, 9}};
    if ((int)local.a != 1 || (int)local.b != 2 || local.p != &target ||
        local.x != 3)
        status |= 1024;
    if ((int)arr[1].a != 7 || (int)arr[1].b != 8 || arr[1].p != &target ||
        arr[1].x != 9)
        status |= 2048;

    struct AlignBits align_local = {7, 99, 5};
    if (align_local.c != 7 || align_local.x != 99 || (int)align_local.b != 5)
        status |= 4096;

    struct OffsetAlign offset_local = {5, 42};
    if ((int)offset_local.a != 5 || offset_local.c != 42)
        status |= 524288;

    struct DefaultBits default_local;
    if ((int)default_local.a != 5 || (int)default_local.b != 17 ||
        default_local.x != 42)
        status |= 8192;

    {
        struct CtorBits ctor_local(5, 17, 42);
        if ((int)ctor_local.a != 5 || (int)ctor_local.b != 17 ||
            ctor_local.x != 42)
            status |= 16384;
        struct CtorBits ctor_arr[2] = {{1, 2, 3}, {4, 5, 6}};
        if ((int)ctor_arr[1].a != 4 || (int)ctor_arr[1].b != 5 ||
            ctor_arr[1].x != 6)
            status |= 32768;
    }
    if (dtor_count != 3) status |= 65536;

    struct DerivedBits derived;
    derived.a = 5;
    derived.b = 17;
    derived.x = 42;
    derived.c = 3;
    derived.y = 4;
    if ((int)derived.a != 5 || (int)derived.b != 17 || derived.x != 42 ||
        (int)derived.c != 3 || derived.y != 4)
        status |= 131072;

    struct VBase vbase;
    vbase.a = 3;
    vbase.x = 9;
    struct VDerived vderived;
    vderived.a = 4;
    vderived.b = 6;
    vderived.x = 10;
    vderived.y = 11;
    if (vbase.ping() != 1 || vderived.ping() != 2 || (int)vderived.a != 4 ||
        (int)vderived.b != 6 || vderived.x != 10 || vderived.y != 11)
        status |= 262144;

    printf("legacy %d %d %d %d\n", (int)(sizeof(VDerived) / sizeof(int)),
           (int)sizeof(AlignBits), (int)(sizeof(PtrBits) / sizeof(int)),
           (int)(sizeof(DerivedBits) / sizeof(int)));
    printf("dbg align %d %d %d dtor %d\n", (int)align_local.c, align_local.x,
           (int)align_local.b, dtor_count);
    return status;
}
