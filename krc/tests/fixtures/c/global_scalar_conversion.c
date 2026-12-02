// A file-scope scalar object initialised with an arithmetic constant of a
// different type holds the converted value, not a zero fill: C11 6.3.1.4 defines
// a floating-to-integer conversion as truncation toward zero, and C11 6.3.1.3
// defines an integer conversion as taking the low bits of the target type.
//
// The probes live in the second translation unit, global_scalar_conversion_data.c.
// It defines no `main`, so nothing in it runs a global initialiser: every value
// read through it can only have come from the object's data section. A zero fill,
// or a store that only the `main` translation unit would run, fails there.
//
// The checks compare the converted values directly. Returns 42 only when every
// file-scope and cross-unit check passes.

int probe_other_unit(void);

int here_double_to_int = 1.5;
int here_negative_double = -2.75;
char here_char_from_double = 65.9;
char here_char_from_big_integer = 300;
short here_short_from_double = 1.9;
long here_long_from_double = -3.75;
double here_int_to_double = -7;
float here_double_to_float = 2.5;

int main(void) {
    int status = 0;
    if (here_double_to_int != 1) {
        status |= 1;
    }
    if (here_negative_double != -2) {
        status |= 2;
    }
    if (here_char_from_double != 65) {
        status |= 4;
    }
    if (here_char_from_big_integer != 44) {
        status |= 8;
    }
    if (here_short_from_double != 1) {
        status |= 16;
    }
    if ((int)here_long_from_double != -3) {
        status |= 32;
    }
    if (here_int_to_double != -7.0) {
        status |= 64;
    }
    if ((int)here_double_to_float != 2) {
        status |= 128;
    }
    status |= probe_other_unit();
    return status == 0 ? 42 : status;
}
