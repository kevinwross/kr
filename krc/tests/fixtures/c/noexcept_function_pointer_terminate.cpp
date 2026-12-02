// A copy construction inside a lambda body is implicitly non-throwing even
// though the body is built as a separate function while another function's
// scope is live, and the lambda is then called through its function pointer
// (ADR 0068, dated amendment). A throw from the copy constructor must terminate
// with the uncaught-exception status, 134, not unwind into main's handlers.
//
// `build` has no captures, so its call goes through the function pointer stored
// for the lambda; a compiler that leaves the lambda body without a terminate pad
// lets the exception escape into main's typed handler and returns 71.
//
// Expected exit status: 134. A compiler that returns normally returns 9.

struct Error {
    int code;
};

struct Bomb {
    int value;
    Bomb() { value = 1; }
    Bomb(const Bomb &other) {
        Error error;
        error.code = other.value;
        throw error;
    }
};

int main() {
    auto build = []() {
        Bomb source;
        Bomb copy(source);
        return copy.value;
    };
    try {
        return build();
    } catch (Error &error) {
        return 70 + error.code;
    } catch (...) {
        return 8;
    }
    return 9;
}
