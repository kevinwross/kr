// Copy assignment of std::atomic is deleted: `second = first` selects the
// deleted copy assignment operator, not the value assignment from T, because
// the argument's own type matches the copy assignment exactly. Code generation
// reports the deleted operator, so the check compiles to an object.

#include <atomic>

int main() {
    std::atomic<int> first(5);
    std::atomic<int> second(7);
    second = first;
    return second.load();
}
