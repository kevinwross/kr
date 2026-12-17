// A default argument sees earlier parameters in scope: the parameter named
// like the function-pointer typedef hides that typedef, so `Fn(1)` calls
// through the parameter rather than parsing as a functional cast.
//
// Expected: exit 0; no output.

typedef int (*Fn)(int);

int add_one(int x) { return x + 1; }
int add_two(int x) { return x + 2; }

int call(Fn Fn, int y = Fn(1)) { return y; }

int main() {
    if (call(add_one) != 2) {
        return 1;
    }
    if (call(add_two) != 3) {
        return 2;
    }
    if (call(add_one, 9) != 9) {
        return 3;
    }
    return 0;
}
