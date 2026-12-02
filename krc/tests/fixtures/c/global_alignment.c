/*
 * A global's address is its alignment. The C model requires a `double` object
 * to sit on an eight-byte boundary, and the interior one must stay aligned after
 * a `char` global before it. Returns 42 only when both doubles are aligned at
 * run time, which a link-only test cannot see: the addresses exist in the data
 * section, and a fixed `.align 4` plus a section base that is not eight-aligned
 * both show up as a low-bit test returning non-zero.
 */
char alignment_before = 7;
double alignment_first = 2.5;
char alignment_between = 9;
double alignment_second = 3.5;

int main(void) {
    unsigned long first = (unsigned long)&alignment_first;
    unsigned long second = (unsigned long)&alignment_second;
    if ((first & 7) != 0) {
        return 1;
    }
    if ((second & 7) != 0) {
        return 2;
    }
    if (alignment_before != 7) {
        return 3;
    }
    if (alignment_between != 9) {
        return 4;
    }
    return 42;
}
