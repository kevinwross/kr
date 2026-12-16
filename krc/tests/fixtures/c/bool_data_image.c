/*
 * _Bool storage and constant data images across the KR machines.
 *
 * i1 is a one-byte storage type, as every backend already stores a bool, so a
 * constant bool scalar, array, record, union or mixed float/bool aggregate is
 * an ordinary byte image: its initial state lives in the object's data section,
 * its elements and fields are one byte apart, and a bool byte is the C truth
 * value (0 or 1), never the low bit of the untruncated source. The objects
 * below are initialised at compile time in this translation unit and in
 * bool_data_image_data.c, which does not define main: its objects can only be
 * initialised correctly from their data images.
 *
 * A failure prints FAIL <check> and makes main return nonzero.
 */

#include <stdio.h>

static int failures;
static int next_check;
static void check(int condition, int id) {
    if (condition == 0) {
        failures++;
        printf("FAIL %d\n", id);
    }
}
#define CHECK(expression) check((expression), ++next_check)

struct DataPair {
    _Bool first;
    _Bool second;
    unsigned char tail;
};

struct DataMixed {
    double value;
    _Bool flag;
    unsigned char tail;
};

struct DataDes {
    _Bool flag;
    double value;
    unsigned char tail;
};

struct FloatFirst {
    float value;
    _Bool flag;
};

union DataUnion {
    _Bool b;
    unsigned char bytes[4];
};

union IntUnion {
    _Bool b;
    long i;
};

union FloatUnion {
    _Bool b;
    double d;
};

/* Objects defined in bool_data_image_data.c, a translation unit without main. */
extern _Bool data_bool_array[6];
extern struct DataPair data_bool_pair;
extern struct DataMixed data_mixed;
extern union DataUnion data_union;
extern struct DataDes data_designated;
extern _Bool data_designated_array[5];
extern _Bool data_adj_flags[3];
extern unsigned char data_adj_flags_neighbor;
extern struct DataPair data_adj_pair;
extern unsigned char data_adj_pair_neighbor;
extern union DataUnion data_adj_union;
extern unsigned char data_adj_union_neighbor;
extern _Bool data_flag_from_int;
extern _Bool data_flag_from_float;
extern _Bool data_flag_from_negative;
extern _Bool data_flag_from_zero;

/* Compile-time _Bool scalars from integer and floating conversions. */
static _Bool g_int_conv = 256;
static _Bool g_negative_conv = -1;
static _Bool g_frac = 0.5;
static _Bool g_negative_frac = -0.5;
static _Bool g_zero_conv = 0;
static _Bool g_float_zero = 0.0;
static _Bool g_negative_zero = -0.0;
static _Bool g_cast_int = (_Bool)256;
static _Bool g_cast_frac = (_Bool)0.5;
static _Bool g_narrowed = (unsigned char)256;

/* Compile-time bool arrays. */
static _Bool g_array[5] = { 256, 0, -1, 0.5, 0.0 };
static _Bool g_negative_zero_array[2] = { -0.0, -0.5 };

/* Compile-time bool records and mixed float/bool aggregates. */
static struct DataPair g_pair = { 256, 0, 0xA5 };
static struct DataMixed g_mixed = { 1.5, 256, 0x5A };
static struct DataMixed g_mixed_array[2] = { { -2.5, 0, 0x11 },
                                             { 4.5, 1, 0x22 } };
static struct FloatFirst g_float_first = { 2.5f, 0.5 };

/* Bool in unions, one designated member each. */
static union DataUnion g_union_bool = { .b = 256 };
static union IntUnion g_union_int = { .i = 0x01020304L };
static union FloatUnion g_union_float = { .d = -2.5 };

/* Bool in designated initializers. */
static _Bool g_designated[5] = { [3] = 1, [0] = -1 };
static struct DataDes g_designated_struct = { .tail = 0x3C,
                                              .value = 4.5,
                                              .flag = 0.5 };

/* Sentinels declared directly after each object: writing every byte of the
   object must leave the neighbour's value alone. */
static _Bool g_adj_flags[3] = { 1, 0, 1 };
static unsigned char g_adj_flags_neighbor = 0xA5;
static struct DataPair g_adj_pair = { 1, 0, 0x5A };
static unsigned char g_adj_pair_neighbor = 0xA5;
static union DataUnion g_adj_union = { .b = 1 };
static unsigned char g_adj_union_neighbor = 0xA5;

_Static_assert(sizeof(_Bool) == 1, "a bool is one byte");
_Static_assert(sizeof(g_array) == 5, "a bool array is one byte per element");
_Static_assert(sizeof(g_pair) == 3, "a bool record is one byte per field");
_Static_assert(sizeof(union DataUnion) == 4,
               "a union spans its widest member");
