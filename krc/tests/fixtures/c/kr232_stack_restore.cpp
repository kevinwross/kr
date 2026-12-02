// The pad-entry SP restore (ADR 0065 §Backend): a cleanup pad whose destructor
// calls a function, and a handler that calls one. Without the restore, the
// first call inside the pad builds its frame over the frames being unwound and
// the status is not 26. Returns 26 (touched == 2, call_me(2) == 6, 6 + 2 * 10).
struct Error {
    int code;
};

int touched = 0;

void note(int value) {
    touched = touched * 10 + value;
}

struct Guard {
    int which;
    explicit Guard(int value) { which = value; }
    ~Guard() { note(which); }
};

int call_me(int value) {
    return value * 3;
}

static void deep(int value) {
    Guard guard(value);
    Error error;
    error.code = value;
    throw error;
}

int main() {
    try {
        deep(2);
    } catch (Error& error) {
        return call_me(error.code) + touched * 10;
    }
    return 1;
}
