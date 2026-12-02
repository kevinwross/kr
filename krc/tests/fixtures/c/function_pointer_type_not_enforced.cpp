// A declared-noexcept pointer type is the only thing that makes an indirect
// call non-throwing. A pointer whose declared type is `noexcept(false)` or
// unannotated stays potentially throwing, so an exception from its target
// propagates to the enclosing handler as it did before the contract existed
// (ADR 0068 amendment 2026-12-01). Terminating every indirect call would turn
// these legal calls into exit 134.
//
// Expected exit status: 42 only if both exceptions reached their handlers with
// the right code; a compiler that over-terminates exits 134.

struct Error {
    int code;
};

void refuses() {
    Error error;
    error.code = 2;
    throw error;
}

typedef void (*OptOutHook)() noexcept(false);
typedef void (*LooseHook)();

int main() {
    int status = 0;

    OptOutHook opt_out = refuses;
    try {
        opt_out();
    } catch (Error &error) {
        if (error.code != 2) {
            status = 1;
        }
    }

    LooseHook loose = refuses;
    try {
        loose();
    } catch (Error &error) {
        if (error.code != 2) {
            status = 2;
        }
    }

    return status == 0 ? 42 : status;
}
