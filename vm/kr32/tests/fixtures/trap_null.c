// A null load reached through a volatile function pointer, so the call is real
// at -O1 and the caller is on the stack when the fault is taken. The fault
// report's fixtures depend on both frames existing.
static int boom(int* p) {
    return *p;
}

int main(void) {
    int (*volatile fn)(int*) = boom;
    return fn(0);
}
