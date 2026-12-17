// Overloaded constexpr free functions: integer, floating and two-argument
// overloads resolve by conversion rank both in constant expressions and in
// runtime calls. The first signature keeps its source symbol; later
// signatures are emitted under distinct link names selected by Sema.
//
// Expected: exit 0; no output.

constexpr int pick(int x) { return x; }
constexpr double pick(double x) { return x + 0.5; }
constexpr int pick(int x, int y) { return x + y; }

constexpr double choose(int x) { return x; }
constexpr int choose(double x) { return 7; }

static_assert(pick(2) == 2, "int overload");
static_assert(pick(2.0) == 2.5, "double overload");
static_assert(pick(2, 3) == 5, "two-argument overload");
static_assert(choose(1) == 1, "int argument selects the double-returning overload");
static_assert(choose(1.0) == 7, "double argument selects the int-returning overload");

int runtime_calls() {
    return pick(4) + pick(2, 3) + (pick(2.0) == 2.5 ? 0 : 1) +
           (choose(5) == 5.0 ? 0 : 2) + (choose(5.0) == 7 ? 0 : 4);
}

int main() { return runtime_calls() == 9 ? 0 : 1; }
