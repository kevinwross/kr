// Catch selection by reference, by const reference and by value (ADR 0065
// §Capability, ADR 0026 §Landing pads). Each form is exercised against a
// distinct thrown object so the status proves both matched and observed the
// right value. A by-value handler copy-initialises its parameter from the
// exception object: the class's copy constructor runs, the handler's copy is
// destroyed when the handler leaves, and a polymorphic exception is sliced to
// the handler's static type. The handler-exit cases also pin when the caught
// exception object is destroyed for each way a handler can leave: a normal
// exit, a new throw, a rethrow and a return (ADR 0065 errata item 4). Returns
// 42.

struct Error {
    int code;
};

struct Pair {
    int first;
    int second;
};

// A trivial record wider than the machine word: the implicit copy must keep
// every field, not only the first word.
struct Triple {
    int first;
    int second;
    int third;
};

// A nested member that declares its own copy constructor. A by-value handler of
// Wrapper has no copy constructor of its own, so its implicit copy has to
// recurse into Inner (ADR 0065 errata item 1).
static int nested_copies = 0;

struct Inner {
    int value;
    Inner() { value = 0; }
    Inner(const Inner& other) {
        nested_copies = nested_copies + 1;
        value = other.value;
    }
};

struct Wrapper {
    Inner inner;
    int code;
};

static void throw_wrapper(int code, int inner_value) {
    Wrapper wrapper;
    wrapper.inner.value = inner_value;
    wrapper.code = code;
    throw wrapper;
}

static void throw_code(int code) {
    Error error;
    error.code = code;
    throw error;
}

static int copied = 0;
static int destroyed = 0;
// Destruction order, one digit per destructor call: 1 = a thrown local (and the
// exception object copied from it), 2 = a by-value handler copy, 3 = an object
// the handler body constructed.
static int order = 0;

struct Tracked {
    int value;
    int tag;
    Tracked() {
        value = 0;
        tag = 1;
    }
    Tracked(const Tracked& other) {
        copied = copied + 1;
        value = other.value;
        tag = 2;
    }
    ~Tracked() {
        destroyed = destroyed + 1;
        order = order * 10 + tag;
    }
};

static void throw_tracked(int value) {
    Tracked tracked;
    tracked.value = value;
    throw tracked;
}

static int logged = 0;

struct Logged {
    int value;
    ~Logged() {
        logged = logged + 1;
        order = order * 10 + 3;
    }
};

struct Base {
    virtual int kind() const { return 1; }
    int code;
};

struct Derived : Base {
    int kind() const override { return 2; }
};

static void throw_derived(int code) {
    Derived derived;
    derived.code = code;
    throw derived;
}

// Returning out of a by-value handler destroys the handler's copy and then
// ends the catch -- destroying the exception object -- before the function
// returns (ADR 0065 errata item 4).
static int catch_and_return(int value) {
    try {
        throw_tracked(value);
    } catch (Tracked tracked) {
        return tracked.value;
    }
    return -1;
}

