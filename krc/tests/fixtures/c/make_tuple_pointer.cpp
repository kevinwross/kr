#include <tuple>

// A pack whose element is a pointer. This shape used to be rejected with
// `IR verifier: function 'main': store type does not match its pointer` because the
// template-id parser dropped the pointer indirection (`int*` became `int`). The
// parser now keeps pointer arguments, so this is an executed regression: it exits
// 42 once `make_tuple`, tuple access and pointer element typing agree.
int main() {
    int value = 41;
    int* p = &value;
    std::tuple<int*, int> t = std::make_tuple(p, 1);
    if (std::tuple_size(t) != 2) { return 1; }
    if (std::tuple_head(std::tuple_tail(t)) != 1) { return 2; }

    int* head = std::tuple_head(t);
    if (head == nullptr) { return 3; }
    if (*head != 41) { return 4; }
    if (p != head) { return 5; }
    return 42;
}
