// Copy assignment selects a user-declared `operator=` instead of copying the
// record's fields, and the implicit assignment recurses into subobjects that
// declare their own assignment operator.
//
// Scenario 1 defines the operator in the class body. Scenario 2 declares it in
// the class and defines it out of line: the out-of-line definition used to be
// invisible to the assignment path, so the record was copied field by field and
// the operator never ran. Scenario 3 assigns an object whose only user
// assignment operator belongs to a base class. Scenario 4 assigns through an
// array member, so every element's assignment operator runs. Scenario 5
// self-assigns, which must call the operator exactly once. Scenario 6 passes
// the operand by value, which travels through the ADR 0066 parameter-object
// boundary and runs the class's copy constructor once before the operator body.
//
// Returns 42 only when every call count and value is exactly right.

static int calls = 0;

struct InClass {
    int value;
    InClass() : value(0) {}
    InClass& operator=(const InClass& other) {
        ++calls;
        value = other.value + 10;
        return *this;
    }
};

struct OutOfLine {
    int value;
    OutOfLine() : value(0) {}
    OutOfLine& operator=(const OutOfLine& other);
};

OutOfLine& OutOfLine::operator=(const OutOfLine& other) {
    ++calls;
    value = other.value + 20;
    return *this;
}

struct Base {
    int base_value;
    Base() : base_value(0) {}
    Base& operator=(const Base& other) {
        ++calls;
        base_value = other.base_value + 30;
        return *this;
    }
};

struct Derived : Base {
    int derived_value;
    Derived() : derived_value(0) {}
};

struct Inner {
    int value;
    Inner() : value(0) {}
    Inner& operator=(const Inner& other) {
        ++calls;
        value = other.value + 40;
        return *this;
    }
};

struct HasMembers {
    Inner inner;
    Inner elements[2];
};

struct ByValue {
    int value;
    ByValue() : value(0) {}
    ByValue(const ByValue& other) : value(other.value + 50) { ++calls; }
    ByValue& operator=(ByValue other);
};

ByValue& ByValue::operator=(ByValue other) {
    ++calls;
    value = other.value;
    return *this;
}

int main() {
    // Scenario 1: an in-class definition, and the exact call count.
    calls = 0;
    InClass first;
    InClass second;
    first.value = 1;
    second.value = 2;
    first = second;
    if (first.value != 12 || calls != 1) {
        return 1;
    }

    // Scenario 2: the operator is defined out of line.
    calls = 0;
    OutOfLine out_first;
    OutOfLine out_second;
    out_first.value = 1;
    out_second.value = 2;
    out_first = out_second;
    if (out_first.value != 22 || calls != 1) {
        return 2;
    }

    // Scenario 3: assigning a derived object assigns the base subobject through
    // the base's own assignment operator, then copies the derived members.
    calls = 0;
    Derived derived_first;
    Derived derived_second;
    derived_first.base_value = 1;
    derived_first.derived_value = 7;
    derived_second.base_value = 2;
    derived_second.derived_value = 8;
    derived_first = derived_second;
    if (derived_first.base_value != 32 || calls != 1) {
        return 3;
    }
    if (derived_first.derived_value != 8) {
        return 4;
    }

    // Scenario 4: the implicit assignment recurses into a member and into every
    // element of an array member that declare their own operator=.
    calls = 0;
    HasMembers members_first;
    HasMembers members_second;
    members_first.inner.value = 1;
    members_first.elements[0].value = 2;
    members_first.elements[1].value = 3;
    members_second.inner.value = 10;
    members_second.elements[0].value = 20;
    members_second.elements[1].value = 30;
    members_first = members_second;
    if (calls != 3) {
        return 5;
    }
    if (members_first.inner.value != 50) {
        return 6;
    }
    if (members_first.elements[0].value != 60 ||
        members_first.elements[1].value != 70) {
        return 7;
    }

    // Scenario 5: self-assignment calls the operator once and leaves the object
    // at the value the operator computes from itself.
    calls = 0;
    InClass self;
    self.value = 5;
    self = self;
    if (calls != 1 || self.value != 15) {
        return 8;
    }

    // Scenario 6: a by-value operand is copy-constructed exactly once into the
    // parameter object (ADR 0066), the operator runs once, and the callee
    // destroys its parameter object.
    calls = 0;
    ByValue by_value_first;
    ByValue by_value_second;
    by_value_second.value = 90;
    by_value_first = by_value_second;
    if (calls != 2) {
        return 9;
    }
    if (by_value_first.value != 140 || by_value_second.value != 90) {
        return 10;
    }

    return 42;
}
