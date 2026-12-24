// G-255 scalar new OOM: when malloc refuses, `new T`, `new T()`, `new T(value)`
// and a constructed scalar new all yield null without running a value store,
// vtable store or constructor through the null result. One block leaves only a
// sub-allocation margin in the heap, so the allocator refuses the request
// without a long fill loop.
//
// Expected: exit 0; no output.

#include <stdlib.h>

int constructed = 0;

struct S {
    int value;
    S() : value(7) { constructed = constructed + 1; }
    ~S() {}
};

int main() {
    struct heap_info info;
    if (_heapwalk(&info) != 0 || info.total_bytes == 0u) return 1;
#if defined(__kr216__)
    const unsigned int reserve = 8u;
#else
    const unsigned int reserve = 16u;
#endif
    void* live = malloc(info.total_bytes - reserve);
    if (live == nullptr) return 2;

    int* empty = new int();
    if (empty != nullptr) return 3;
    int* valued = new int(5);
    if (valued != nullptr) return 4;
    S* object = new S();
    if (object != nullptr) return 5;
    S* bare = new S;
    if (bare != nullptr) return 6;
    if (constructed != 0) return 7;

    free(live);
    int* recovered = new int(8);
    if (recovered == nullptr || *recovered != 8) return 8;
    delete recovered;
    return 0;
}
