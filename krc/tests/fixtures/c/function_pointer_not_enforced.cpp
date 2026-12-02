// A call through a function pointer is enforced only when the compiler can
// prove the target. This fixture pins the documented limits (ADR 0068's dated
// amendments): a genuinely dynamic target is not terminated, because its
// exception specification is unknown at the call site; a statically known
// target that is not declared `noexcept` keeps its potentially-throwing
// contract; and a file-scope pointer whose initializer is not a constant
// address stays a run-time store, so the load is still dynamic. Every exception
// must reach its handler and be caught.
//
// Returns 42 only if all four calls were caught with the right code; a compiler
// that terminates a call here exits 134.

struct Error {
    int code;
};

void refuses() noexcept {
    Error error;
    error.code = 1;
    throw error;
}

void accepts() {
    Error error;
    error.code = 2;
    throw error;
}

typedef void (*Hook)();

// The selected pointer is not known at the call site, even though every value
// it can take is known here.
Hook pick(Hook first, Hook second, int which) {
    return which ? first : second;
}

// A non-constant initialiser is a store in `__krc_init_globals`, not static
// data, so the global's value is not proved at the call site.
Hook choose() {
    return accepts;
}

Hook runtime_initialized = choose();

int main() {
    int status = 0;

    Hook dynamic = pick(refuses, accepts, 1);
    try {
        dynamic();
    } catch (Error &error) {
        if (error.code != 1) {
            status = 1;
        }
    }

    Hook stored = accepts;
    try {
        stored();
    } catch (Error &error) {
        if (error.code != 2) {
            status = 2;
        }
    }

    // Statically known, but not declared noexcept: the call is legal and the
    // exception propagates.
    try {
        ((Hook)accepts)();
    } catch (Error &error) {
        if (error.code != 2) {
            status = 3;
        }
    }

    // A file-scope pointer with a dynamic initializer: the run-time store
    // leaves the load unproved, so the exception still propagates.
    try {
        runtime_initialized();
    } catch (Error &error) {
        if (error.code != 2) {
            status = 4;
        }
    }

    return status == 0 ? 42 : status;
}
