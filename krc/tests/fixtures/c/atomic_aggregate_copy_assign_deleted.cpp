// Copy assignment of std::atomic<Pair> is deleted for the aggregate primary as
// well: `second = first` selects the deleted copy assignment operator over the
// value assignment from Pair. Code generation reports the deleted operator.

#include <atomic>

struct Pair {
    int first;
    int second;
};

int main() {
    std::atomic<Pair> first;
    std::atomic<Pair> second;
    second = first;
    Pair loaded = second.load();
    return loaded.first;
}
