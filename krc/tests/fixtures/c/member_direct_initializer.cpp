// C++17 requires a member-initialiser's prvalue to initialise the member
// directly: `Outer() : inner(Inner(5))` calls Inner's constructor once with
// `inner` as the object, and no copy or move constructor runs.
//
// The lowering used to materialise `Inner(5)` into a temporary and then
// copy-construct `inner` from it, so a program with a constructor integer and a
// copy-constructor counter saw one construction and one copy where the standard
// allows exactly one construction and no copy. This fixture counts both.
//
// Returns 42 only when the value, the construction count and the destruction
// count are all exactly right.

static int inner_constructions = 0;
static int inner_copies = 0;
static int inner_destroyed = 0;

struct Inner {
    int value;
    Inner(int start) : value(start) { ++inner_constructions; }
    Inner(const Inner &other) : value(other.value) { ++inner_copies; }
    ~Inner() { ++inner_destroyed; }
};

struct Outer {
    Inner inner;
    Outer() : inner(Inner(5)) {}
};

int main() {
    int status = 0;
    {
        Outer outer;
        if (outer.inner.value != 5) {
            status = 1;
        }
        // The prvalue initialised `inner` in place: one construction, no copy.
        if (inner_constructions != 1) {
            status = 2;
        }
        if (inner_copies != 0) {
            status = 3;
        }
    }
    // The member was constructed once and destroyed once, with no temporary
    // left over from the elided construction.
    if (inner_destroyed != 1) {
        status = 4;
    }
    return status == 0 ? 42 : status;
}
