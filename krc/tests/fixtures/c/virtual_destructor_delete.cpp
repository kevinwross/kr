// Deleting through a virtual destructor must dispatch to the derived class's
// destructor, and the derived body must run before the base body, exactly once.
//
// `delete object` loads the destructor from the object's vtable slot. The slot
// names the derived class's member destructor, which calls the derived body and
// then the base body; the compile step for a derived class that declares its own
// destructor used to emit a second, empty `Derived_dtor` definition as well, and
// a target that keeps the last weak definition ran that clone instead.
//
// Expected exit status: 42. The derived body must run once before the base body;
// a compiler that never reaches it leaves the counters at zero and returns 1.
//
// A KR32 image returns 42 as well; this fixture is shared so the two targets
// exercise one program.

static int derived_destroys = 0;
static int base_after_derived = 0;

struct Base {
    virtual ~Base() {
        if (derived_destroys != 0) {
            base_after_derived = 1;
        }
    }
};

struct Derived : Base {
    ~Derived() override { derived_destroys = derived_destroys + 1; }
};

int main() {
    Base *object = new Derived();
    delete object;
    return (derived_destroys == 1 && base_after_derived == 1) ? 42 : 1;
}
