/* One translation unit with a reachable main and an unreachable function, each
   with a recorded local. KR232 and KR216 emit each function in its own
   `.text.<name>` section, so GC drops the unused function and its V/W debug
   records while keeping main's; the no-GC control retains both. */
int main(void) {
    int visible = 42;
    return visible;
}

int unused_library_function(void) {
    int hidden = 1;
    return hidden;
}