_Static_assert(sizeof(struct DataMixed) == 16,
               "double, bool and a trailing byte fill sixteen bytes");

int main(void) {
    /* Compile-time _Bool scalars from integer and floating conversions. */
    CHECK((int)g_int_conv == 1);
    CHECK((int)g_negative_conv == 1);
    CHECK((int)g_frac == 1);
    CHECK((int)g_negative_frac == 1);
    CHECK((int)g_zero_conv == 0);
    CHECK((int)g_float_zero == 0);
    CHECK((int)g_negative_zero == 0);
    CHECK((int)g_cast_int == 1);
    CHECK((int)g_cast_frac == 1);
    CHECK((int)g_narrowed == 0);

    /* Compile-time bool array: each element is the truth of its initialiser. */
    CHECK((int)g_array[0] == 1);
    CHECK((int)g_array[1] == 0);
    CHECK((int)g_array[2] == 1);
    CHECK((int)g_array[3] == 1);
    CHECK((int)g_array[4] == 0);
    CHECK((int)g_negative_zero_array[0] == 0);
    CHECK((int)g_negative_zero_array[1] == 1);
    CHECK((int)((char *)&g_array[1] - (char *)&g_array[0]) == 1);
    CHECK((int)((char *)&g_array[2] - (char *)&g_array[0]) == 2);

    /* Compile-time bool record and mixed float/bool aggregates. */
    CHECK((int)g_pair.first == 1);
    CHECK((int)g_pair.second == 0);
    CHECK(g_pair.tail == 0xA5);
    CHECK((int)((char *)&g_pair.second - (char *)&g_pair.first) == 1);
    CHECK((int)((char *)&g_pair.tail - (char *)&g_pair.first) == 2);
    CHECK(g_mixed.value == 1.5);
    CHECK((int)g_mixed.flag == 1);
    CHECK(g_mixed.tail == 0x5A);
    CHECK((int)((char *)&g_mixed.flag - (char *)&g_mixed.value) ==
          (int)sizeof(double));
    CHECK((int)((char *)&g_mixed.tail - (char *)&g_mixed.value) ==
          (int)sizeof(double) + 1);
    CHECK(g_mixed_array[0].value == -2.5);
    CHECK((int)g_mixed_array[0].flag == 0);
    CHECK(g_mixed_array[0].tail == 0x11);
    CHECK(g_mixed_array[1].value == 4.5);
    CHECK((int)g_mixed_array[1].flag == 1);
    CHECK(g_mixed_array[1].tail == 0x22);
    CHECK(g_float_first.value == 2.5f);
    CHECK((int)g_float_first.flag == 1);
    CHECK((int)((char *)&g_float_first.flag - (char *)&g_float_first.value) ==
          (int)sizeof(float));

    /* Bool in unions: the selected member holds its value and the union keeps
       its full byte span. */
    CHECK((int)g_union_bool.b == 1);
    CHECK(g_union_bool.bytes[0] == 1);
    CHECK(g_union_int.i == 0x01020304L);
    CHECK(g_union_float.d == -2.5);
    CHECK((int)((char *)&g_union_bool.bytes[3] -
                (char *)&g_union_bool.bytes[0]) == 3);

    /* Designated initializers in a bool array and bool-containing records. */
    CHECK((int)g_designated[0] == 1);
    CHECK((int)g_designated[1] == 0);
    CHECK((int)g_designated[3] == 1);
    CHECK((int)g_designated[4] == 0);
    CHECK((int)g_designated_struct.flag == 1);
    CHECK(g_designated_struct.value == 4.5);
    CHECK(g_designated_struct.tail == 0x3C);

    /* Writing the full object must not touch the sentinel that follows it. */
    g_adj_flags[0] = 1;
    g_adj_flags[1] = 0;
    g_adj_flags[2] = 1;
    CHECK(g_adj_flags_neighbor == 0xA5);
    g_adj_pair.first = 0;
    g_adj_pair.second = 1;
    g_adj_pair.tail = 0x3C;
    CHECK(g_adj_pair_neighbor == 0xA5);
    g_adj_union.bytes[0] = 1;
    g_adj_union.bytes[1] = 2;
    g_adj_union.bytes[2] = 3;
    g_adj_union.bytes[3] = 4;
    CHECK(g_adj_union_neighbor == 0xA5);

    /* The same shapes from the translation unit that does not define main. */
    CHECK((int)data_bool_array[0] == 1);
    CHECK((int)data_bool_array[1] == 0);
    CHECK((int)data_bool_array[2] == 1);
    CHECK((int)data_bool_array[3] == 1);
    CHECK((int)data_bool_array[4] == 0);
    CHECK((int)data_bool_array[5] == 0);
    CHECK((int)data_bool_pair.first == 1);
    CHECK((int)data_bool_pair.second == 0);
    CHECK(data_bool_pair.tail == 0xA5);
    CHECK(data_mixed.value == 1.5);
    CHECK((int)data_mixed.flag == 1);
    CHECK(data_mixed.tail == 0x5A);
    CHECK((int)data_union.b == 1);
    CHECK(data_union.bytes[0] == 1);
    CHECK((int)data_designated.flag == 1);
    CHECK(data_designated.value == 4.5);
    CHECK(data_designated.tail == 0x3C);
    CHECK((int)data_designated_array[0] == 1);
    CHECK((int)data_designated_array[1] == 0);
    CHECK((int)data_designated_array[3] == 1);
    CHECK((int)data_designated_array[4] == 0);
    CHECK((int)data_flag_from_int == 1);
    CHECK((int)data_flag_from_float == 1);
    CHECK((int)data_flag_from_negative == 1);
    CHECK((int)data_flag_from_zero == 0);
    CHECK((int)((char *)&data_adj_flags[2] - (char *)&data_adj_flags[0]) == 2);
    data_adj_flags[0] = 0;
    data_adj_flags[1] = 1;
    data_adj_flags[2] = 0;
    CHECK(data_adj_flags_neighbor == 0x5A);
    data_adj_pair.first = 0;
    data_adj_pair.second = 1;
    data_adj_pair.tail = 0x3C;
    CHECK(data_adj_pair_neighbor == 0x5A);
    data_adj_union.bytes[0] = 1;
    data_adj_union.bytes[1] = 2;
    data_adj_union.bytes[2] = 3;
    data_adj_union.bytes[3] = 4;
    CHECK(data_adj_union_neighbor == 0x5A);

    /* Runtime truth conversion keeps its C meaning: NaN is true, either sign
       of zero is false, and a fractional float is not truncated to zero. */
    volatile int runtime_int = 256;
    _Bool runtime_true = runtime_int;
    CHECK((int)runtime_true == 1);
    volatile double runtime_zero = 0.0;
    _Bool runtime_nan = runtime_zero / runtime_zero;
    CHECK((int)runtime_nan == 1);
    volatile double runtime_negative_zero = -0.0;
    _Bool runtime_zero_bool = runtime_negative_zero;
    CHECK((int)runtime_zero_bool == 0);
    volatile double runtime_half = 0.5;
    _Bool runtime_half_bool = runtime_half;
    CHECK((int)runtime_half_bool == 1);

    /* Block-scope statics take the same data-image path as file-scope ones. */
    static _Bool s_frac = 0.5;
    static _Bool s_negative_zero = -0.0;
    static _Bool s_int = 256;
    static _Bool s_cast = (_Bool)0.5;
    CHECK((int)s_frac == 1);
    CHECK((int)s_negative_zero == 0);
    CHECK((int)s_int == 1);
    CHECK((int)s_cast == 1);

    static _Bool s_flags[3] = { 256, 0, -1 };
    static unsigned char s_flags_neighbor = 0xA5;
    CHECK((int)s_flags[0] == 1);
    CHECK((int)s_flags[1] == 0);
    CHECK((int)s_flags[2] == 1);
    CHECK(s_flags_neighbor == 0xA5);
    s_flags[0] = 0;
    s_flags[1] = 1;
    s_flags[2] = 0;
    CHECK(s_flags_neighbor == 0xA5);

    static struct DataPair s_pair = { 2, 0, 0x5A };
    static unsigned char s_pair_neighbor = 0xA5;
    CHECK((int)s_pair.first == 1);
    CHECK((int)s_pair.second == 0);
    CHECK(s_pair.tail == 0x5A);
    CHECK(s_pair_neighbor == 0xA5);
    s_pair.first = 0;
    s_pair.second = 1;
    s_pair.tail = 0x3C;
    CHECK(s_pair_neighbor == 0xA5);

    static struct DataMixed s_mixed = { 1.5, 0, 0x66 };
    static union DataUnion s_union = { .b = 1 };
    CHECK(s_mixed.value == 1.5);
    CHECK((int)s_mixed.flag == 0);
    CHECK(s_mixed.tail == 0x66);
    CHECK((int)s_union.b == 1);

    printf("boolimage ok\n");
    return failures == 0 ? 0 : 1;
}
