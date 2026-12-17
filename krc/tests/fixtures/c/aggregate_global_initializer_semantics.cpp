// The main translation unit drives the C++ data-only translation unit whose
// pointer-free class/struct aggregates are constant images.

int probe_aggregate_globals_cpp();
int probe_static_aggregate_locals_cpp();

int main() {
    const int globals = probe_aggregate_globals_cpp();
    const int locals = probe_static_aggregate_locals_cpp();
    return (globals != 0 ? 1 : 0) | (locals != 0 ? 2 : 0);
}
