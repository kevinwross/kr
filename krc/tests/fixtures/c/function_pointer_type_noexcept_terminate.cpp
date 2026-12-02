// A function pointer whose declared type is `noexcept` carries a non-throwing
// contract of its own (ADR 0068 amendment 2026-12-01): the call routes to the
// enclosing function's terminate pad whether or not the compiler can prove which
// function the pointer names. `hook` is repointed at `refuse` at run time, so
// the call site's value is not statically known and the declared type is what
// makes the call non-throwing.
//
// Expected exit status: 134. A compiler that treats an indirect call as
// potentially throwing lets the exception unwind into the catch-all and returns
// 1, and one that returns normally returns 9.

struct Error {
    int code;
};

void spare() noexcept {
    // Reached through the same `noexcept`-typed pointer before the
    // reassignment: returning normally through that type must not terminate.
}

void refuse() noexcept {
    Error error;
    error.code = 2;
    throw error;
}

typedef void (*NoThrowHook)() noexcept;

int main() {
    NoThrowHook hook = spare;
    hook();
    hook = refuse;
    try {
        hook();
    } catch (...) {
        return 1;
    }
    return 9;
}
