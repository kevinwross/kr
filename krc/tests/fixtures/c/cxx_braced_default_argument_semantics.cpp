// A braced default argument is list-initialisation of the parameter. It is
// evaluated at the call site for free functions, member functions and
// constructors, including nested aggregates and scalar braced defaults.
//
// Expected: exit 0; no output.

struct Pair {
    int x;
    int y;
};

struct Nested {
    Pair pair;
    int tail;
};

int sum_pair(Pair p = {3, 4}) { return p.x * 10 + p.y; }

int sum_nested(Nested n = {{7, 8}, 9}) {
    return n.pair.x * 100 + n.pair.y * 10 + n.tail;
}

int scalar_default(int x = {12}) { return x; }

int ref_default(const Pair& p = {11, 12}) { return p.x * 10 + p.y; }

struct Holder {
    int bias;
    int get(Pair p = {1, 2}) const { return bias + p.x * 10 + p.y; }
};

struct FromPair {
    int x;
    int y;
    FromPair(Pair p = {5, 6}) : x(p.x), y(p.y) {}
};

struct NeedsPair {
    int value;
    NeedsPair(Pair p = {2, 3}) : value(p.x * 100 + p.y) {}
};

int main() {
    if (sum_pair() != 34) return 1;
    if (sum_pair({9, 8}) != 98) return 2;
    if (sum_nested() != 789) return 3;
    if (scalar_default() != 12) return 4;
    if (ref_default() != 122) return 5;

    Holder holder;
    holder.bias = 5;
    if (holder.get() != 17) return 6;
    if (holder.get({4, 6}) != 51) return 7;

    FromPair pair;
    if (pair.x != 5 || pair.y != 6) return 8;
    NeedsPair needs;
    if (needs.value != 203) return 9;
    return 0;
}
