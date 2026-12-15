// A KR216 word in 0xFF80..0xFFFF is spelled by the backend as its signed
// value (#-128..#-1) in `CMP Rd, #imm8`. The assembler must encode that as
// `CMP Rd, #s8` (0xC9, sign-extending) and not as `CMP Rd, #u8` (0xCA,
// zero-extending): the latter compares against 0x00..0x7F and every equality
// or unsigned ordering check against 0xFF80..0xFFFF is wrong.
//
// Each check below aims a comparison at the boundary of the signed eight-bit
// field: -128 (0xFF80), -3 (0xFFFD), -2 (0xFFFE) and -1 (0xFFFF), plus the
// positive boundary values that keep the zero-extending opcode. The negative
// equality checks are the ones that fail when the wrong opcode is chosen.
//
// Returns 42 when every check passes; otherwise the exit status names the
// failing check.

int main(void) {
    unsigned int a = 0xFFFDu;
    unsigned int b = 0xFF80u;
    unsigned int c = 0xFFFFu;
    unsigned int zero = 0x0000u;
    unsigned int high = 0x007Fu;
    int s = -3;
    int low = -128;
    int positive = 127;

    if (a != 0xFFFDu) return 1;
    if (a == 0xFFFEu) return 2;
    if (b != 0xFF80u) return 3;
    if (b == 0xFF81u) return 4;
    if (c != 0xFFFFu) return 5;
    if (c == 0xFFFEu) return 6;
    if (!(a < 0xFFFEu)) return 7;
    if (a >= 0xFFFEu) return 8;
    if (!(b < 0xFFFFu)) return 9;
    if (b >= 0xFFFFu) return 10;
    if (s != -3) return 11;
    if (low != -128) return 12;
    if (positive != 127) return 13;
    if (zero != 0) return 14;
    if (high != 127) return 15;
    return 42;
}
