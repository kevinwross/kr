// A destructor is implicitly non-throwing (ADR 0068). If it throws while the
// stack is already unwinding, the program terminates with the
// uncaught-exception status, 134; an enclosing `catch (...)` must not see the
// new exception.
//
// rise() throws a Payload out of a scope that owns a Guard, so the Guard's
// destructor runs during unwinding and throws an Error. A compiler that let the
// new exception propagate would reach the `catch (...)` in main and return 8.
//
// Expected exit status: 134. Any other status is the failure.

struct Error {
    int code;
};

struct Payload {
    int value;
};

struct Guard {
    ~Guard() {
        Error error;
        error.code = 1;
        throw error;
    }
};

static void rise() {
    Guard guard;
    Payload payload;
    payload.value = 2;
    throw payload;
}

int main() {
    try {
        rise();
    } catch (Payload& payload) {
        return 7 + payload.value;
    } catch (...) {
        return 8;
    }
    return 9;
}
