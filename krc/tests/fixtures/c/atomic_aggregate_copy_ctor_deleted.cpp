// Copy construction of std::atomic<Pair> is deleted for an aggregate value
// type too: the aggregate primary declares the copy constructor deleted, and
// the copy is selected over the value constructor by exact type match.

#include <atomic>

struct Pair {
    int first;
    int second;
};

int main() {
    Pair pair;
    pair.first = 1;
    pair.second = 2;
    std::atomic<Pair> first(pair);
    std::atomic<Pair> second(first);
    Pair loaded = second.load();
    return loaded.first;
}
