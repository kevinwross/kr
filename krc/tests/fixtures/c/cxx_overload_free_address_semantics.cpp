// G-255 free-function overload addresses: overload sets of ordinary and
// constexpr free functions resolve `&name` against the target function-pointer
// type, runtime calls still select by conversion rank, and a target-mismatched
// address is rejected by Sema rather than silently naming the first overload.
//
// Expected: exit 0; no output.

int pick(int x) { return x + 1; }
double pick(double x) { return x + 0.5; }

constexpr int choose(int x) { return x * 2; }
constexpr double choose(double x) { return x + 0.25; }

int apply_i(int (*fn)(int), int x) { return fn(x); }
double apply_d(double (*fn)(double), double x) { return fn(x); }

int main() {
    int (*pi)(int) = &pick;
    double (*pd)(double) = &pick;
    if (pi(1) != 2 || pd(2.0) != 2.5) return 1;
    if (apply_i(&pick, 3) != 4 || apply_d(&pick, 2.0) != 2.5) return 2;
    if (pick(4) != 5 || pick(4.0) != 4.5) return 3;

    int (*ci)(int) = &choose;
    double (*cd)(double) = &choose;
    if (ci(5) != 10 || cd(2.0) != 2.25) return 4;
    if (apply_i(&choose, 6) != 12) return 5;
    if (apply_d(&choose, 1.5) != 1.75) return 6;
    if (choose(3) != 6 || choose(3.0) != 3.25) return 7;
    return 0;
}
