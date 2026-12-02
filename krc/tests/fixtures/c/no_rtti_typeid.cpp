// Built with -fno-rtti: a `typeid` expression is rejected by the front end with
// a diagnostic that names the flag, not lowered into a vtable or `_ZTI` read.
#include <typeinfo>

struct Base {
    virtual ~Base() {}
};

int main() {
    Base base;
    return typeid(base) == typeid(base) ? 0 : 1;
}
