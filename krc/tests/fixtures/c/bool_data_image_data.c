/*
 * _Bool constant objects in a translation unit that does not define main.
 *
 * A bool array, record, union or mixed float/bool aggregate initialised with
 * constants must carry its initial state in the object's data image. The
 * compiler's __krc_init_globals belongs to the translation unit that defines
 * main, so a run-time store emitted here would never run and every object below
 * would read as zero. The scalar _Bool objects pin the C conversion: a value
 * converted to _Bool is its truth, not the low bit, so 256 and 0.5 are true
 * while 0.0 and -0.0 are false.
 *
 * bool_data_image.c links this translation unit and checks these objects.
 */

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

union DataUnion {
    _Bool b;
    unsigned char bytes[4];
};

_Bool data_bool_array[6] = { 256, 0, -1, 0.5, 0.0, -0.0 };
struct DataPair data_bool_pair = { 256, 0, 0xA5 };
struct DataMixed data_mixed = { 1.5, 256, 0x5A };
union DataUnion data_union = { .b = 256 };
struct DataDes data_designated = { .tail = 0x3C, .value = 4.5, .flag = 0.5 };
_Bool data_designated_array[5] = { [3] = 1, [0] = -1 };

/* Each sentinel is declared directly after the object it guards. Writing every
   byte of the object must leave the neighbour's value alone. */
_Bool data_adj_flags[3] = { 1, 0, 1 };
unsigned char data_adj_flags_neighbor = 0x5A;
struct DataPair data_adj_pair = { 1, 0, 0x5A };
unsigned char data_adj_pair_neighbor = 0x5A;
union DataUnion data_adj_union = { .b = 1 };
unsigned char data_adj_union_neighbor = 0x5A;

_Bool data_flag_from_int = 256;
_Bool data_flag_from_float = 0.5;
_Bool data_flag_from_negative = -2.5;
_Bool data_flag_from_zero = -0.0;
