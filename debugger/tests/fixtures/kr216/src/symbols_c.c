// kr216 C fixture: parameters, locals, globals, an aggregate and the three-register
// console. Symbol tests stop inside add(), outer() and main() to read the whole
// frame chain; the device tests use the console.
//
// crt0 links the C runtime calls this file uses: the fixture declares the host
// write/read traps itself and links the runtime's write trampoline plus the
// fixture-only read trampoline (src/console_read.s).
extern int __krc_write(int fd, const char *buffer, int count);
extern int __krc_read(int fd, char *buffer, int count);

struct Pair {
    int left;
    int right;
};

int g_counter = 4;
struct Pair g_pair = {10, 20};

int add(int a, int b) {
    int sum = a + b;
    return sum;
}

int outer(int start) {
    int extra = add(start, g_counter);
    // A post-call local the function never reads: the call result's home is the
    // variable's only storage, so the backend coalesces the store-only alloca
    // onto it and a debugger reads `status` there.
    int status = add(start, 1);
    return extra;
}

// A parameter the function never reads: at -O0 CIRGen still spills it to a
// `hold.argument.addr` alloca, whose only use is the store. The backend
// coalesces that alloca onto the ABI parameter home, and the debugger scenario
// reads the parameter back through that home.
int hold(int argument) {
    return 5;
}

int main(void) {
    int base = 3;
    int value = outer(base);
    hold(5);
    __krc_write(1, "AB", 2);
    char first = 0;
    char second = 0;
    __krc_read(0, &first, 1);
    __krc_read(0, &second, 1);
    if (first != 0) {
        __krc_write(1, &first, 1);
    }
    return value;
}