int main() {
    // By reference: the handler names the thrown object.
    int by_reference = 0;
    try {
        throw_code(20);
    } catch (Error& error) {
        error.code += 1;
        by_reference = error.code;
    }
    if (by_reference != 21) {
        return 2;
    }

    // By const reference: the handler reads through a const binding.
    int by_const_reference = 0;
    try {
        throw_code(11);
    } catch (const Error& error) {
        by_const_reference = error.code;
    }
    if (by_const_reference != 11) {
        return 3;
    }

    // By value: the handler named `error` is a copy, so mutating it leaves the
    // thrown object alone and the value crossed the copy.
    int by_value = 0;
    try {
        throw_code(30);
    } catch (Error error) {
        error.code += 1;
        by_value = error.code;
    }
    if (by_value != 31) {
        return 4;
    }

    // A by-value handler copy-initialises through the class's copy constructor,
    // and its copy is destroyed when the handler exits. throw_tracked's own
    // local is destroyed while the exception propagates, and the exception
    // object itself is destroyed when the handler exits, so three destructor
    // calls are expected: the thrown local, the handler copy and the exception
    // object.
    copied = 0;
    destroyed = 0;
    order = 0;
    int tracked_value = 0;
    try {
        throw_tracked(41);
    } catch (Tracked tracked) {
        tracked_value = tracked.value;
    }
    if (tracked_value != 41) {
        return 5;
    }
    if (copied != 1) {
        return 6;
    }
    if (destroyed != 3) {
        return 7;
    }
    // The thrown local, then the handler copy, then the exception object.
    if (order != 121) {
        return 26;
    }

    // A throw from inside the handler destroys the handler's copy on the way
    // out, then ends the old catch -- destroying the old exception object --
    // and the enclosing handler sees the new exception. The old exception
    // object's destructor therefore runs after the handler's locals.
    copied = 0;
    destroyed = 0;
    order = 0;
    int escaped = 0;
    try {
        try {
            throw_tracked(61);
        } catch (Tracked tracked) {
            (void)tracked.value;
            throw_code(7);
        }
    } catch (Error& error) {
        escaped = error.code;
    }
    if (escaped != 7) {
        return 8;
    }
    if (copied != 1) {
        return 9;
    }
    if (destroyed != 3) {
        return 10;
    }
    // Thrown local, handler copy, old exception object.
    if (order != 121) {
        return 27;
    }

    // A by-value handler of a base class slices the thrown derived object to
    // the handler's static type: the copy's vtable is Base's, so a virtual call
    // through a reference to the copy reaches Base::kind (1), not
    // Derived::kind (2). The data member still crossed the copy.
    int sliced_kind = 0;
    int sliced_code = 0;
    try {
        throw_derived(9);
    } catch (Base base) {
        Base& sliced = base;
        sliced_kind = sliced.kind();
        sliced_code = base.code;
    }
    if (sliced_code != 9) {
        return 11;
    }
    if (sliced_kind != 1) {
        return 12;
    }

    // The unnamed by-value form `catch (T)` is a handler: it selects the same
    // type and runs its body without a name to bind.
    int unnamed = 0;
    try {
        throw_code(13);
    } catch (Error) {
        unnamed = 1;
    }
    if (unnamed != 1) {
        return 13;
    }

    // A rethrow leaves the handler the same way a new throw does: the handler's
    // copy is destroyed while the same exception propagates outward. The outer
    // handler exits normally, so the exception object is destroyed there too:
    // local, handler copy and exception object are three destructor calls.
    copied = 0;
    destroyed = 0;
    order = 0;
    int rethrown = 0;
    try {
        try {
            throw_tracked(81);
        } catch (Tracked tracked) {
            rethrown = tracked.value;
            throw;
        }
    } catch (Tracked& error) {
        rethrown = rethrown + error.value;
    }
    if (rethrown != 162) {
        return 18;
    }
    if (copied != 1) {
        return 19;
    }
    if (destroyed != 3) {
        return 20;
    }
    // The same exception object continues to the outer handler and is
    // destroyed by its normal exit, so the inner handler must not end it:
    // thrown local, handler copy, exception object.
    if (order != 121) {
        return 28;
    }

    // A throw that leaves the handler runs the destructors of the objects the
    // handler body constructed, then the handler's copy, and only then ends the
    // old catch. The body-local destructible has no constructor call, so the
    // copy's cleanup pad is only entered through the body object's pad.
    copied = 0;
    destroyed = 0;
    logged = 0;
    order = 0;
    escaped = 0;
    try {
        try {
            throw_tracked(71);
        } catch (Tracked tracked) {
            Logged object;
            object.value = tracked.value;
            throw_code(17);
        }
    } catch (Error& error) {
        escaped = error.code;
    }
    if (escaped != 17) {
        return 21;
    }
    if (logged != 1) {
        return 22;
    }
    if (copied != 1) {
        return 23;
    }
    if (destroyed != 3) {
        return 24;
    }
    // Thrown local, body object, handler copy, old exception object.
    if (order != 1321) {
        return 29;
    }

    // A rethrow with a handler-body object: the object and the copy are
    // destroyed, but the same exception object reaches the outer handler and is
    // destroyed by its normal exit, so no catch ends during the rethrow.
    copied = 0;
    destroyed = 0;
    logged = 0;
    order = 0;
    rethrown = 0;
    try {
        try {
            throw_tracked(91);
        } catch (Tracked tracked) {
            Logged object;
            object.value = tracked.value;
            rethrown = object.value;
            throw;
        }
    } catch (Tracked& error) {
        rethrown = rethrown + error.value;
    }
    if (rethrown != 182) {
        return 30;
    }
    if (logged != 1) {
        return 31;
    }
    if (copied != 1) {
        return 32;
    }
    if (destroyed != 3) {
        return 33;
    }
    // Thrown local, body object, handler copy, exception object.
    if (order != 1321) {
        return 34;
    }

    // A return out of the handler: the copy and the old catch end before the
    // function returns, so all three destructor calls have happened when the
    // caller resumes.
    copied = 0;
    destroyed = 0;
    order = 0;
    int returned = catch_and_return(51);
    if (returned != 51) {
        return 35;
    }
    if (copied != 1) {
        return 36;
    }
    if (destroyed != 3) {
        return 37;
    }
    // Thrown local, handler copy, exception object.
    if (order != 121) {
        return 38;
    }

    // A trivial record may copy field by field: every member crosses the copy.
    int pair_sum = 0;
    try {
        Pair pair;
        pair.first = 3;
        pair.second = 4;
        throw pair;
    } catch (Pair copy) {
        pair_sum = copy.first + copy.second;
    }
    if (pair_sum != 7) {
        return 25;
    }

    // A trivial record wider than one word keeps its tail too.
    int triple_sum = 0;
    try {
        Triple triple;
        triple.first = 1;
        triple.second = 2;
        triple.third = 3;
        throw triple;
    } catch (Triple copy) {
        triple_sum = copy.first + copy.second + copy.third;
    }
    if (triple_sum != 6) {
        return 43;
    }

    // The by-value handler's implicit copy runs the nested member's declared
    // copy constructor exactly once and carries both members across.
    nested_copies = 0;
    int wrapper_code = 0;
    int wrapper_value = 0;
    try {
        throw_wrapper(23, 4);
    } catch (Wrapper copy) {
        wrapper_code = copy.code;
        wrapper_value = copy.inner.value;
    }
    if (wrapper_code != 23) {
        return 44;
    }
    if (wrapper_value != 4) {
        return 45;
    }
    if (nested_copies != 1) {
        return 46;
    }

    return 42;
}
