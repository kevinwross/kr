// A by-value record parameter is copy-constructed exactly once, by the caller,
// into the object the hidden pointer names; the callee owns that object for its
// whole body and destroys it on exit (ADR 0066). The counter object is a member
// so the copy is the implicit one of the outer record, which must recurse into
// the member's user copy constructor exactly once.
//
// Returns 42 when, per call form, the copy count, the destructor count, the
// callee's mutation isolation and the parameter object's own identity all hold.

static int copies = 0;
static int dtors = 0;
static int* last_parameter_address = 0;

struct Inner {
    int value;
    Inner() : value(1) {}
    Inner(const Inner& other) : value(other.value + 100) { ++copies; }
    ~Inner() { ++dtors; }
};

struct Outer {
    Inner inner;
    int tail;
};

// The callee mutates its parameter object, and the caller's object must not move.
static int take(Outer value) {
    value.inner.value += 10;
    value.tail = 7;
    return value.inner.value + value.tail;
}

// Address identity: the parameter object is its own object, at a stable address,
// and writes through that address are visible in the callee.
static int take_by_address(Outer value) {
    last_parameter_address = &value.inner.value;
    *last_parameter_address = 5;
    return value.inner.value + value.tail;
}

static int take_inner(Inner value) { return value.value; }

// Recursion: every level owns its own parameter object and destroys it.
static int recurse(Outer value, int depth) {
    if (depth == 0) {
        return value.inner.value;
    }
    return recurse(value, depth - 1);
}

int main() {
    Outer source;
    source.inner.value = 1;
    source.tail = 2;

    // An lvalue argument is copy-constructed once into the parameter object.
    if (take(source) != 118) {
        return 1;
    }
    if (copies != 1) {
        return 2;
    }
    // The callee destroyed its object when it returned.
    if (dtors != 1) {
        return 3;
    }
    // The callee's writes reached only its own object.
    if (source.inner.value != 1 || source.tail != 2) {
        return 4;
    }

    // The parameter object has its own address, not the argument's.
    if (take_by_address(source) != 7) {
        return 5;
    }
    if (last_parameter_address == &source.inner.value) {
        return 6;
    }
    if (copies != 2 || dtors != 2) {
        return 7;
    }
    if (source.inner.value != 1) {
        return 8;
    }

    // A prvalue argument is materialised into the parameter object directly, so
    // its copy constructor does not run: C++17 elides it.
    if (take_inner(Inner()) != 1) {
        return 9;
    }
    if (copies != 2) {
        return 10;
    }
    if (dtors != 3) {
        return 11;
    }

    // Every recursive call owns and destroys its own parameter object. Each copy
    // adds 100 to the value, so three copies from 1 reach 301.
    if (recurse(source, 2) != 301) {
        return 12;
    }
    if (copies != 5) {
        return 13;
    }
    if (dtors != 6) {
        return 14;
    }
    if (source.inner.value != 1) {
        return 15;
    }
    return 42;
}
