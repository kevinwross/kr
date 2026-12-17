/*
 * Non-atomic prefix/postfix ++ and -- on floating lvalues.
 *
 * C and C++ define ++f / --f as f += 1 / f -= 1; the operation stays in the
 * operand's floating type. A floating increment must therefore use an FAdd/FSub
 * with a floating 1.0 constant (the previous shared integer path emitted an
 * integer constant of floating type and failed the IR verifier).
 *
 * Expected transcript: floatinc 3 7 7
 * A failure prints FAIL <id> and makes main return nonzero.
 */

#include <stdio.h>

static int failures;
static void check(int condition, int id) {
    if (condition == 0) {
        failures++;
        printf("FAIL %d\n", id);
    }
}
#define CHECK(expression, id) check((expression), (id))

struct Holder {
    float value;
};

int main(void) {
    float f = 1.5f;
    float old = f++;
    CHECK(old == 1.5f, 1);
    CHECK(f == 2.5f, 2);
    float pre = ++f;
    CHECK(pre == 3.5f, 3);
    CHECK(f == 3.5f, 4);
    old = f--;
    CHECK(old == 3.5f, 5);
    CHECK(f == 2.5f, 6);
    pre = --f;
    CHECK(pre == 1.5f, 7);
    CHECK(f == 1.5f, 8);

    /* The old/new value participates in surrounding arithmetic. */
    f = 1.5f;
    float post_sum = f++ + 1.0f;
    CHECK(post_sum == 2.5f, 9);
    CHECK(f == 2.5f, 10);
    float pre_product = ++f * 2.0f;
    CHECK(pre_product == 7.0f, 11);
    CHECK(f == 3.5f, 12);

    /* Negative values and zero cross normally; there is no integer wrap. */
    float neg = -0.5f;
    old = neg++;
    CHECK(old == -0.5f, 13);
    CHECK(neg == 0.5f, 14);
    pre = --neg;
    CHECK(pre == -0.5f, 15);
    CHECK(neg == -0.5f, 16);
    float zero = 0.0f;
    old = zero--;
    CHECK(old == 0.0f, 17);
    CHECK(zero == -1.0f, 18);

    /* Double follows the same rules and returns a double. */
    double d = 10.25;
    double dold = d++;
    CHECK(dold == 10.25, 19);
    CHECK(d == 11.25, 20);
    double dpre = ++d;
    CHECK(dpre == 12.25, 21);
    CHECK(d == 12.25, 22);
    dold = d--;
    CHECK(dold == 12.25, 23);
    CHECK(d == 11.25, 24);
    dpre = --d;
    CHECK(dpre == 10.25, 25);
    CHECK(d == 10.25, 26);

    /* Non-exact decimal values round exactly as f + 1.0 / d + 1.0 do. */
    float decimal = 0.1f;
    decimal++;
    CHECK(decimal == (float)(0.1f + 1.0f), 27);
    double ddecimal = 0.1;
    ddecimal++;
    CHECK(ddecimal == 0.1 + 1.0, 28);

    /* Volatile, member and pointer lvalues take the same path. */
    volatile float vf = 2.5f;
    old = vf++;
    CHECK(old == 2.5f, 29);
    CHECK(vf == 3.5f, 30);
    pre = --vf;
    CHECK(pre == 2.5f, 31);
    CHECK(vf == 2.5f, 32);

    struct Holder holder;
    holder.value = 4.5f;
    old = holder.value++;
    CHECK(old == 4.5f, 33);
    CHECK(holder.value == 5.5f, 34);

    float pointed = 6.5f;
    float* pointer = &pointed;
    pre = ++*pointer;
    CHECK(pre == 7.5f, 35);
    CHECK(pointed == 7.5f, 36);

    float summary = 1.5f;
    float summary_old = summary++;
    float summary_pre = ++summary;
    double summary_double = 2.5;
    double summary_dpre = ++summary_double;
    printf("floatinc %d %d %d\n", (int)(summary_old * 2.0f),
           (int)(summary_pre * 2.0f), (int)(summary_dpre * 2.0));
    return failures == 0 ? 0 : 1;
}
