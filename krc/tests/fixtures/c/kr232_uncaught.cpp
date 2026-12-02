// An exception no frame catches terminates the program on KR232 (ADR 0065,
// Q4-A): the walk reaches a zero frame pointer and exits with status 134, the
// value KR32 uses. Nothing returns from throw_it.
struct Error {
    int code;
};

static void throw_it(void) {
    Error error;
    error.code = 1;
    throw error;
}

int main() {
    throw_it();
    return 0;
}
