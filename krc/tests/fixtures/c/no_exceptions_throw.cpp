// Built with -fno-exceptions: a `throw` must be rejected by the front end with
// a diagnostic that names the flag, not lowered into exception runtime calls.
struct Failure {
    int code;
};

int main() {
    Failure failure;
    failure.code = 1;
    throw failure;
}
