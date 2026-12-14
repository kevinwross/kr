// Copy construction of std::atomic is deleted: `std::atomic<int> second(first)`
// selects the deleted copy constructor, not the value constructor, because the
// argument's own type is an exact match for the copy. The front end reports the
// deleted constructor instead of copying the atomic object non-atomically.

#include <atomic>

int main() {
    std::atomic<int> first(5);
    std::atomic<int> second(first);
    return second.load();
}
