// Runtime address-of-function expressions.
//
// `static_assert(bool(&function))` and a bare function identifier (function
// decay) already worked, but `&function` in executed code failed with
// "identifier 'function' has no address": emit_unary handed the function
// identifier to emit_lvalue, which only produces object addresses. `&f` now
// resolves through the same function-address path as `f`, so functional casts
// (`Fn(&add)`), function-pointer variables (`Fn g = &other`), direct calls
// (`(&global_function)(10)`) and truth tests (`bool(&global_function)`) work on
// all three targets. A file-scope pointer initializer (`Fn global_fn = &add`)
// was already a constant address image and is checked too.
//
// Expected transcript: fnaddr 2 3 2 13 1 6
// A failure makes main return 1.

#include <stdio.h>

typedef int (*Fn)(int);

static int add(int x) { return x + 1; }
static int other(int x) { return x + 2; }
static int global_function(int x) { return x + 3; }

Fn global_fn = &add;

static int apply(Fn fn, int value) { return fn(value); }

int main() {
    Fn f = Fn(&add);
    Fn g = &other;
    Fn h = global_fn;
    int direct = (&global_function)(10);
    int truth = bool(&global_function) ? 1 : 0;
    printf("fnaddr %d %d %d %d %d %d\n", f(1), g(1), h(1), direct, truth,
           apply(&add, 5));
    if (f(1) != 2 || g(1) != 3 || h(1) != 2 || direct != 13 || truth != 1 ||
        apply(&add, 5) != 6) {
        return 1;
    }
    return 0;
}
