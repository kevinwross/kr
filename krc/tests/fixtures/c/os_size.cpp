// The C++ size-tier fixture: the same two shapes as os_size.c, with a class in
// the program so the C++ front end's output is measured too. The helpers are
// `static`, so they have internal linkage and the inliner may consider them.
static int add_one(int value) { return value + 1; }

static int sum3(int a, int b, int c) { return a + b + c; }

class Counter {
public:
    Counter() : value_(0) {}
    void bump() { ++value_; }
    int value() const { return value_; }

private:
    int value_;
};

int main() {
    Counter counter;
    counter.bump();
    counter.bump();
    counter.bump();
    if (counter.value() != 3) {
        return 1;
    }
    if (add_one(1) != 2) {
        return 2;
    }
    if (add_one(2) != 3) {
        return 3;
    }
    if (add_one(3) != 4) {
        return 4;
    }
    if (sum3(counter.value(), 2, 3) != 8) {
        return 5;
    }
    if (sum3(4, 5, 6) != 15) {
        return 6;
    }
    return 0;
}
