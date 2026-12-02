// A binary or unary member operator is selected by argument conversion like any
// other member. Name-only lookup found no entry for an overload set, so `a + b`
// fell through to arithmetic on the record and the IR verifier rejected it, or
// silently took the first declaration.
//
// Returns 42 only if each expression reaches the overload its operand names,
// including the const receiver and the unary form.

struct Number {
    int value;

    Number() : value(0) {}

    Number(int start) : value(start) {}

    Number operator+(const Number& other) const {
        return Number(value + other.value);
    }

    Number operator+(int other) const { return Number(value + other + 100); }

    bool operator==(const Number& other) const { return value == other.value; }

    bool operator==(int other) const { return value == other; }

    int operator-() const { return -value; }
};

int main() {
    Number first(20);
    Number second(22);

    if ((first + second).value != 42) {
        return 1;
    }
    if ((first + 1).value != 121) {
        return 2;
    }
    if (first == second) {
        return 3;
    }
    if (!(first == 20)) {
        return 4;
    }
    if (-first != -20) {
        return 5;
    }

    const Number frozen(42);
    if ((frozen + second).value != 64) {
        return 6;
    }
    return 42;
}
