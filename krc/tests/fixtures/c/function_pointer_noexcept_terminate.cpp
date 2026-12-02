// An indirect call whose target is statically known carries that target's
// exception specification. `refuse` is declared `noexcept`, so a cast of the
// function to a function-pointer type is still the same function: an exception
// escaping the call terminates with the uncaught-exception status (ADR 0068's
// dated amendment), and main's catch handlers never see it.
//
// Expected exit status: 134. A compiler that treats every indirect call as
// potentially throwing lets the exception unwind into the catch-all and
// returns 1, and one that returns normally returns 9.

struct Error {
    int code;
};

void refuse() noexcept {
    Error error;
    error.code = 2;
    throw error;
}

typedef void (*Hook)();

int main() {
    try {
        ((Hook)refuse)();
    } catch (...) {
        return 1;
    }
    return 9;
}
