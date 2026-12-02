// A by-value handler copy-initialises its parameter from the exception object.
// If that copy constructor throws, the program must terminate with the
// uncaught-exception status -- 134, the value ADR 0065 Q4-A fixes -- and the new
// exception must not reach an enclosing handler (ADR 0065 errata item 1).
//
// The inner `catch (Bomb caught)` begins its catch and then copies, so the
// throwing copy constructor runs between __cxa_begin_catch and the handler body.
// A compiler that lets the new exception propagate outward reaches the outer
// catch-all and returns 8; the fixed compiler never gets there.
//
// Expected exit status: 134. Any other status is the failure.

struct Error {
    int code;
};

static int copy_threw = 0;

struct Bomb {
    int value;
    Bomb() { value = 0; }
    Bomb(const Bomb& other) {
        Error error;
        error.code = other.value;
        copy_threw = 1;
        throw error;
    }
};

static void throw_bomb(int value) {
    Bomb bomb;
    bomb.value = value;
    throw bomb;
}

int main() {
    try {
        try {
            throw_bomb(9);
        } catch (Bomb caught) {
            // The parameter's copy constructor threw, so this body never runs.
            return 10 + copy_threw + caught.value;
        }
    } catch (...) {
        // Reachable only if the throwing copy propagated instead of terminating.
        return 7 + copy_threw;
    }
    return 3;
}
