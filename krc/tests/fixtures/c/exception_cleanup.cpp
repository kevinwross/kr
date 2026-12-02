// Destructor cleanup on propagation (ADR 0027): every lexical scope that owns
// a destructible automatic object gets a cleanup landing pad, and the pads
// chain outward through the frame. The guard records the order in which
// destructors ran. The second half covers the four ways a catch handler leaves
// (normal exit, new throw, rethrow, return) and when the caught exception
// object is destroyed (ADR 0065 errata item 4). Returns 42 when every check
// holds.

struct Payload {
    int value;
};

static int destroyed = 0;

struct Guard {
    int order;
    explicit Guard(int which) { order = which; }
    ~Guard() { destroyed = destroyed * 10 + order; }
};

// A destructible object with no constructor: declaring it emits no call, so a
// nested pad chain whose outer scope owns one is entered only through the inner
// scope's pad.
struct Nested {
    int order;
    ~Nested() { destroyed = destroyed * 10 + order; }
};

static void throw_with_guard(int which) {
    Guard guard(which);
    Payload payload;
    payload.value = which;
    throw payload;
}

static int catch_in_callee() {
    try {
        throw_with_guard(1);
    } catch (Payload& payload) {
        return payload.value;
    }
    return 0;
}

// The four ways a catch handler can leave, and whether the exception object is
// destroyed (`__cxa_end_catch`) at the right point (ADR 0065 errata item 4):
// a normal exit and a return end the catch after the handler's automatic
// objects, a new throw ends it after those objects and before the new exception
// propagates, and a rethrow leaves the same exception for the outer handler and
// must not end it here. `exit_order` folds a digit per destructor call:
// 1 = the thrown local (also copied into the exception object), 2 = a by-value
// handler copy, 3 = an object the handler body constructed.
static int exit_order = 0;
static int exit_calls = 0;

struct Tracker {
    int value;
    int tag;
    Tracker() {
        value = 0;
        tag = 1;
    }
    Tracker(const Tracker& other) {
        value = other.value;
        tag = 2;
    }
    ~Tracker() {
        exit_calls = exit_calls + 1;
        exit_order = exit_order * 10 + tag;
    }
};

struct Body {
    int value;
    ~Body() {
        exit_calls = exit_calls + 1;
        exit_order = exit_order * 10 + 3;
    }
};

struct Other {
    int code;
};

static void throw_tracker(int value) {
    Tracker tracker;
    tracker.value = value;
    throw tracker;
}

static void throw_other(int code) {
    Other other;
    other.code = code;
    throw other;
}

static void reset_exit_tracking() {
    exit_order = 0;
    exit_calls = 0;
}

static int normal_exit_path() {
    reset_exit_tracking();
    int caught_value = 0;
    try {
        throw_tracker(31);
    } catch (Tracker tracked) {
        caught_value = tracked.value;
    }
    if (caught_value != 31) {
        return 1;
    }
    if (exit_calls != 3) {
        return 2 + exit_calls;
    }
    if (exit_order != 121) {
        return 8;
    }
    return 0;
}

static int new_throw_path() {
    reset_exit_tracking();
    int escaped = 0;
    try {
        try {
            throw_tracker(41);
        } catch (Tracker tracked) {
            Body body;
            body.value = tracked.value;
            throw_other(7);
        }
    } catch (Other& other) {
        escaped = other.code;
    }
    if (escaped != 7) {
        return 1;
    }
    // The body object and the handler copy are destroyed, then the old catch
    // ends (destroying the old exception object), then the new exception is
    // caught: 1 (local), 3 (body), 2 (copy), 1 (old exception object).
    if (exit_calls != 4) {
        return 2 + exit_calls;
    }
    if (exit_order != 1321) {
        return 9;
    }
    return 0;
}

static int rethrow_path() {
    reset_exit_tracking();
    int seen = 0;
    try {
        try {
            throw_tracker(51);
        } catch (Tracker tracked) {
            Body body;
            body.value = tracked.value;
            seen = tracked.value;
            throw;
        }
    } catch (Tracker& error) {
        seen = seen + error.value;
    }
    if (seen != 102) {
        return 1;
    }
    // The rethrow leaves this exception object for the outer handler, so the
    // outer normal exit destroys it: 1 (local), 3 (body), 2 (copy), 1.
    if (exit_calls != 4) {
        return 2 + exit_calls;
    }
    if (exit_order != 1321) {
        return 10;
    }
    return 0;
}

static int catch_and_return(int value) {
    try {
        throw_tracker(value);
    } catch (Tracker tracked) {
        return tracked.value;
    }
    return -1;
}

static int return_path() {
    reset_exit_tracking();
    int returned = catch_and_return(61);
    if (returned != 61) {
        return 1;
    }
    // The handler copy is destroyed before the function returns, and the catch
    // ends there too: the exception object follows the copy.
    if (exit_calls != 3) {
        return 2 + exit_calls;
    }
    if (exit_order != 121) {
        return 11;
    }
    return 0;
}

int main() {
    // The guard inside the throwing function runs before the handler.
    destroyed = 0;
    int caught = 0;
    try {
        throw_with_guard(4);
    } catch (Payload& payload) {
        caught = payload.value;
    }
    if (caught != 4 || destroyed != 4) {
        return 1;
    }

    // Two guards in one scope are destroyed in reverse construction order.
    destroyed = 0;
    try {
        Guard first(1);
        Guard second(2);
        Payload payload;
        payload.value = 7;
        throw payload;
    } catch (Payload& payload) {
        caught = payload.value;
    }
    if (caught != 7 || destroyed != 21) {
        return 2;
    }

    // A nested scope's guard is destroyed there and the outer guard after it.
    destroyed = 0;
    try {
        Guard outer(5);
        {
            Guard inner(6);
            Payload payload;
            payload.value = 8;
            throw payload;
        }
    } catch (Payload& payload) {
        caught = payload.value;
    }
    if (caught != 8 || destroyed != 65) {
        return 3;
    }

    // A guard constructed after the throw point is not destroyed.
    destroyed = 0;
    try {
        throw_with_guard(3);
    } catch (Payload& payload) {
        caught = payload.value;
    }
    if (caught != 3 || destroyed != 3) {
        return 4;
    }

    // Cleanup also runs when the throw crosses a function boundary.
    destroyed = 0;
    if (catch_in_callee() != 1 || destroyed != 1) {
        return 5;
    }

    // The outer scope's object has no constructor call, and the throw ends the
    // inner scope directly, so the outer pad is reached only through the inner
    // pad's resume. Both destructors must still run, inner first.
    destroyed = 0;
    try {
        Nested outer;
        outer.order = 1;
        {
            Nested inner;
            inner.order = 2;
            Payload payload;
            payload.value = 12;
            throw payload;
        }
    } catch (Payload& payload) {
        caught = payload.value;
    }
    if (caught != 12 || destroyed != 21) {
        return 6;
    }

    // The four handler-exit paths, each in its own function so no object from
    // the caller is live across the handler.
    if (normal_exit_path() != 0) {
        return 7;
    }
    if (new_throw_path() != 0) {
        return 8;
    }
    if (rethrow_path() != 0) {
        return 9;
    }
    if (return_path() != 0) {
        return 10;
    }

    return 42;
}
