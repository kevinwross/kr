// A derived same-name function with a different signature does not override the
// base virtual it hides. Keying the slot by name alone put Derived::select(double)
// in the slot the base virtual names, so `base->select(41)` called it with an
// integer where a double belonged.
//
// Returns 42 only if the base slot still names Base::select(int) while the
// derived object's own call reaches its hiding overload.

struct Base {
    virtual int select(int value) { return value + 1; }
};

struct Derived : Base {
    int select(double value) { return static_cast<int>(value) * 2; }
};

int main() {
    Derived derived;
    Base* base = &derived;
    if (base->select(41) != 42) {
        return 1;
    }

    Derived* own = &derived;
    if (own->select(21.0) != 42) {
        return 2;
    }
    return 42;
}
