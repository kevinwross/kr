// A user-declared move constructor makes the implicitly declared copy
// assignment operator deleted ([class.copy.assign]): `first = second` has no
// viable operator and must be rejected, not lowered to a field-wise copy.
// Returns nothing: it must not compile.

struct MoveOnly {
    int value;
    MoveOnly() : value(0) {}
    MoveOnly(MoveOnly &&other) : value(other.value) {}
};

int main() {
    MoveOnly first;
    MoveOnly second;
    first = second;
    return 0;
}
