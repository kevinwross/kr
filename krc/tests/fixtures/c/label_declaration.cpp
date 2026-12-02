// A declaration is a statement in C++ ([stmt.pre]), so a class-type declaration
// may be the first statement after a label: `label: Value value;`.
//
// The parser used to treat every statement after a label as an expression
// statement, so it read the class name as a value and reported
// `expected ';' after expression statement` at the declarator. The same shape
// after a `case` label exercises the shared fix.
//
// Returns 42 only if both declarations executed and produced their values.

struct Value {
    int number;
};

int main() {
    int status = 0;

    // The labelled declaration: the jump lands before the declaration, so the
    // object is in scope and initialised on the path that reaches it.
    goto labelled;
labelled:
    Value value;
    value.number = 42;
    if (value.number != 42) {
        status = 1;
    }

    switch (status) {
    case 0:
        Value second;
        second.number = 7;
        if (second.number != 7) {
            status = 2;
        }
        break;
    default:
        status = 3;
        break;
    }

    return status == 0 ? 42 : status;
}
