// A floating-point global's value lives in the object's data section: the
// compiler emits the IEEE bit pattern for the target width, so a translation
// unit that never runs a global initialiser still reads the right value.
//
// The probes live in the second translation unit,
// global_float_initializer_data.c. It defines no `main`, so nothing in it is
// written by a run-time initialiser: every value read through it can only have
// come from the object's data. A zero fill, or a store that only the `main`
// translation unit would run, fails here.
//
// The checks cast to int and return the result, which is the same observable a
// caller has: `(int)4.5` is 4 when the object holds 4.5 and 0 when it holds
// zero. Returns 42 only when every scalar, array and aggregate check passes.

int probe_other_unit(void);
int probe_static_locals(void);

double here_double = 4.5;
float here_float = -2.5f;
double here_negative = -3.75;
float here_zero = 0.0f;
double here_from_int = 7;
static const double here_const = -6.25;

struct HerePair {
    float a;
    double b;
};

struct HerePair here_pair = { 2.5f, 4.5 };
struct HerePair here_pairs[2] = { { 1.5f, 2.25 }, { -4.5f, -8.5 } };
float here_array[3] = { 1.5f, -2.5f, 4.5f };

int main(void) {
    int status = 0;
    if ((int)here_double != 4) {
        status |= 1;
    }
    if ((int)here_float != -2) {
        status |= 2;
    }
    if ((int)here_negative != -3) {
        status |= 4;
    }
    if (here_zero != 0.0f) {
        status |= 8;
    }
    if ((int)here_from_int != 7) {
        status |= 16;
    }
    if ((int)here_const != -6) {
        status |= 32;
    }
    if ((int)here_pair.a != 2) {
        status |= 64;
    }
    if ((int)here_pair.b != 4) {
        status |= 128;
    }
    if ((int)here_pairs[0].b != 2) {
        status |= 256;
    }
    if ((int)here_pairs[1].a != -4) {
        status |= 512;
    }
    if ((int)here_array[1] != -2) {
        status |= 1024;
    }
    status |= probe_other_unit();
    status |= probe_static_locals();
    return status == 0 ? 42 : status;
}
