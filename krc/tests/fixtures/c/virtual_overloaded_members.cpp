// A vtable slot is keyed by the member's name *and* signature. Two virtual
// overloads of one name are two slots; keying by name alone collapsed them into
// one null slot, and a call through a base pointer jumped to address zero.
//
// Returns 42 only if each overload dispatches through its own slot.

struct Dispatch {
    virtual int select(int value) { return value + 1; }

    virtual int select(double value) { return static_cast<int>(value * 2); }
};

int main() {
    Dispatch object;
    Dispatch* pointer = &object;

    if (pointer->select(41) != 42) {
        return 1;
    }
    if (pointer->select(21.0) != 42) {
        return 2;
    }
    return 42;
}
