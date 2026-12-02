// Exception handling over the `.cpp_except` descriptors and the runtime
// unwinder (ADR 0026): a throw in a callee reaches a handler in a caller, a
// base-class handler catches a derived exception, a catch-all sees the
// exception, and a rethrow leaves the inner handler for the outer one.
// Returns 42 when every check holds.

struct Base {
    virtual int kind() const { return 1; }
    int code;
};

struct Derived : Base {
    int kind() const override { return 2; }
};

static void throw_base(int code) {
    Base value;
    value.code = code;
    throw value;
}

static void throw_derived(int code) {
    Derived value;
    value.code = code;
    throw value;
}

// Two frames between the throw and the handler.
static void throw_deep(int code) {
    throw_derived(code);
}

// The exception object itself is destroyed when its handler exits (C++
// [except.ctor]). Count the destructor calls so the test can tell the local
// that was thrown from the copied exception object: the local is destroyed
// while unwinding, the exception object after the catch body.
static int tracked_destroyed = 0;
static const void* tracked_first_address = nullptr;
static const void* tracked_last_address = nullptr;

struct Tracked {
    int code;
    ~Tracked() {
        ++tracked_destroyed;
        const void* address = static_cast<const void*>(this);
        if (tracked_first_address == nullptr) {
            tracked_first_address = address;
        }
        tracked_last_address = address;
    }
};

static void throw_tracked(int code) {
    Tracked value;
    value.code = code;
    throw value;
}

// A by-value handler's implicit copy recurses into a member's own copy
// constructor (ADR 0065 errata item 1), so the nested Part records its copy and
// the handler observes both fields. `Wrapped` declares no copy constructor.
static int part_copies = 0;

struct Part {
    int value;
    Part() { value = 0; }
    Part(const Part& other) {
        ++part_copies;
        value = other.value;
    }
};

struct Wrapped {
    Part part;
    int code;
};

static void throw_wrapped(int code, int part_value) {
    Wrapped wrapped;
    wrapped.part.value = part_value;
    wrapped.code = code;
    throw wrapped;
}

static int nested(int code) {
    try {
        try {
            throw_derived(code);
        } catch (Base& value) {
            // Not the handler for this type: pass the exception outward.
            throw;
        }
    } catch (Derived& value) {
        return value.code;
    }
    return 0;
}

// A by-value record parameter is the callee's object (ADR 0066): a throw from the
// body destroys it while unwinding, exactly once, before the handler runs, and
// the caller's source object is untouched. The nested member's copy constructor
// also pins that the parameter object is copy-constructed once at the call.
static int parameter_copies = 0;
static int parameter_dtors = 0;

struct ParameterPart {
    int value;
    ParameterPart() : value(1) {}
    ParameterPart(const ParameterPart& other) : value(other.value + 100) {
        ++parameter_copies;
    }
    ~ParameterPart() { ++parameter_dtors; }
};

struct ParameterRecord {
    ParameterPart part;
    int tail;
};

struct ThrownByParameter {
    int code;
};

static void consume(ParameterRecord value) {
    if (value.tail == 2) {
        ThrownByParameter error;
        error.code = value.part.value;
        throw error;
    }
}

int main() {
    // A handler in the caller catches a throw from a callee two frames down.
    int caught = 0;
    try {
        throw_deep(4);
    } catch (Derived& value) {
        caught = value.code;
    }
    if (caught != 4) {
        return 1;
    }

    // A base-class handler catches a derived exception.
    int base_catch = 0;
    try {
        throw_derived(5);
    } catch (Base& value) {
        base_catch = value.kind() + value.code;
    }
    if (base_catch != 7) {
        return 2;
    }

    // A matched handler is selected over the base-class one when it comes
    // first.
    int first = 0;
    try {
        throw_derived(6);
    } catch (Derived& value) {
        first = 1;
    } catch (Base& value) {
        first = 2;
    }
    if (first != 1) {
        return 3;
    }

    // A catch-all sees an exception no typed handler matched.
    int catch_all = 0;
    try {
        throw_base(3);
    } catch (...) {
        catch_all = 1;
    }
    if (catch_all != 1) {
        return 4;
    }

    // Rethrow from a handler reaches the enclosing try.
    if (nested(7) != 7) {
        return 5;
    }

    // An exception thrown inside a handler is caught by its enclosing try.
    int from_handler = 0;
    try {
        try {
            throw_base(1);
        } catch (Base& value) {
            (void)value;
            throw_derived(9);
        }
    } catch (Derived& value) {
        from_handler = value.code;
    }
    if (from_handler != 9) {
        return 6;
    }

    // A by-value handler copies the thrown object and slices it to the
    // handler's static type: a virtual call through a reference to the copy
    // reaches Base::kind (1), not Derived::kind (2), and the data member
    // crossed the copy.
    int value_kind = 0;
    int value_code = 0;
    try {
        throw_derived(8);
    } catch (Base value) {
        Base& sliced = value;
        value_kind = sliced.kind();
        value_code = value.code;
    }
    if (value_code != 8) {
        return 7;
    }
    if (value_kind != 1) {
        return 8;
    }

    // The copied exception object is destroyed exactly once when the handler
    // exits, after the catch body, and it is not the thrown local.
    int tracked_code = 0;
    try {
        throw_tracked(11);
    } catch (Tracked& value) {
        tracked_code = value.code;
    }
    if (tracked_code != 11) {
        return 9;
    }
    if (tracked_destroyed != 2) {
        return 10;
    }
    if (tracked_first_address == nullptr || tracked_last_address == nullptr ||
        tracked_first_address == tracked_last_address) {
        return 11;
    }

    // The by-value handler's implicit copy runs the nested member's declared
    // copy constructor exactly once and carries both members across.
    part_copies = 0;
    int wrapped_code = 0;
    int wrapped_part = 0;
    try {
        throw_wrapped(12, 4);
    } catch (Wrapped value) {
        wrapped_code = value.code;
        wrapped_part = value.part.value;
    }
    if (wrapped_code != 12) {
        return 12;
    }
    if (wrapped_part != 4) {
        return 13;
    }
    if (part_copies != 1) {
        return 14;
    }

    // A throw out of a callee that took a record by value destroys the parameter
    // object while unwinding: one copy construction at the call, one destructor
    // in the callee's exit cleanup, and the caller's object untouched.
    ParameterRecord parameter_source;
    parameter_source.part.value = 1;
    parameter_source.tail = 2;
    int thrown_part = 0;
    try {
        consume(parameter_source);
    } catch (ThrownByParameter& error) {
        thrown_part = error.code;
    }
    if (thrown_part != 101) {
        return 15;
    }
    if (parameter_copies != 1) {
        return 16;
    }
    if (parameter_dtors != 1) {
        return 17;
    }
    if (parameter_source.part.value != 1) {
        return 18;
    }

    return 42;
}
