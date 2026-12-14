// A non-trivially-copyable record is not an atomic value type: std::atomic
// requires a trivially copyable value, and here the record declares a
// destructor. Instantiating std::atomic<Owned> in a function body reaches the
// atomic builtins, which reject the non-trivial member; the failed
// instantiation is also the G-224 leak path (its tag lives in a function scope
// and its record must not keep its Type/RecordInfo graph alive).

#include <atomic>

struct Owned {
    int value;
    ~Owned() {}
};

int use() {
    std::atomic<Owned> *pointer = 0;
    return pointer == 0 ? 0 : 1;
}
