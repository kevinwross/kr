// The positive half of the weak-stub split (ADR 0065): fileio_full.s defines
// __krc_current_exception and _Unwind_Resume weakly and eh.s defines both
// strongly, so an image linking both must get the unwinder. A destructor in the
// throwing frame emits a cleanup pad, which resumes the walk through
// _Unwind_Resume; if the weak trap stub were linked instead, the program would
// exit 1 there rather than reach the handler. Returns 97 (7 + 9 * 10): the
// handler saw the value and the destructor ran exactly once.
struct Error {
    int code;
};

static int destroyed = 0;

struct Guard {
    ~Guard() { destroyed = 9; }
};

static void throw_with_guard(void) {
    Guard guard;
    Error error;
    error.code = 7;
    throw error;
}

int main() {
    int caught = 0;
    try {
        throw_with_guard();
    } catch (Error& error) {
        caught = error.code;
    }
    return caught + destroyed * 10;
}
