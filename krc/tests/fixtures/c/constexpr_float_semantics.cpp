/*
 * C++ constexpr functions with floating parameters and returns, and constexpr
 * double variables.
 *
 * The evaluator used to return only long long results, so a floating constexpr
 * call or a `constexpr double` in a constant expression was rejected as not an
 * integer constant expression. Parameters, locals and returns now carry the
 * target's floating width, and a constexpr variable stores its floating value.
 *
 * Expected: exit 0; no output.
 */

constexpr double half(double x) { return x / 2.0; }
constexpr float addf(float a, float b) { return a + b; }
constexpr double absd(double x) { return x < 0.0 ? -x : x; }
constexpr int scale(int n, double factor) { return (int)(n * factor); }
constexpr double choose(bool flag, double when_true, double when_false) {
    return flag ? when_true : when_false;
}

constexpr double d = 2.5;
constexpr float f = 1.25f;

constexpr double local_double(double x) {
    double y = x * 2.0;
    constexpr double k = 0.25;
    return y + k;
}

constexpr double accumulate(int n) {
    double total = 0.0;
    for (int i = 0; i < n; ++i) {
        total = total + 1.25;
    }
    return total;
}

static_assert(half(4.0) == 2.0, "double parameter and return");
static_assert(half(5.0) == 2.5, "double division");
static_assert(addf(1.5f, 2.25f) == 3.75f, "float parameters and return");
static_assert(absd(-2.5) == 2.5, "floating conditional in constexpr");
static_assert(scale(3, 2.5) == 7, "int parameter and floating parameter");
static_assert(scale(4, 1.5) == 6, "floating to int cast in constexpr");
static_assert(choose(true, 1.25, 2.5) == 1.25, "conditional true branch");
static_assert(choose(false, 1.25, 2.5) == 2.5, "conditional false branch");
static_assert(d * 2.0 == 5.0, "constexpr double variable");
static_assert(f * 2.0f == 2.5f, "constexpr float variable");
static_assert(d > 2.0 && d < 3.0, "constexpr double comparisons");
static_assert(local_double(2.0) == 4.25, "constexpr local double");
static_assert(accumulate(4) == 5.0, "floating assignment in a constexpr loop");

int main() {
    double a = half(5.0);
    float b = addf(1.25f, 2.5f);
    double c = absd(-1.5);
    int n = scale(4, 1.5);
    double e = choose(false, 1.25, 2.5);
    double ld = local_double(2.0);
    double g = accumulate(4);
    double h = d;
    float i = f;
    return (a == 2.5 && b == 3.75f && c == 1.5 && n == 6 && e == 2.5 &&
            ld == 4.25 && g == 5.0 && h == 2.5 && i == 1.25f)
               ? 0
               : 1;
}
