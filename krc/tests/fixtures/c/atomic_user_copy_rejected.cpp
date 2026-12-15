// A user-provided copy constructor makes a record non-trivially copyable, so
// std::atomic<UserCopy> is rejected when the atomic builtins see the record
// value type. (A deleted copy constructor or a converting constructor from
// another type is not user-provided and leaves the implicit copy operations
// trivial; G-222's trivially-copyable check in Sema follows that rule.)

#include <atomic>

struct UserCopy {
    int value;
    UserCopy() : value(0) {}
    UserCopy(const UserCopy&) : value(0) {}
};

int use() {
    std::atomic<UserCopy> *pointer = 0;
    return pointer == 0 ? 0 : 1;
}
