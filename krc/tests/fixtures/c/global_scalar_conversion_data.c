// The data half of global_scalar_conversion.c. This translation unit defines no
// `main`, so no global initialiser here is ever run: the values the probes read
// must already be in the object's data section, converted at compile time. A zero
// fill reads back as zero and every probe answers nonzero.

int other_double_to_int = 1.5;
int other_negative_double = -2.75;
char other_char_from_double = 65.9;
char other_char_from_big_integer = 300;
short other_short_from_double = 1.9;
long other_long_from_double = -3.75;
double other_int_to_double = -7;
float other_double_to_float = 2.5;

int probe_other_unit(void) {
    int status = 0;
    if (other_double_to_int != 1) {
        status |= 1;
    }
    if (other_negative_double != -2) {
        status |= 2;
    }
    if (other_char_from_double != 65) {
        status |= 4;
    }
    if (other_char_from_big_integer != 44) {
        status |= 8;
    }
    if (other_short_from_double != 1) {
        status |= 16;
    }
    if ((int)other_long_from_double != -3) {
        status |= 32;
    }
    if (other_int_to_double != -7.0) {
        status |= 64;
    }
    if ((int)other_double_to_float != 2) {
        status |= 128;
    }
    return status;
}
