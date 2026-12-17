// The main translation unit drives the data-only translation unit whose
// pointer-free integer aggregates are constant images.

int probe_aggregate_globals(void);
int probe_static_aggregate_locals(void);

int main(void) {
    const int globals = probe_aggregate_globals();
    const int locals = probe_static_aggregate_locals();
    return (globals != 0 ? 1 : 0) | (locals != 0 ? 2 : 0);
}
