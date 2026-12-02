// A copy assignment operator explicitly defaulted on its first declaration is
// defined as deleted when the class declares a move constructor
// ([class.copy.assign]). `first = second` selects that operator, so it must be
// diagnosed instead of silently lowered to the implicit member-wise assignment.
//
// This fixture is registered as a diagnostic test: the compiler must reject it
// with `call to implicitly deleted assignment operator`.

struct DefaultedMove {
    int value;
    DefaultedMove() : value(0) {}
    DefaultedMove(DefaultedMove &&other) : value(other.value) {}
    DefaultedMove &operator=(const DefaultedMove &other) = default;
};

int main() {
    DefaultedMove first;
    DefaultedMove second;
    first = second;
    return 0;
}
