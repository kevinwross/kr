// Built with -fno-exceptions: a program that never throws still compiles, and
// the destructor-bearing local must not make the unit emit `.cpp_except`.
struct Guard {
    int value;

    Guard() : value(42) {}
    ~Guard() { value = 0; }
};

int main() {
    Guard guard;
    return guard.value;
}
