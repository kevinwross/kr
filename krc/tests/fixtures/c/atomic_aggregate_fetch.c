// A trivially copyable aggregate has load, store, exchange and compare-exchange
// atomic operations but no arithmetic fetch: the representation has no `+` or
// bitwise operation. `__atomic_fetch_add` on a struct pointer is rejected with
// a diagnostic naming the aggregate.

#include <stdatomic.h>

struct Pair {
    int first;
    int second;
};

int use(struct Pair *pointer) {
    return __atomic_fetch_add(pointer, 1, 0);
}
