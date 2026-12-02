// Same-name member overloads resolve by argument count and, for candidates of
// one arity, by the argument's conversion rank. Before this, the member path
// took the first declaration of the name: a second arity was unreachable and a
// same-arity pair silently called the first overload whatever the argument.
//
// Returns 42 only if every call selects the overload its argument list names.
// The out-of-line class also pins that a declaration in the class body and its
// definition in this translation unit share one overload identity.

struct Selector {
    int pick(int value) { return 3; }
    int pick(const char* text) { return 7; }
    int pick(int first, int second) { return first + second; }
};

// Two overloads of each name differ only in the parameter type; a const object
// additionally has to reach the const overload of each pair.
struct Reader {
    int read(int value) { return 1; }
    int read(int value) const { return 2; }
    int read(const char* text) { return 3; }
    int read(const char* text) const { return 4; }
};

// A name declared in the class body and defined out of line beside an in-class
// overload of the same name.
struct Split {
    int compute(int value);
    int compute(int first, int second) { return first * second; }
    int compute(long value) { return 9; }
};

int Split::compute(int value) { return value + 1; }

// An unqualified call inside a member body resolves against `this` by the same
// ranking as a qualified one.
struct Caller {
    int call(int value) { return value; }
    int call(int first, int second) { return first + second; }
    int forward(int first, int second) { return call(first, second); }
};

int main() {
    Selector selector;
    if (selector.pick(1) != 3) {
        return 1;
    }
    if (selector.pick("x") != 7) {
        return 2;
    }
    if (selector.pick(20, 22) != 42) {
        return 3;
    }

    Reader reader;
    if (reader.read(5) != 1) {
        return 4;
    }
    if (reader.read("x") != 3) {
        return 5;
    }
    const Reader frozen = reader;
    if (frozen.read(5) != 2) {
        return 6;
    }
    if (frozen.read("x") != 4) {
        return 7;
    }

    Split split;
    if (split.compute(5) != 6) {
        return 8;
    }
    if (split.compute(5L) != 9) {
        return 9;
    }
    if (split.compute(6, 7) != 42) {
        return 10;
    }

    Caller caller;
    if (caller.forward(20, 22) != 42) {
        return 11;
    }
    return 42;
}
