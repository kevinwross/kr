// `gc_init_array.s` puts gc_ctor in `.init_array` and gc_fini in `.fini_array`;
// the arrays are the only references to either function. Startup reaches the
// arrays through the synthetic `__init_array_start/end` bounds, so a linker
// that does not root the arrays drops them: main sees the zeroed marker and
// returns 1, and the destructor never runs. With the arrays rooted, the
// constructor sets the marker (main returns 0) and the destructor exits 7.
void __krc_exit(int status);

int gc_marker;

void gc_ctor(void) { gc_marker = 42; }

void gc_fini(void) { __krc_exit(7); }

int main(void) { return gc_marker == 42 ? 0 : 1; }
