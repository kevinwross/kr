// Pointer identity in constant expressions, stricter scalar functional casts,
// and statement-leading `void(...)`.
//
// Distinct non-null addresses compare unequal; the same literal or object
// compares equal. A scalar functional cast rejects a pointer unless the target
// is bool; integer- and string-to-pointer functional casts remain valid.
// `void(x);` at statement start is an expression, not a declaration.
//
// Expected: exit 0; no output.

static int first = 1;
static int second = 2;

typedef int* P;

static_assert("abc" == "abc", "same string literal");
static_assert("abc" != "def", "distinct string literals");
static_assert(&first == &first, "same object");
static_assert(&first != &second, "distinct objects");
static_assert(&"abc"[0] == "abc", "string element address");
static_assert((int*)5 == (int*)5, "same integer pointer");
static_assert((int*)5 != (int*)6, "distinct integer pointers");
static_assert(P(5) != nullptr, "functional integer-to-pointer cast");
static_assert(P("x") != nullptr, "functional string-to-pointer cast");
static_assert(bool("abc"), "bool accepts a pointer");

void (*void_function_pointer)(int);

int main() {
    int x = 0;
    void(x = 3);
    void();
    void(x = 4), 0;
    int* null_pointer = 0;
    bool truth = bool(null_pointer);
    P pointer = P(5);
    if (x != 4 || truth || pointer == nullptr) {
        return 1;
    }
    return 0;
}
