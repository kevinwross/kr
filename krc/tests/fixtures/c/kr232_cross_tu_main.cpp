// An exception caught in a different translation unit (ADR 0065 §Tests): the
// throwing function lives in kr232_cross_tu_throw.cpp, so the catch has to match
// a typeinfo defined in the other unit. Returns the thrown value when the
// handler observes it.
struct CrossError {
    int code;
};

void throw_across_units(int code);

int main() {
    int caught = 0;
    try {
        throw_across_units(37);
    } catch (CrossError& error) {
        caught = error.code;
    }
    return caught;
}
