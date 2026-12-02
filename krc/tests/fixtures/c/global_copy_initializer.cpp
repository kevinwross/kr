// A file-scope `S copy(source);` is direct-initialisation from an lvalue of the
// same class, so it copy-constructs `copy` from `source`. The global-
// initialisation lowering registered the implicit construction path for any
// class with a default constructor and ignored the initialiser, so `copy` was
// default-constructed instead.
//
// Returns 42 only when the copy ran exactly once, the default constructor ran
// exactly once (for `source`), and both values are right.

static int copies = 0;
static int defaults = 0;

struct S {
    int value;
    S() : value(1) { ++defaults; }
    S(const S &other) : value(other.value + 100) { ++copies; }
    ~S() {}
};

S source;
S copy(source);

int main() {
    int status = 0;
    if (source.value != 1) {
        status = 1;
    }
    if (copy.value != 101) {
        status = 2;
    }
    if (copies != 1) {
        status = 3;
    }
    if (defaults != 1) {
        status = 4;
    }
    return status == 0 ? 42 : status;
}
