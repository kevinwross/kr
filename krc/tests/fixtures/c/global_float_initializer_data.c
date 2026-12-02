// The data half of global_float_initializer.c. This translation unit defines no
// `main`, so no global or block-scope static initialiser here is ever run: the
// values the probes read must already be in the object's data section, with the
// target's IEEE bit pattern. A zero fill, or a store that only the `main`
// translation unit would execute, reads back as zero and the probe answers
// nonzero.
//
// `float` is binary32 on KR32 and KR216 and binary64 on KR232, so the fixture
// asserts the value after conversion to int rather than a fixed width.

double other_double = 4.5;
float other_float = -2.5f;
double other_negative = -3.75;
float other_zero = 0.0f;
double other_from_int = 7;
static const double other_const = -6.25;

struct OtherPair {
    float a;
    double b;
};

struct OtherPair other_pair = { 2.5f, 4.5 };
struct OtherPair other_pairs[2] = { { 1.5f, 2.25 }, { -4.5f, -8.5 } };
float other_array[3] = { 1.5f, -2.5f, 4.5f };

int probe_other_unit(void) {
    int status = 0;
    if ((int)other_double != 4) {
        status |= 1;
    }
    if ((int)other_float != -2) {
        status |= 2;
    }
    if ((int)other_negative != -3) {
        status |= 4;
    }
    if (other_zero != 0.0f) {
        status |= 8;
    }
    if ((int)other_from_int != 7) {
        status |= 16;
    }
    if ((int)other_const != -6) {
        status |= 32;
    }
    if ((int)other_pair.a != 2) {
        status |= 64;
    }
    if ((int)other_pair.b != 4) {
        status |= 128;
    }
    if ((int)other_pairs[0].b != 2) {
        status |= 256;
    }
    if ((int)other_pairs[1].a != -4) {
        status |= 512;
    }
    if ((int)other_array[1] != -2) {
        status |= 1024;
    }
    return status;
}

// Block-scope statics take the same byte-image path as file-scope objects: a
// constant floating initialiser is data, not a guarded run-time store.
int probe_static_locals(void) {
    static double local_double = 4.5;
    static float local_float = -2.5f;
    static float local_array[2] = { 1.5f, 2.5f };
    static struct OtherPair local_pair = { 3.5f, 4.5 };
    int status = 0;
    if ((int)local_double != 4) {
        status |= 1;
    }
    if ((int)local_float != -2) {
        status |= 2;
    }
    if ((int)local_array[1] != 2) {
        status |= 4;
    }
    if ((int)local_pair.b != 4) {
        status |= 8;
    }
    return status;
}
