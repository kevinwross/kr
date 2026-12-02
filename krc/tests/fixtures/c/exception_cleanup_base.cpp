// A cleanup pad starts its snapshot where its enclosing chain ends (ADR 0027
// errata). A `try` body's pad chains to its catch pad, so the objects that were
// live when the `try` was entered must not be part of the body pad's cleanups:
// destroying them there happened before the handler ran and again when the
// enclosing scope exited.
//
// The first scenario checks the early destruction directly: an object declared
// outside the `try` is observed alive inside the handler. The second checks the
// by-value handler parameter, which the old base also put in a nested try
// body's pad: the handler's own copy must survive the nested try and be
// destroyed exactly once, together with the thrown local and the exception
// object.
//
// Returns 42 when both hold.

struct Error {
    int code;
};

static int outer_destroyed = 0;

struct Outer {
    int value;
    ~Outer() {
        outer_destroyed = outer_destroyed + 1;
        value = 0;
    }
};

static int outer_alive_scenario() {
    outer_destroyed = 0;
    Outer outer;
    outer.value = 5;
    int observed_destroys = -1;
    int observed_value = 0;
    try {
        Error error;
        error.code = 1;
        throw error;
    } catch (Error& error) {
        observed_destroys = outer_destroyed;
        observed_value = outer.value;
    }
    // The handler ran with the outer object still alive, and the object was
    // destroyed exactly once, at the end of the function (checked by main after
    // the scope has exited).
    if (observed_destroys != 0) {
        return 1;
    }
    if (observed_value != 5) {
        return 2;
    }
    return 0;
}

static int tracked_destroyed = 0;

struct Tracked {
    int value;
    ~Tracked() {
        tracked_destroyed = tracked_destroyed + 1;
        value = 0;
    }
};

static int other_destroyed = 0;

struct Other {
    int code;
    ~Other() {
        other_destroyed = other_destroyed + 1;
        code = 0;
    }
};

static void raise_tracked(int value) {
    Tracked tracked;
    tracked.value = value;
    throw tracked;
}

static int handler_parameter_scenario() {
    tracked_destroyed = 0;
    other_destroyed = 0;
    int sum = 0;
    int nested_code = 0;
    try {
        raise_tracked(7);
    } catch (Tracked caught) {
        sum = caught.value;
        try {
            Other other;
            other.code = 2;
            throw other;
        } catch (Other& nested) {
            // The nested try body's pad must not have destroyed the handler's
            // parameter: it is still the handler's to use and destroy.
            sum = sum + caught.value;
            nested_code = nested.code;
        }
        sum = sum + caught.value;
    }
    // Thrown local, handler copy, exception object: one destruction each.
    if (sum != 21) {
        return 1;
    }
    if (tracked_destroyed != 3) {
        return 2;
    }
    if (nested_code != 2 || other_destroyed != 2) {
        return 3;
    }
    return 0;
}

int main() {
    if (outer_alive_scenario() != 0) {
        return 1;
    }
    if (outer_destroyed != 1) {
        return 3;
    }
    if (handler_parameter_scenario() != 0) {
        return 2;
    }
    return 42;
}
