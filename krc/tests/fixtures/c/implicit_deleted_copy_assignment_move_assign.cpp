// A user-declared move assignment operator makes the implicitly declared copy
// assignment operator deleted ([class.copy.assign]): `first = second` selects
// the deleted operator and is ill-formed, exactly as a user-declared move
// constructor deletes it.
//
// This fixture is registered as a diagnostic test: the compiler must reject it
// with `call to implicitly deleted assignment operator`.

struct MoveAssignOnly {
    int value;
    MoveAssignOnly() : value(0) {}
    MoveAssignOnly& operator=(MoveAssignOnly&& other) {
        value = other.value + 1;
        return *this;
    }
};

int main() {
    MoveAssignOnly first;
    MoveAssignOnly second;
    first = second;
    return 0;
}
