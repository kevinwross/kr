/*
 * G-261 array-lifetime residuals: guard-aware static-local registration,
 * strict reverse construction-order destruction, and nested record arrays.
 *
 * The observed transcript is:
 *   C1 C2 C3 C4 C5
 *   MAIN
 *   C6 C7 C8 C9 D9 D8 D7 D6
 *   C10 C11 C12 C13
 *   EXIT
 *   A4 A3 A2 A1 D13 D12 D11 D10 D5 D4 D3 D2 D1
 * when every check succeeds. Constructors print C<id>, destructors print
 * D<id>; the destructor-only nested data image prints its stored values A.
 * The never-executed static locals must print nothing, and the second calls
 * through the guards must not construct or register again.
 */

#include <stdio.h>

int trigger = 0;
int next_id = 0;

struct Tracked {
    int id;
    Tracked() : id(++next_id) { printf("C%d ", id); }
    ~Tracked() { printf("D%d ", id); }
};

struct Agg {
    int value;
    ~Agg() { printf("A%d ", value); }
};

/* Declared in mixed single/array form; strict reverse order destroys these in
 * the reverse of their construction sequence. */
Tracked g_single_first;
Tracked g_array_three[3];
Tracked g_single_last;

void local_order() {
    Tracked locals[4];
    (void)locals;
}

void never_run() {
    if (trigger) {
        static Tracked missed;
        static Tracked missed_array[2];
        static Agg missed_image[2][2] = {{{9}, {8}}, {{7}, {6}}};
        (void)missed;
        (void)missed_array;
        (void)missed_image;
    }
}

void static_order_b() {
    static Tracked b;
    static Tracked barr[2];
    (void)b;
    (void)barr;
}

void static_order_a() {
    static Tracked a;
    (void)a;
}

int static_image() {
    static Agg image[2][2] = {{{1}, {2}}, {{3}, {4}}};
    if (image[0][0].value != 1 || image[0][1].value != 2 ||
        image[1][0].value != 3 || image[1][1].value != 4) {
        return -1;
    }
    return image[1][1].value;
}

int main() {
    printf("\nMAIN\n");
    local_order();
    printf("\n");
    never_run();
    static_order_b();
    static_order_a();
    static_order_b();
    static_order_a();
    int errors = 0;
    if (static_image() != 4) errors |= 1;
    printf("\nEXIT\n");
    return errors;
}
