// G-255 catch-parameter runtime coverage: a catch parameter named like a
// typedef is a value inside the handler (the functor call must not re-parse the
// typedef), a reference handler can mutate the caught object, and a by-value
// handler owns a copy. Complements the existing exception lifetime fixtures.
//
// Expected: exit 0; no output.

struct Functor {
    int value;
    int operator()(int x) const { return x + value; }
};

typedef int T;

int shadow_typedef() {
    Functor thrown;
    thrown.value = 40;
    try {
        throw thrown;
    } catch (Functor T) {
        return T(1);
    }
    return 0;
}

struct Error {
    int code;
    Error(int value) : code(value) {}
};

int catch_reference() {
    try {
        throw Error(7);
    } catch (Error& T) {
        T.code = T.code + 1;
        return T.code;
    }
    return 0;
}

int catch_copy() {
    try {
        throw Error(9);
    } catch (Error T) {
        T.code = T.code + 3;
        return T.code;
    }
    return 0;
}

int main() {
    if (shadow_typedef() != 41) return 1;
    if (catch_reference() != 8) return 2;
    if (catch_copy() != 12) return 3;
    return 0;
}
