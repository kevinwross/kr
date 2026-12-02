// Assignment to a class whose copy assignment operator is deleted is
// ill-formed. `a = b` must be diagnosed instead of silently copying the record's
// fields: the deleted operator is the one overload resolution selects, exactly
// as a deleted copy constructor is refused for copy-initialisation.
//
// This fixture is registered as a diagnostic test: the compiler must reject it
// with `call to deleted assignment operator`.

struct Value {
    int number;
    Value() : number(0) {}
    Value &operator=(const Value &other) = delete;
};

int main() {
    Value first;
    Value second;
    first = second;
    return 0;
}
