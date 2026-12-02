// A file-scope function pointer initialised with a constant function address is
// link-time data, not a run-time store: the load names its one target, so
// ADR 0068's contract sees the target's exception specification. `refuse` is
// declared `noexcept`, so an exception escaping the call through `handler`
// terminates with the uncaught-exception status and main's catch handlers never
// see it.
//
// The initialiser used to lower to a store in `__krc_init_globals`, leaving the
// load dynamic and the exception propagating into the catch-all.
//
// Expected exit status: 134. A compiler that treats the load as dynamic lets
// the exception unwind into the catch-all and returns 1, and one that returns
// normally returns 9.

struct Error {
    int code;
};

void refuse() noexcept {
    Error error;
    error.code = 2;
    throw error;
}

typedef void (*Hook)();

Hook handler = refuse;

int main() {
    try {
        handler();
    } catch (...) {
        return 1;
    }
    return 9;
}
