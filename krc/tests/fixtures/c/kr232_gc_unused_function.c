/* One translation unit with a reachable main and an unreachable function.
   KR232 emits each function in its own `.text.<name>` section, so GC drops the
   unused function while keeping main: the row's map rejects its symbol. */
int main(void) { return 42; }

int unused_library_function(void) { return 1; }
