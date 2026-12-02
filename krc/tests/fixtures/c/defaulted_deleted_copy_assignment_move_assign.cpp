// A copy assignment operator explicitly defaulted on its first declaration is
// defined as deleted when the class declares a move assignment operator
// ([class.copy.assign]), just as it is beside a move constructor. `first =
// second` must be rejected rather than lowered member-wise.
//
// This fixture is registered as a diagnostic test: the compiler must reject it
// with `call to implicitly deleted assignment operator`.

struct DefaultedCopyMoveAssign {
    int value;
    DefaultedCopyMoveAssign() : value(0) {}
    DefaultedCopyMoveAssign& operator=(DefaultedCopyMoveAssign&& other) {
        value = other.value + 1;
        return *this;
    }
    DefaultedCopyMoveAssign& operator=(const DefaultedCopyMoveAssign& other) = default;
};

int main() {
    DefaultedCopyMoveAssign first;
    DefaultedCopyMoveAssign second;
    first = second;
    return 0;
}
