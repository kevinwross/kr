// C member access on a struct returned by a call reads the returned value's
// temporary (G-227): a direct call, a nested record member, and the C11
// atomic_load macro, which is a call returning the aggregate image. Returns 42
// when every check holds and a distinct nonzero code for the first failure.

#include <stdatomic.h>

struct Pair {
    int first;
    int second;
};

struct Inner {
    int x;
    int y;
};

struct Outer {
    struct Inner inner;
    struct Pair pair;
};

struct Pair make_pair(void) {
    struct Pair p = {5, 6};
    return p;
}

struct Outer make_outer(void) {
    struct Outer outer = {{21, 22}, {23, 24}};
    return outer;
}

int main(void) {
    if (make_pair().first != 5 || make_pair().second != 6) {
        return 1;
    }
    if (make_outer().inner.y != 22 || make_outer().pair.second != 24) {
        return 2;
    }

    // atomic_load(&object) is a call returning a struct; its member is read
    // from the aggregate value's temporary, not from the first word as an
    // address.
    struct Pair pair = {3, 4};
    _Atomic struct Pair object;
    atomic_store(&object, pair);
    if (atomic_load(&object).first != 3 || atomic_load(&object).second != 4) {
        return 3;
    }
    struct Pair next = {7, 8};
    atomic_store(&object, next);
    if (atomic_load(&object).second != 8) {
        return 4;
    }

    return 42;
}
