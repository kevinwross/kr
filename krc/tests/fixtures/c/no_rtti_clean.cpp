// Built with -fno-rtti: virtual dispatch does not need type information, so a
// polymorphic program that never names `typeid` or `dynamic_cast` still compiles
// and its vtable keeps the reserved RTTI word at its documented offset -- the
// word is cleared, not removed.
struct Shape {
    virtual ~Shape() {}
    virtual int area() const { return 0; }
};

struct Square : Shape {
    int area() const override { return 42; }
};

int main() {
    Square square;
    Shape* shape = &square;
    return shape->area();
}
