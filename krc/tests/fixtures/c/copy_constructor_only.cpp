// A record whose only special member is an in-class copy constructor is
// non-trivial for the purposes of a call (ADR 0066): the caller copy-constructs
// the parameter object exactly once, an implicit copy of a containing record
// recurses into that copy constructor, the argument stays untouched, and the
// callee owns and destroys the parameter object exactly once.
//
// `Inner` declares no destructor and no move constructor; its copy constructor,
// defined in the class, is its only special member. Sema records an in-class
// constructor definition under the bare class name while the lookup that decides
// this record's call convention used to expect the declaration arity key, so the
// record was passed by value and neither scenario copied at all.
//
// Scenario 2 adds a member with a destructor so the callee-owned parameter's
// destruction is observable. It is only scenario 1 that distinguishes the fixed
// compiler, because a destructible member already made the record non-trivial.
//
// Returns 42 when both hold.

static int inner_copies = 0;

struct Inner {
    int value;
    Inner(int v) : value(v) {}
    Inner(const Inner& other) : value(other.value + 100) {
        inner_copies = inner_copies + 1;
    }
};

struct Payload {
    Inner inner;
    int tail;
};

// Mutates its own parameter object and returns the copied value: 101 proves the
// copy constructor ran, and the caller's object must stay at 1.
static int take(Payload value) {
    value.tail = value.tail + 1;
    return value.inner.value;
}

static int guard_destroyed = 0;

struct Guard {
    int value;
    ~Guard() { guard_destroyed = guard_destroyed + 1; }
};

struct Owned {
    Inner inner;
    Guard guard;
    int tail;
};

static int take_owned(Owned value) {
    value.tail = value.tail + 1;
    return value.inner.value;
}

int main() {
    // The caller copies the parameter object once, recursing into the member's
    // in-class copy constructor, and leaves the source untouched.
    inner_copies = 0;
    Payload source{Inner(1), 2};
    if (take(source) != 101) {
        return 1;
    }
    if (inner_copies != 1) {
        return 2;
    }
    if (source.inner.value != 1 || source.tail != 2) {
        return 3;
    }

    // The same copy rule with an object whose destruction is observable: the
    // callee owns the parameter and destroys it once (the Guard member), the
    // nested Inner copy ran, and the source is untouched.
    inner_copies = 0;
    guard_destroyed = 0;
    Guard guard_source;
    guard_source.value = 0;
    Owned owned{Inner(1), guard_source, 2};
    if (take_owned(owned) != 101) {
        return 4;
    }
    if (inner_copies != 1) {
        return 5;
    }
    if (guard_destroyed != 1) {
        return 6;
    }
    if (owned.inner.value != 1 || owned.tail != 2) {
        return 7;
    }
    return 42;
}
