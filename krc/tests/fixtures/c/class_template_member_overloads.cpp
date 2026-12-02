// A class-template instance keeps each member overload's own signature. Two
// same-arity overloads differ only in the parameter type, so the instance's
// recorded declaration types are the only thing that can tell them apart; when
// lowering took the first recorded type for both, the second was never emitted
// under its own symbol and a call to it lowered to nothing.
//
// Returns 42 only if the instance has both overloads and every call reaches the
// one its argument names, from an outside caller and from inside a member body.

template <typename T>
struct Picker {
    T stored;

    int choose(int value) { return value + 1; }

    int choose(double value) { return static_cast<int>(value * 2); }

    int forward_int(int value) { return choose(value); }

    int forward_double(double value) { return choose(value); }
};

int main() {
    Picker<int> picker;
    picker.stored = 0;

    if (picker.choose(41) != 42) {
        return 1;
    }
    if (picker.choose(21.0) != 42) {
        return 2;
    }
    if (picker.forward_int(41) != 42) {
        return 3;
    }
    if (picker.forward_double(21.0) != 42) {
        return 4;
    }

    // A second instance must keep its own two signatures as well.
    Picker<long> wide;
    wide.stored = 0;
    if (wide.choose(41) != 42 || wide.choose(21.0) != 42) {
        return 5;
    }
    return 42;
}
