// C legacy bit-field records with a pointer member or an _Atomic member. The
// one-field-per-member IR layout keeps the pointer visible to relocations while
// matching Sema's packed size and alignment; a coverage field would hide it.

#include <stdio.h>

static int target = 77;

struct PtrBits {
    unsigned a : 3;
    unsigned b : 5;
    int *p;
    int x;
};

// Only KR32 provides atomics here, so the _Atomic member shape is compiled on
// KR32; the pointer shape runs on every target.
#if defined(__kr32__)
struct AtomicBits {
    unsigned a : 3;
    _Atomic int v;
    int x;
};
struct AtomicBits g_atomic_bits = {5, 77, 9};
#endif

struct PtrBits g_ptr_bits = {3, 21, &target, 42};

int main(void) {
    int failures = 0;
    const int int_size = (int)sizeof(int);
    if ((int)sizeof(struct PtrBits) != 3 * int_size) failures |= 1;
#if defined(__kr32__)
    if ((int)sizeof(struct AtomicBits) != 3 * int_size) failures |= 2;
#endif

    if ((int)g_ptr_bits.a != 3 || (int)g_ptr_bits.b != 21 ||
        g_ptr_bits.p != &target || g_ptr_bits.x != 42)
        failures |= 4;
    struct PtrBits local = {1, 2, &target, 3};
    struct PtrBits arr[2] = {{4, 5, &target, 6}, {7, 8, &target, 9}};
    if ((int)local.a != 1 || (int)local.b != 2 || local.p != &target ||
        local.x != 3)
        failures |= 8;
    if ((int)arr[1].a != 7 || (int)arr[1].b != 8 || arr[1].p != &target ||
        arr[1].x != 9 || *arr[1].p != 77)
        failures |= 16;

#if defined(__kr32__)
    if ((int)g_atomic_bits.a != 5 || (int)g_atomic_bits.v != 77 ||
        g_atomic_bits.x != 9)
        failures |= 32;
    struct AtomicBits atomic_local = {1, 2, 3};
    struct AtomicBits atomic_arr[2] = {{4, 5, 6}, {7, 8, 9}};
    if ((int)atomic_local.a != 1 || (int)atomic_local.v != 2 ||
        atomic_local.x != 3)
        failures |= 64;
    if ((int)atomic_arr[1].a != 7 || (int)atomic_arr[1].v != 8 ||
        atomic_arr[1].x != 9)
        failures |= 128;
#endif

    if (failures == 0) printf("legacy bitfield c ok\n");
    return failures;
}
