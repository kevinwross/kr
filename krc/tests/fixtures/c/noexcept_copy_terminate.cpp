// A copy constructor is implicitly non-throwing (ADR 0068). A by-value
// parameter object is copy-constructed by the caller (ADR 0066); if that copy
// constructor throws, the program terminates with the uncaught-exception
// status, 134, instead of propagating the new Error to the enclosing
// `catch (...)`.
//
// take() takes its Bomb by value, so main copy-constructs the parameter object.
// A compiler that let the new exception propagate would reach the catch-all and
// return 8.
//
// Expected exit status: 134. Any other status is the failure.

struct Error {
    int code;
};

struct Bomb {
    int value;
    Bomb() { value = 0; }
    Bomb(const Bomb& other) {
        Error error;
        error.code = other.value;
        throw error;
    }
};

static void take(Bomb bomb) {
    bomb.value = 100;
}

int main() {
    try {
        Bomb bomb;
        bomb.value = 3;
        take(bomb);
    } catch (...) {
        return 8;
    }
    return 5;
}
