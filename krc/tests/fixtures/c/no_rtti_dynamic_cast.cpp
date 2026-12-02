// Built with -fno-rtti: a `dynamic_cast` is rejected by the front end with a
// diagnostic that names the flag, not lowered into a call to the runtime helper.
struct Base {
    virtual ~Base() {}
};

struct Derived : Base {};

int main() {
    Derived derived;
    Base* pointer = &derived;
    return dynamic_cast<Derived*>(pointer) != nullptr ? 0 : 1;
}
