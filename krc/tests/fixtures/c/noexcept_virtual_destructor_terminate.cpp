// A destructor reached indirectly through its virtual destructor slot is still
// implicitly non-throwing (ADR 0068, dated amendment). `delete object` loads the
// deleting-destructor function pointer from the vtable and calls it; the throw
// inside `Derived::~Derived` must therefore terminate with the
// uncaught-exception status, 134, instead of unwinding into main's handlers.
//
// The static type's destructor is `Base::~Base`, which is implicitly non-throwing
// and cannot have a potentially-throwing override in a valid program, so the
// indirect call site carries a terminate landing pad.
//
// Expected exit status: 134. A compiler that lets the exception unwind reaches
// the typed handler and returns 71, and one that returns normally returns 9.

struct Error {
    int code;
};

struct Base {
    virtual ~Base() {}
};

struct Derived : Base {
    ~Derived() {
        Error error;
        error.code = 1;
        throw error;
    }
};

int main() {
    Base *object = new Derived();
    try {
        delete object;
    } catch (Error &error) {
        return 70 + error.code;
    } catch (...) {
        return 8;
    }
    return 9;
}
