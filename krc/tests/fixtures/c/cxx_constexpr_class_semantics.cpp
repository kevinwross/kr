// constexpr class construction, methods and objects: member-initializer
// constructors, constructor bodies, methods calling other methods, field
// access on temporaries, aggregate value-initialisation, default member
// initializers, and local constexpr objects.
//
// Expected: exit 0; no output.

struct P {
    int x;
    int y;
    constexpr P(int a, int b) : x(a), y(b) {}
    constexpr P() : x(3), y(4) {}
    constexpr int sum() const {
        int total = x + y;
        return total;
    }
    constexpr int scaled(int k) const { return k * sum(); }
    constexpr int magnitude() const {
        if (x < 0) {
            return -x;
        }
        return x;
    }
    constexpr P twice() const { return P(x * 2, y * 2); }
};

struct Delegate {
    int x;
    constexpr Delegate(int a) : x(a) {}
    constexpr Delegate() : Delegate(7) {}
};

struct FromBody {
    int x;
    constexpr FromBody(int a) { x = a * 2; }
};

struct Aggregate {
    int x;
    int y;
};

struct WithDefault {
    int x = 5;
    int y;
};

constexpr P p(1, 2);
constexpr P q = P(5, 6);

constexpr int local_sum() {
    P local(4, 5);
    return local.sum();
}

static_assert(p.sum() == 3, "constexpr object method");
static_assert(q.sum() == 11, "constexpr object from a temporary");
static_assert(P().sum() == 7, "default constructor");
static_assert(P(2, 3).scaled(4) == 20, "method calling a method");
static_assert(P(-4, 0).magnitude() == 4, "conditional method");
static_assert(P(1, 2).x == 1, "field access on a temporary");
static_assert(FromBody(3).x == 6, "constructor body assignment");
static_assert(P(2, 3).twice().x == 4, "method returning a record");
static_assert(Delegate().x == 7, "delegating constructor");
static_assert(Aggregate().x == 0, "aggregate value-initialisation");
static_assert(Aggregate().y == 0, "aggregate second field");
static_assert(WithDefault().x == 5, "default member initializer");
static_assert(WithDefault().y == 0, "default member initializer tail");
static_assert(local_sum() == 9, "local constexpr object");

int main() {
    P runtime(7, 8);
    P copy = P(2, 3);
    constexpr P compile_time(9, 10);
    FromBody body(4);
    if (runtime.sum() != 15 || copy.sum() != 5 || compile_time.sum() != 19 ||
        p.sum() != 3 || q.sum() != 11 || body.x != 8 ||
        P(2, 3).scaled(4) != 20) {
        return 1;
    }
    return 0;
}
