#include <stdarg.h>
#include <stdlib.h>
#include <time.h>
#include <locale.h>
#include <errno.h>
#include <krc/display.h>

struct FILE;
struct FILE *__krc_stdin_stream(void);
struct FILE *__krc_stdout_stream(void);
struct FILE *__krc_stderr_stream(void);

/*
 * memcpy, memmove and memset: the family memory hypercall shape shared with
 * kr216 and kr232 (krcm/docs/memory-abi.md). Each function builds the same
 * six-word request and makes one SYS 61 host call, so the host does the move
 * with its own optimized libc at every size. The trampoline that names the
 * vector is in fileio.s. Included before the heap, because calloc calls memset.
 */
#include "../../common/runtime/memory.inc"

int krc_errno = 0;

int *__krc_errno_location(void) {
    return &krc_errno;
}

/*
 * dynamic_cast support, docs/abi.md: an object's vptr sits at offset 0 and the
 * typeinfo pointer one word before the first virtual slot. Each typeinfo names
 * its base's typeinfo in its fourth word, so walking that chain tells whether
 * the object's dynamic type is the target or derives from it. Single
 * inheritance means the address needs no adjustment.
 */
void *__krc_dynamic_cast(unsigned char *object, unsigned char *target_type) {
    unsigned char *vptr;
    unsigned char *typeinfo;
    if (object == 0 || target_type == 0) {
        return 0;
    }
    vptr = *(unsigned char **)object;
    if (vptr == 0) {
        return 0;
    }
    typeinfo = *(unsigned char **)(vptr - 4);
    while (typeinfo != 0) {
        if (typeinfo == target_type) {
            return object;
        }
        typeinfo = *(unsigned char **)(typeinfo + 12);
    }
    return 0;
}

/*
 * 64-bit integer helpers, plan.md §14.7. The KR32 backend lowers a `long long`
 * value to a word pair and calls these entry points for division and
 * remainder, because the ISA divides only 32-bit values.
 *
 * The pair travels as an eight-byte aggregate in the argument registers
 * R0..R3 and returns in R0/R1 (plan.md §10.2). Each body uses 32-bit words
 * only: calling a 64-bit operator here would recurse into the helper that
 * implements it.
 *
 * __krc_pair64_divide publishes its results in file-scope variables rather
 * than through pointer parameters because the four entry points need both
 * results from one pass. The compiler never calls a helper from inside
 * another, so one set of results is enough; the runtime is single-threaded.
 */
struct __krc_pair64 {
    unsigned int lo;
    unsigned int hi;
};

static struct __krc_pair64 __krc_divide_quotient;
static struct __krc_pair64 __krc_divide_remainder;

static int __krc_pair64_zero(struct __krc_pair64 value) {
    return value.lo == 0u && value.hi == 0u;
}

static int __krc_pair64_negative(struct __krc_pair64 value) {
    return (value.hi & 0x80000000u) != 0u;
}

static int __krc_pair64_unsigned_less(struct __krc_pair64 left,
                                      struct __krc_pair64 right) {
    if (left.hi != right.hi) {
        return left.hi < right.hi;
    }
    return left.lo < right.lo;
}

static struct __krc_pair64 __krc_pair64_negate(struct __krc_pair64 value) {
    struct __krc_pair64 result;
    result.lo = (~value.lo) + 1u;
    result.hi = (~value.hi) + (result.lo == 0u ? 1u : 0u);
    return result;
}

/* Shift-subtract long division. A set carry out of the top bit means the
 * shifted remainder exceeded 64 bits, in which case the wrapped value already
 * exceeds any divisor and the subtraction still applies. */
static void __krc_pair64_divide(struct __krc_pair64 dividend,
                                struct __krc_pair64 divisor) {
    struct __krc_pair64 partial;
    struct __krc_pair64 result;
    int bit;
    partial.lo = 0u;
    partial.hi = 0u;
    result.lo = 0u;
    result.hi = 0u;
    if (__krc_pair64_zero(divisor)) {
        /* The ISA traps on a zero divisor; the helper reports zero rather
         * than faulting inside a runtime routine. */
        __krc_divide_quotient = partial;
        __krc_divide_remainder = partial;
        return;
    }
    for (bit = 63; bit >= 0; --bit) {
        unsigned int next = bit >= 32 ? ((dividend.hi >> (bit - 32)) & 1u)
                                      : ((dividend.lo >> bit) & 1u);
        unsigned int carry = partial.hi >> 31;
        unsigned int borrow;
        partial.hi = (partial.hi << 1) | (partial.lo >> 31);
        partial.lo = (partial.lo << 1) | next;
        if (carry != 0u || !__krc_pair64_unsigned_less(partial, divisor)) {
            borrow = partial.lo < divisor.lo ? 1u : 0u;
            partial.lo = partial.lo - divisor.lo;
            partial.hi = partial.hi - divisor.hi - borrow;
            if (bit >= 32) {
                result.hi |= 1u << (bit - 32);
            } else {
                result.lo |= 1u << bit;
            }
        }
    }
    __krc_divide_quotient = result;
    __krc_divide_remainder = partial;
}

struct __krc_pair64 __krc_udivdi3(struct __krc_pair64 left,
                                  struct __krc_pair64 right) {
    struct __krc_pair64 quotient;
    __krc_pair64_divide(left, right);
    quotient = __krc_divide_quotient;
    return quotient;
}

struct __krc_pair64 __krc_umoddi3(struct __krc_pair64 left,
                                  struct __krc_pair64 right) {
    struct __krc_pair64 remainder;
    __krc_pair64_divide(left, right);
    remainder = __krc_divide_remainder;
    return remainder;
}

struct __krc_pair64 __krc_sdivdi3(struct __krc_pair64 left,
                                  struct __krc_pair64 right) {
    struct __krc_pair64 magnitude_left;
    struct __krc_pair64 magnitude_right;
    struct __krc_pair64 quotient;
    int negative = __krc_pair64_negative(left) != __krc_pair64_negative(right);
    magnitude_left = left;
    magnitude_right = right;
    if (__krc_pair64_negative(left)) {
        struct __krc_pair64 negated = __krc_pair64_negate(left);
        magnitude_left = negated;
    }
    if (__krc_pair64_negative(right)) {
        struct __krc_pair64 negated = __krc_pair64_negate(right);
        magnitude_right = negated;
    }
    __krc_pair64_divide(magnitude_left, magnitude_right);
    quotient = __krc_divide_quotient;
    if (negative) {
        struct __krc_pair64 negated = __krc_pair64_negate(quotient);
        quotient = negated;
    }
    return quotient;
}

struct __krc_pair64 __krc_smoddi3(struct __krc_pair64 left,
                                  struct __krc_pair64 right) {
    struct __krc_pair64 magnitude_left;
    struct __krc_pair64 magnitude_right;
    struct __krc_pair64 remainder;
    magnitude_left = left;
    magnitude_right = right;
    if (__krc_pair64_negative(left)) {
        struct __krc_pair64 negated = __krc_pair64_negate(left);
        magnitude_left = negated;
    }
    if (__krc_pair64_negative(right)) {
        struct __krc_pair64 negated = __krc_pair64_negate(right);
        magnitude_right = negated;
    }
    __krc_pair64_divide(magnitude_left, magnitude_right);
    remainder = __krc_divide_remainder;
    if (__krc_pair64_negative(left)) {
        struct __krc_pair64 negated = __krc_pair64_negate(remainder);
        remainder = negated;
    }
    return remainder;
}

extern int krc_sys_open(const char *path, int flags);
extern int krc_sys_close(int descriptor);
extern int krc_sys_read(int descriptor, void *buffer, int count);
extern int krc_sys_write(int descriptor, const void *buffer, int count);
extern int krc_sys_seek(int descriptor, int offset, int whence);
extern int krc_sys_time(void);
extern int krc_sys_sleep(unsigned long milliseconds);
extern int krc_sys_argc(void);
extern int krc_sys_arg(int index, char *buffer, int size);
extern int krc_sys_unlink(const char *path);
extern int krc_sys_rename(const char *old_path, const char *new_path);
extern int krc_sys_stat(const char *path, void *buffer, int capacity);
extern int krc_sys_truncate(const char *path, int length);
extern int krc_sys_getcwd(char *buffer, int capacity);
extern int krc_sys_chdir(const char *path);
extern int krc_sys_dup(int descriptor);
extern int krc_sys_dup2(int source, int target);

int putchar(int character);
void exit(int status);
void __krc_exit_now(int status);

int puts(const char *text) {
    while (*text) {
        putchar(*text);
        text++;
    }
    putchar('\n');
    return 0;
}

static char *format_buffer;
static int format_count;
static int format_limit = -1;

static void emit_char(int character) {
    if (format_buffer) {
        if (format_limit < 0 || format_count < format_limit - 1) {
            format_buffer[format_count] = (char)character;
        }
    } else if (format_limit != 0) {
        putchar(character);
    }
    format_count++;
}

static void print_unsigned(unsigned int value) {
    char digits[16];
    int count = 0;
    if (value == 0) {
        emit_char('0');
        return;
    }
    while (value > 0) {
        digits[count] = (char)('0' + (value % 10));
        value = value / 10;
        count++;
    }
    while (count > 0) {
        count--;
        emit_char(digits[count]);
    }
}

#define PRINT_UPPER 1
#define PRINT_NEGATIVE 2
#define PRINT_ZERO_PAD 4
#define PRINT_LEFT 8
#define PRINT_PREFIX 16
#define PRINT_PLUS 32
#define PRINT_SPACE 64
#define PRINT_ALT_OCTAL 128

static void print_integer(unsigned long long value, int base, int width,
                          int flags, int precision_set, int precision) {
    char digits[32];
    int count = 0;
    int negative = (flags & PRINT_NEGATIVE) != 0;
    int uppercase = (flags & PRINT_UPPER) != 0;
    int prefix = (flags & PRINT_PREFIX) != 0;
    if (!(value == 0 && precision_set && precision == 0)) {
        while (value > 0) {
            unsigned long long digit = value % (unsigned long long)base;
            if (digit < 10) {
                digits[count++] = (char)('0' + digit);
            } else {
                digits[count++] =
                    (char)((uppercase ? 'A' : 'a') + (digit - 10));
            }
            value = value / (unsigned long long)base;
        }
        if (count == 0) {
            digits[count++] = '0';
        }
    }
    char sign = negative ? '-' : ((flags & PRINT_PLUS) ? '+'
                                  : ((flags & PRINT_SPACE) ? ' ' : 0));
    int minimum = precision_set ? precision : 0;
    if (base == 8 && (flags & PRINT_ALT_OCTAL) != 0) {
        int alternate_minimum = count;
        if (count == 0 || digits[count - 1] != '0') {
            alternate_minimum = count + 1;
        }
        if (alternate_minimum > minimum) {
            minimum = alternate_minimum;
        }
        if (minimum == 0) {
            minimum = 1;
        }
    }
    int zeros = minimum > count ? minimum - count : 0;
    int prefix_length = (sign ? 1 : 0) + (prefix ? 2 : 0);
    int digits_length = count + zeros;
    int padding = width > prefix_length + digits_length
                      ? width - prefix_length - digits_length
                      : 0;
    int zero_padding = (flags & PRINT_ZERO_PAD) != 0 && !precision_set;
    if ((flags & PRINT_LEFT) == 0 && !zero_padding) {
        for (int index = 0; index < padding; index++) {
            emit_char(' ');
        }
    }
    if (sign) {
        emit_char(sign);
    }
    if (prefix) {
        emit_char('0');
        emit_char(uppercase ? 'X' : 'x');
    }
    if ((flags & PRINT_LEFT) == 0 && zero_padding) {
        for (int index = 0; index < padding; index++) {
            emit_char('0');
        }
    }
    for (int index = 0; index < zeros; index++) {
        emit_char('0');
    }
    while (count > 0) {
        emit_char(digits[--count]);
    }
    if ((flags & PRINT_LEFT) != 0) {
        for (int index = 0; index < padding; index++) {
            emit_char(' ');
        }
    }
}

static void print_text(const char *text, int width, int precision,
                       int flags) {
    if (text == 0) {
        text = "(null)";
    }
    int precision_set = (flags & 2) != 0;
    int left_align = (flags & 1) != 0;
    int length = 0;
    while (text[length] != 0 &&
           (!precision_set || length < precision)) {
        length++;
    }
    int padding = width > length ? width - length : 0;
    if (!left_align) {
        for (int index = 0; index < padding; index++) {
            emit_char(' ');
        }
    }
    for (int index = 0; index < length; index++) {
        emit_char(text[index]);
    }
    if (left_align) {
        for (int index = 0; index < padding; index++) {
            emit_char(' ');
        }
    }
}

/* True when the double's sign bit is set. `value < 0.0` is false for -0.0, so
 * the sign display needs the bit itself; double words are little-endian on
 * KR32 and the high word carries the sign. */
static int double_is_negative(double value) {
    unsigned short *words = (unsigned short *)&value;
    return (words[3] & 0x8000u) != 0;
}

/*
 * Fixed-point conversion (family parity with KR216's limb implementation).
 * The double is decomposed into its 53-bit significand m and exponent e
 * (|value| = m * 2^e), and |value| * 10^precision is computed exactly as
 * m * 5^precision * 2^(e + precision) in 16-bit limbs, rounded half-to-even
 * when the binary shift is right. This avoids both the 32-bit `unsigned int`
 * whole/scale truncation and the 10^precision overflow of the old double
 * arithmetic, and it handles every finite magnitude up to the format cap of 15
 * fractional digits. Infinity and NaN are read from the exponent bits first.
 */
static const unsigned short five_power_table[57] = {
    1u, 0u, 0u, 5u, 0u, 0u, 25u, 0u,
    0u, 125u, 0u, 0u, 625u, 0u, 0u, 3125u,
    0u, 0u, 15625u, 0u, 0u, 12589u, 1u, 0u,
    62945u, 5u, 0u, 52581u, 29u, 0u, 761u, 149u,
    0u, 3805u, 745u, 0u, 19025u, 3725u, 0u, 29589u,
    18626u, 0u, 16873u, 27596u, 1u, 18829u, 6909u, 7u,
    28609u, 34546u, 35u, 11973u, 41660u, 177u, 59865u, 11692u, 888u,
};

static unsigned int multiply_add_16(unsigned int left, unsigned int right,
                                    unsigned int addend, unsigned int *high) {
    const unsigned long result = (unsigned long)left * right + addend;
    *high = (unsigned int)(result >> 16);
    return (unsigned int)(result & 0xFFFFu);
}

static void float_shift_left(const unsigned short *product, int shift,
                             unsigned short *scaled) {
    const int word_shift = shift / 16;
    const int bit_shift = shift % 16;
    for (int i = 0; i < 9; i++) {
        if (product[i] == 0) {
            continue;
        }
        const unsigned long moved = (unsigned long)product[i] << bit_shift;
        if (i + word_shift < 80) {
            scaled[i + word_shift] |= (unsigned short)(moved & 0xFFFFu);
        }
        if (bit_shift != 0 && i + word_shift + 1 < 80) {
            scaled[i + word_shift + 1] |= (unsigned short)(moved >> 16);
        }
    }
}

static void float_shift_right_bits(const unsigned short *product, int right,
                                   unsigned short *scaled) {
    const int word_shift = right / 16;
    const int bit_shift = right % 16;
    for (int i = 0; i < 9; i++) {
        const int source_index = i + word_shift;
        unsigned long moved = 0;
        if (source_index < 9) {
            moved = (unsigned long)product[source_index] >> bit_shift;
            if (bit_shift != 0 && source_index + 1 < 9) {
                moved |= (unsigned long)product[source_index + 1]
                         << (16 - bit_shift);
            }
        }
        scaled[i] = (unsigned short)(moved & 0xFFFFu);
    }
}

static void float_round_right(const unsigned short *product, int right,
                              unsigned short *scaled) {
    const int bit_index = right - 1;
    int round_bit = 0;
    int sticky = 0;
    if (bit_index >= 0 && bit_index < 9 * 16) {
        const int sticky_word = bit_index / 16;
        const int sticky_bit = bit_index % 16;
        round_bit = (product[sticky_word] >> sticky_bit) & 1;
        for (int limb = 0; limb < sticky_word; limb++) {
            if (product[limb] != 0) {
                sticky = 1;
            }
        }
        if (sticky_bit > 0 &&
            (product[sticky_word] & ((1u << sticky_bit) - 1u)) != 0) {
            sticky = 1;
        }
    }
    if (round_bit != 0 && (sticky != 0 || (scaled[0] & 1u) != 0)) {
        unsigned int carry = 1;
        for (int i = 0; i < 10 && carry != 0; i++) {
            const unsigned int old = scaled[i];
            scaled[i] = (unsigned short)(old + carry);
            carry = scaled[i] < old ? 1u : 0u;
        }
    }
}

static void float_shift_round(const unsigned short *product,
                              int binary_exponent, unsigned int precision,
                              unsigned short *scaled) {
    for (int i = 0; i < 80; i++) {
        scaled[i] = 0;
    }
    const int shift = binary_exponent + (int)precision;
    if (shift >= 0) {
        float_shift_left(product, shift, scaled);
    } else {
        float_shift_right_bits(product, 0 - shift, scaled);
        float_round_right(product, 0 - shift, scaled);
    }
}

static void float_multiply_power(const unsigned short *mantissa,
                                 unsigned int precision,
                                 unsigned short *product) {
    for (int i = 0; i < 9; i++) {
        product[i] = 0;
    }
    for (int i = 0; i < 4; i++) {
        unsigned int carry = 0;
        for (int limb = 0; limb < 3; limb++) {
            unsigned int high = 0;
            const unsigned int low = multiply_add_16(
                mantissa[i], five_power_table[precision * 3 + limb],
                product[i + limb], &high);
            unsigned int sum = low + carry;
            if (sum < low) {
                high++;
            }
            product[i + limb] = (unsigned short)sum;
            carry = high;
        }
        int carry_index = i + 3;
        while (carry != 0 && carry_index < 9) {
            const unsigned int sum = product[carry_index] + carry;
            carry = sum < product[carry_index] ? 1u : 0u;
            product[carry_index] = (unsigned short)sum;
            carry_index++;
        }
    }
}

static unsigned int float_decimal_from_scaled(unsigned short *scaled,
                                              char *decimal) {
    int top = 79;
    while (top > 0 && scaled[top] == 0) {
        top--;
    }
    unsigned int digit_count = 0;
    if (top == 0 && scaled[0] == 0) {
        decimal[0] = '0';
        return 1;
    }
    for (;;) {
        unsigned int remainder = 0;
        for (int i = top; i >= 0; i--) {
            const unsigned long current =
                ((unsigned long)remainder << 16) | scaled[i];
            scaled[i] = (unsigned short)(current / 10UL);
            remainder = (unsigned int)(current % 10UL);
        }
        decimal[digit_count++] = (char)('0' + remainder);
        while (top > 0 && scaled[top] == 0) {
            top--;
        }
        if (top == 0 && scaled[0] == 0) {
            break;
        }
    }
    while (digit_count > 1 && decimal[digit_count - 1] == '0') {
        digit_count--;
    }
    return digit_count;
}

static void print_fixed(double value, int precision, int trim, int upper) {
    unsigned short *bits = (unsigned short *)&value;
    const int negative = (bits[3] >> 15) & 1;
    const unsigned int exponent_bits = (bits[3] >> 4) & 0x7FFu;
    const unsigned int mantissa_bits =
        bits[0] | bits[1] | bits[2] | (bits[3] & 0xFu);
    if (exponent_bits == 0x7FFu) {
        if (negative) {
            emit_char('-');
        }
        if (mantissa_bits != 0) {
            emit_char(upper ? 'N' : 'n');
            emit_char(upper ? 'A' : 'a');
            emit_char(upper ? 'N' : 'n');
        } else {
            emit_char(upper ? 'I' : 'i');
            emit_char(upper ? 'N' : 'n');
            emit_char(upper ? 'F' : 'f');
        }
        return;
    }
    if (precision > 15) {
        precision = 15;
    }
    if (precision < 0) {
        precision = 0;
    }
    unsigned short mantissa[4];
    int binary_exponent;
    if (exponent_bits == 0) {
        mantissa[0] = bits[0];
        mantissa[1] = bits[1];
        mantissa[2] = bits[2];
        mantissa[3] = (unsigned short)(bits[3] & 0xFu);
        binary_exponent = -1074;
    } else {
        mantissa[0] = bits[0];
        mantissa[1] = bits[1];
        mantissa[2] = bits[2];
        mantissa[3] = (unsigned short)((bits[3] & 0xFu) | 0x10u);
        binary_exponent = (int)exponent_bits - 1075;
    }
    unsigned short product[9];
    unsigned short scaled[80];
    char decimal[340];
    float_multiply_power(mantissa, (unsigned int)precision, product);
    float_shift_round(product, binary_exponent, (unsigned int)precision, scaled);
    unsigned int count = float_decimal_from_scaled(scaled, decimal);
    const char *digits = decimal;
    unsigned int fraction_digits = (unsigned int)precision;
    if (trim) {
        unsigned int zeros = 0;
        while (zeros < fraction_digits) {
            if (zeros < count && digits[zeros] != '0') {
                break;
            }
            zeros++;
        }
        if (zeros > 0) {
            const unsigned int drop = zeros < count ? zeros : count;
            digits += drop;
            count -= drop;
            fraction_digits -= zeros;
        }
    }
    if (negative) {
        emit_char('-');
    }
    if (count > fraction_digits) {
        for (unsigned int index = count; index > fraction_digits; index--) {
            emit_char(digits[index - 1]);
        }
    } else {
        emit_char('0');
    }
    if (fraction_digits > 0) {
        emit_char('.');
        if (fraction_digits > count) {
            for (unsigned int index = 0; index < fraction_digits - count;
                 index++) {
                emit_char('0');
            }
        }
        const unsigned int fractional =
            count > fraction_digits ? fraction_digits : count;
        for (unsigned int index = fractional; index > 0; index--) {
            emit_char(digits[index - 1]);
        }
    }
}

static void print_float_formatted(double value, int precision, int width,
                                  int flags, int upper) {
    char buffer[400];
    char *saved_buffer = format_buffer;
    int saved_count = format_count;
    int saved_limit = format_limit;
    format_buffer = buffer;
    format_count = 0;
    format_limit = -1;
    print_fixed(value, precision, 0, upper);
    int length = format_count;
    if (length > (int)sizeof(buffer) - 1) {
        length = (int)sizeof(buffer) - 1;
    }
    buffer[length] = 0;
    format_buffer = saved_buffer;
    format_count = saved_count;
    format_limit = saved_limit;
    const int negative = length > 0 && buffer[0] == '-';
    int sign = 0;
    int start = 0;
    if (negative) {
        sign = '-';
        start = 1;
    } else if ((flags & PRINT_PLUS) != 0) {
        sign = '+';
    } else if ((flags & PRINT_SPACE) != 0) {
        sign = ' ';
    }
    const int body = length - start;
    const int total = body + (sign ? 1 : 0);
    int padding = width > total ? width - total : 0;
    if ((flags & PRINT_LEFT) == 0 &&
        (flags & PRINT_ZERO_PAD) == 0) {
        while (padding-- > 0) {
            emit_char(' ');
        }
    }
    if (sign) {
        emit_char(sign);
    }
    if ((flags & PRINT_LEFT) == 0 &&
        (flags & PRINT_ZERO_PAD) != 0) {
        while (padding-- > 0) {
            emit_char('0');
        }
    }
    for (int index = start; index < length; index++) {
        emit_char(buffer[index]);
    }
    if ((flags & PRINT_LEFT) != 0) {
        while (padding-- > 0) {
            emit_char(' ');
        }
    }
}

static void print_exponent(double value, int precision, int upper) {
    unsigned short *bits = (unsigned short *)&value;
    if (((bits[3] >> 4) & 0x7FFu) == 0x7FFu) {
        print_fixed(value, precision, 0, upper);
        return;
    }
    if (value < 0.0 || (value == 0.0 && double_is_negative(value))) {
        emit_char('-');
        value = 0.0 - value;
    }
    int exponent = 0;
    if (value != 0.0) {
        while (value >= 10.0) {
            value = value / 10.0;
            exponent++;
        }
        while (value < 1.0) {
            value = value * 10.0;
            exponent--;
        }
    }
    print_fixed(value, precision, 0, upper);
    emit_char(upper ? 'E' : 'e');
    if (exponent < 0) {
        emit_char('-');
        exponent = -exponent;
    } else {
        emit_char('+');
    }
    if (exponent < 10) {
        emit_char('0');
    }
    print_unsigned((unsigned int)exponent);
}

static void print_general(double value, int precision, int upper) {
    unsigned short *bits = (unsigned short *)&value;
    if (((bits[3] >> 4) & 0x7FFu) == 0x7FFu) {
        print_fixed(value, precision, 0, upper);
        return;
    }
    double magnitude = value;
    if (magnitude < 0.0) {
        magnitude = -magnitude;
    }
    int exponent = 0;
    if (magnitude != 0.0) {
        while (magnitude >= 10.0) {
            magnitude = magnitude / 10.0;
            exponent++;
        }
        while (magnitude < 1.0) {
            magnitude = magnitude * 10.0;
            exponent--;
        }
    }
    if (exponent < -4 || exponent >= precision) {
        int digits = precision - 1;
        if (digits < 0) {
            digits = 0;
        }
        print_exponent(value, digits, upper);
    } else {
        print_fixed(value, precision - 1 - exponent, 1, upper);
    }
}

static int format_output(const char *format, va_list arguments) {
    /* emit_char counts every emitted character, including the fields printed
     * by the void helper functions, so the return value is the complete
     * formatted length rather than just the literal runs. */
    const int written_start = format_count;
    while (*format) {
        if (*format != '%') {
            emit_char(*format);
            format++;
            continue;
        }
        format++;
        int alternate = 0;
        if (*format == '#') {
            alternate = 1;
            format++;
        }
        int zero_pad = 0;
        int left_align = 0;
        int plus = 0;
        int space = 0;
        for (;;) {
            if (*format == '0') {
                zero_pad = 1;
                format++;
            } else if (*format == '-') {
                left_align = 1;
                format++;
            } else if (*format == '+') {
                plus = 1;
                format++;
            } else if (*format == ' ') {
                space = 1;
                format++;
            } else {
                break;
            }
        }
        int width = 0;
        if (*format == '*') {
            width = va_arg(arguments, int);
            if (width < 0) {
                left_align = 1;
                width = -width;
            }
            format++;
        }
        while (*format >= '0' && *format <= '9') {
            if (width < 1000000) {
                width = width * 10 + (*format - '0');
            }
            format++;
        }
        int precision = 6;
        int precision_set = 0;
        if (*format == '.') {
            precision_set = 1;
            format++;
            precision = 0;
            if (*format == '*') {
                precision = va_arg(arguments, int);
                if (precision < 0) {
                    precision_set = 0;
                    precision = 6;
                }
                format++;
            }
            while (*format >= '0' && *format <= '9') {
                if (precision < 1000000) {
                    precision = precision * 10 + (*format - '0');
                }
                format++;
            }
        }
        int length = 0; /* 0 none, 1 h, 2 hh, 3 l, 4 ll, 5 z, 6 j, 7 t, 8 L */
        if (*format == 'h') {
            format++;
            if (*format == 'h') {
                format++;
                length = 2;
            } else {
                length = 1;
            }
        } else if (*format == 'l') {
            format++;
            if (*format == 'l') {
                format++;
                length = 4;
            } else {
                length = 3;
            }
        } else if (*format == 'z') {
            format++;
            length = 5;
        } else if (*format == 'j') {
            format++;
            length = 6;
        } else if (*format == 't') {
            format++;
            length = 7;
        } else if (*format == 'L') {
            format++;
            length = 8;
        }
        if (*format == '%') {
            emit_char('%');
        } else if (*format == 'd' || *format == 'i') {
            int flags = (zero_pad ? PRINT_ZERO_PAD : 0) |
                        (left_align ? PRINT_LEFT : 0) |
                        (plus ? PRINT_PLUS : 0) |
                        (space ? PRINT_SPACE : 0);
            if (length == 4 || length == 6) {
                long long value = va_arg(arguments, long long);
                unsigned long long magnitude =
                    value < 0 ? (unsigned long long)(-(value + 1)) + 1
                              : (unsigned long long)value;
                print_integer(magnitude, 10, width,
                              flags | (value < 0 ? PRINT_NEGATIVE : 0),
                              precision_set, precision);
            } else if (length == 3 || length == 7) {
                long value = va_arg(arguments, long);
                unsigned long long magnitude =
                    value < 0 ? (unsigned long long)(-(value + 1)) + 1
                              : (unsigned long long)value;
                print_integer(magnitude, 10, width,
                              flags | (value < 0 ? PRINT_NEGATIVE : 0),
                              precision_set, precision);
            } else if (length == 1) {
                short value = (short)va_arg(arguments, int);
                unsigned long long magnitude =
                    value < 0 ? (unsigned long long)(-(value + 1)) + 1
                              : (unsigned long long)value;
                print_integer(magnitude, 10, width,
                              flags | (value < 0 ? PRINT_NEGATIVE : 0),
                              precision_set, precision);
            } else if (length == 2) {
                signed char value = (signed char)va_arg(arguments, int);
                unsigned long long magnitude =
                    value < 0 ? (unsigned long long)(-(value + 1)) + 1
                              : (unsigned long long)value;
                print_integer(magnitude, 10, width,
                              flags | (value < 0 ? PRINT_NEGATIVE : 0),
                              precision_set, precision);
            } else {
                int value = va_arg(arguments, int);
                print_integer(value < 0 ? (unsigned int)(-value)
                                        : (unsigned int)value,
                              10, width,
                              flags | (value < 0 ? PRINT_NEGATIVE : 0),
                              precision_set, precision);
            }
        } else if (*format == 'u') {
            int flags = (zero_pad ? PRINT_ZERO_PAD : 0) |
                        (left_align ? PRINT_LEFT : 0);
            if (length == 4 || length == 6) {
                print_integer(va_arg(arguments, unsigned long long), 10,
                              width, flags, precision_set, precision);
            } else if (length == 3 || length == 7) {
                print_integer(va_arg(arguments, unsigned long), 10, width,
                              flags, precision_set, precision);
            } else if (length == 1) {
                print_integer((unsigned short)va_arg(arguments, unsigned int),
                              10, width, flags, precision_set, precision);
            } else if (length == 2) {
                print_integer((unsigned char)va_arg(arguments, unsigned int),
                              10, width, flags, precision_set, precision);
            } else {
                print_integer(va_arg(arguments, unsigned int), 10, width,
                              flags, precision_set, precision);
            }
        } else if (*format == 'o') {
            int flags = (zero_pad ? PRINT_ZERO_PAD : 0) |
                        (left_align ? PRINT_LEFT : 0) |
                        (alternate ? PRINT_ALT_OCTAL : 0);
            if (length == 4 || length == 6) {
                print_integer(va_arg(arguments, unsigned long long), 8,
                              width, flags, precision_set, precision);
            } else if (length == 3 || length == 7) {
                print_integer(va_arg(arguments, unsigned long), 8, width,
                              flags, precision_set, precision);
            } else if (length == 1) {
                print_integer((unsigned short)va_arg(arguments, unsigned int),
                              8, width, flags, precision_set, precision);
            } else if (length == 2) {
                print_integer((unsigned char)va_arg(arguments, unsigned int),
                              8, width, flags, precision_set, precision);
            } else {
                print_integer(va_arg(arguments, unsigned int), 8, width,
                              flags, precision_set, precision);
            }
        } else if (*format == 'x' || *format == 'X') {
            int flags = (*format == 'X' ? PRINT_UPPER : 0) |
                        (zero_pad ? PRINT_ZERO_PAD : 0) |
                        (left_align ? PRINT_LEFT : 0);
            if (length == 4 || length == 6) {
                const unsigned long long value =
                    va_arg(arguments, unsigned long long);
                if (alternate && value != 0) {
                    flags |= PRINT_PREFIX;
                }
                print_integer(value, 16, width, flags, precision_set,
                              precision);
            } else if (length == 3 || length == 7) {
                const unsigned long value = va_arg(arguments, unsigned long);
                if (alternate && value != 0) {
                    flags |= PRINT_PREFIX;
                }
                print_integer(value, 16, width, flags, precision_set,
                              precision);
            } else if (length == 1) {
                const unsigned short value =
                    (unsigned short)va_arg(arguments, unsigned int);
                if (alternate && value != 0) {
                    flags |= PRINT_PREFIX;
                }
                print_integer(value, 16, width, flags, precision_set,
                              precision);
            } else if (length == 2) {
                const unsigned char value =
                    (unsigned char)va_arg(arguments, unsigned int);
                if (alternate && value != 0) {
                    flags |= PRINT_PREFIX;
                }
                print_integer(value, 16, width, flags, precision_set,
                              precision);
            } else {
                const unsigned int value = va_arg(arguments, unsigned int);
                if (alternate && value != 0) {
                    flags |= PRINT_PREFIX;
                }
                print_integer(value, 16, width, flags, precision_set,
                              precision);
            }
        } else if (*format == 'p') {
            print_integer((unsigned int)va_arg(arguments, void *), 16, 0,
                          PRINT_PREFIX, 0, 0);
        } else if (*format == 's') {
            int flags = (precision_set ? 2 : 0) |
                        (left_align ? 1 : 0);
            print_text(va_arg(arguments, char *), width, precision, flags);
        } else if (*format == 'c') {
            emit_char(va_arg(arguments, int));
        } else if (*format == 'f' || *format == 'F') {
            int flags = (zero_pad ? PRINT_ZERO_PAD : 0) |
                        (left_align ? PRINT_LEFT : 0) |
                        (plus ? PRINT_PLUS : 0) |
                        (space ? PRINT_SPACE : 0);
            if (length == 8) {
                print_float_formatted((double)va_arg(arguments, long double),
                                      precision, width, flags,
                                      *format == 'F');
            } else {
                print_float_formatted(va_arg(arguments, double), precision,
                                      width, flags, *format == 'F');
            }
        } else if (*format == 'e' || *format == 'E') {
            if (length == 8) {
                print_exponent((double)va_arg(arguments, long double),
                               precision, *format == 'E');
            } else {
                print_exponent(va_arg(arguments, double), precision,
                               *format == 'E');
            }
        } else if (*format == 'g' || *format == 'G') {
            if (length == 8) {
                print_general((double)va_arg(arguments, long double),
                              precision, *format == 'G');
            } else {
                print_general(va_arg(arguments, double), precision,
                              *format == 'G');
            }
        } else {
            emit_char('%');
            emit_char(*format);
        }
        format++;
    }
    return format_count - written_start;
}

int printf(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = format_output(format, arguments);
    va_end(arguments);
    return written;
}

int sprintf(char *destination, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    char *saved_buffer = format_buffer;
    int saved_count = format_count;
    int saved_limit = format_limit;
    format_buffer = destination;
    format_count = 0;
    format_limit = -1;
    format_output(format, arguments);
    destination[format_count] = 0;
    int result = format_count;
    format_buffer = saved_buffer;
    format_count = saved_count;
    format_limit = saved_limit;
    va_end(arguments);
    return result;
}

int snprintf(char *destination, unsigned int size, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    char *saved_buffer = format_buffer;
    int saved_count = format_count;
    int saved_limit = format_limit;
    format_buffer = destination;
    format_count = 0;
    /* The count is an int; a size above INT_MAX must clamp the limit rather
     * than cast negative and silently remove it. */
    const int limit = size > 2147483647u ? 2147483647 : (int)size;
    format_limit = limit;
    format_output(format, arguments);
    int result = format_count;
    if (size > 0) {
        int stored = format_count < limit ? format_count : limit - 1;
        destination[stored] = 0;
    }
    format_buffer = saved_buffer;
    format_count = saved_count;
    format_limit = saved_limit;
    va_end(arguments);
    return result;
}

int vsprintf(char *destination, const char *format, va_list arguments) {
    char *saved_buffer = format_buffer;
    int saved_count = format_count;
    int saved_limit = format_limit;
    format_buffer = destination;
    format_count = 0;
    format_limit = -1;
    format_output(format, arguments);
    destination[format_count] = 0;
    const int result = format_count;
    format_buffer = saved_buffer;
    format_count = saved_count;
    format_limit = saved_limit;
    return result;
}
int vsnprintf(char *destination, unsigned int size, const char *format,
              va_list arguments) {
    char *saved_buffer = format_buffer;
    int saved_count = format_count;
    int saved_limit = format_limit;
    format_buffer = destination;
    format_count = 0;
    const int limit = size > 2147483647u ? 2147483647 : (int)size;
    format_limit = limit;
    format_output(format, arguments);
    const int result = format_count;
    if (size > 0) {
        const int stored = format_count < limit ? format_count : limit - 1;
        destination[stored] = 0;
    }
    format_buffer = saved_buffer;
    format_count = saved_count;
    format_limit = saved_limit;
    return result;
}

/* The family heap (krc/targets/common/runtime/heap.inc): 8-byte-aligned request
   blocks over the linker's __heap_start..__heap_end region. The base is not a
   fixed 0x00100000: __heap_start is the byte after the loaded image, so a large
   .text cannot be overwritten by an allocation. `free` is O(1) through the
   physical-predecessor pointer and the free flag, and `realloc` grows or shrinks
   in place when the adjacent free space allows. */
#define KRC_HEAP_ALIGNMENT 8u
#define KRC_HEAP_SIZE_TYPE unsigned int
#define KRC_HEAP_START_SYMBOL __heap_start
#define KRC_HEAP_END_SYMBOL __heap_end
#include "../../common/runtime/heap.inc"

/*
 * Exception runtime, ADR 0026. The frame walk and the `.cpp_except` table scan
 * live in eh.s; these are the allocation and handler bookkeeping entry points.
 * The exception object carries a sixteen-byte header: typeinfo, destructor,
 * the previously handled exception, and a spare word. The thrown object starts
 * at header + 16.
 */
extern unsigned char *__krc_current_exception;
void _Unwind_Resume(void *exception);
void _Exit(int status);

void *__cxa_allocate_exception(unsigned int size) {
    unsigned char *block = (unsigned char *)malloc(size + 16);
    if (block == 0) {
        return 0;
    }
    return block + 16;
}

void __cxa_free_exception(void *object) {
    if (object != 0) {
        free((unsigned char *)object - 16);
    }
}

void *__cxa_begin_catch(void *object) {
    if (object != 0) {
        __krc_current_exception = (unsigned char *)object - 16;
    }
    return object;
}

void __cxa_end_catch(void) {
    unsigned char *header = __krc_current_exception;
    if (header == 0) {
        return;
    }
    // The exception object's destructor runs when the last handler for it
    // exits, before the object is released (C++ [except.ctor]). The unwinder
    // stores that destructor at header + 4 and the object at header + 16.
    void (*destructor)(void *) = *(void (**)(void *))(header + 4);
    __krc_current_exception = *(unsigned char **)(header + 8);
    if (destructor != 0) {
        destructor(header + 16);
    }
    free(header);
}

void __cxa_rethrow(void) {
    if (__krc_current_exception != 0) {
        _Unwind_Resume(__krc_current_exception + 16);
    }
    _Exit(134);
}

/*
 * Terminates a program whose by-value catch parameter cannot be initialised
 * because a copy constructor threw (ADR 0065). The standard calls
 * std::terminate, and the program exits with the uncaught-exception status --
 * the same value the unwinder uses when no frame handles an exception. The IR
 * enters this after ending the catch the handler had begun.
 */
void __krc_eh_terminate(void) {
    _Exit(134);
}

/* A handler for `candidate` catches a thrown type that is or derives from it. */
int __krc_eh_matches(void *thrown, void *candidate) {
    unsigned char *typeinfo = (unsigned char *)thrown;
    while (typeinfo != 0) {
        if (typeinfo == (unsigned char *)candidate) {
            return 1;
        }
        typeinfo = *(unsigned char **)(typeinfo + 12);
    }
    return 0;
}

static unsigned int random_state = 1;
int sys_random(void) {    random_state = random_state * 1103515245u + 12345u;
    return (int)((random_state >> 16) & 0x7fff);
}


unsigned int strlen(const char *text) {
    unsigned int length = 0;
    while (text[length]) {
        length++;
    }
    return length;
}

int strcmp(const char *left, const char *right) {
    while (*left && *left == *right) {
        left++;
        right++;
    }
    return (unsigned char)*left - (unsigned char)*right;
}

int strncmp(const char *left, const char *right, unsigned int count) {
    for (unsigned int index = 0; index < count; index++) {
        unsigned char a = (unsigned char)left[index];
        unsigned char b = (unsigned char)right[index];
        if (a != b || a == 0) {
            return a - b;
        }
    }
    return 0;
}

char *strcpy(char *destination, const char *source) {
    char *result = destination;
    while (*source) {
        *destination = *source;
        destination++;
        source++;
    }
    *destination = 0;
    return result;
}

char *strcat(char *destination, const char *source) {
    char *cursor = destination;
    while (*cursor) {
        cursor++;
    }
    while (*source) {
        *cursor = *source;
        cursor++;
        source++;
    }
    *cursor = 0;
    return destination;
}

char *strncpy(char *destination, const char *source, unsigned int count) {
    unsigned int index = 0;
    while (index < count && source[index]) {
        destination[index] = source[index];
        index++;
    }
    while (index < count) {
        destination[index] = 0;
        index++;
    }
    return destination;
}

char *strchr(const char *text, int character) {
    char target = (char)character;
    while (*text) {
        if (*text == target) {
            return (char *)text;
        }
        text++;
    }
    return target == 0 ? (char *)text : 0;
}

char *strstr(const char *text, const char *needle) {
    if (*needle == 0) {
        return (char *)text;
    }
    while (*text) {
        const char *left = text;
        const char *right = needle;
        while (*left && *right && *left == *right) {
            left++;
            right++;
        }
        if (*right == 0) {
            return (char *)text;
        }
        text++;
    }
    return 0;
}

static int character_in_set(char character, const char *set) {
    while (*set) {
        if (*set == character) {
            return 1;
        }
        set++;
    }
    return 0;
}

unsigned int strspn(const char *text, const char *accept) {
    unsigned int count = 0;
    while (text[count] && character_in_set(text[count], accept)) {
        count++;
    }
    return count;
}

unsigned int strcspn(const char *text, const char *reject) {
    unsigned int count = 0;
    while (text[count] && !character_in_set(text[count], reject)) {
        count++;
    }
    return count;
}

char *strpbrk(const char *text, const char *accept) {
    while (*text) {
        if (character_in_set(*text, accept)) {
            return (char *)text;
        }
        text++;
    }
    return 0;
}

static char *token_cursor;

char *strtok(char *text, const char *delimiters) {
    if (text == 0) {
        text = token_cursor;
    }
    if (text == 0) {
        return 0;
    }
    while (*text && character_in_set(*text, delimiters)) {
        text++;
    }
    if (*text == 0) {
        token_cursor = text;
        return 0;
    }
    char *token = text;
    while (*text && !character_in_set(*text, delimiters)) {
        text++;
    }
    if (*text) {
        *text = 0;
        text++;
    }
    token_cursor = text;
    return token;
}

char *strtok_r(char *text, const char *delimiters, char **save) {
    if (save == 0) {
        return 0;
    }
    if (text == 0) {
        text = *save;
    }
    if (text == 0) {
        return 0;
    }
    while (*text && character_in_set(*text, delimiters)) {
        text++;
    }
    if (*text == 0) {
        *save = text;
        return 0;
    }
    char *token = text;
    while (*text && !character_in_set(*text, delimiters)) {
        text++;
    }
    if (*text) {
        *text = 0;
        text++;
    }
    *save = text;
    return token;
}

long strtol(const char *text, char **end, int base);

int atoi(const char *text) {
    return (int)strtol(text, 0, 10);
}

long atol(const char *text) {
    return strtol(text, 0, 10);
}

double strtod(const char *text, char **end) {
    const char *cursor = text;
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' ||
           *cursor == '\r' || *cursor == '\v' || *cursor == '\f') {
        cursor++;
    }
    int negative = 0;
    if (*cursor == '+' || *cursor == '-') {
        negative = *cursor == '-';
        cursor++;
    }
    /* The plain spellings strtod must accept: inf, infinity and nan (with an
     * optional parenthesised n-char-sequence), case-insensitive after the
     * sign. They are checked before digit scanning because 'i' and 'n' are not
     * numeric starts. */
    {
        const char *spelling = cursor;
        if ((spelling[0] == 'i' || spelling[0] == 'I') &&
            (spelling[1] == 'n' || spelling[1] == 'N') &&
            (spelling[2] == 'f' || spelling[2] == 'F')) {
            if ((spelling[3] == 'i' || spelling[3] == 'I') &&
                (spelling[4] == 'n' || spelling[4] == 'N') &&
                (spelling[5] == 'i' || spelling[5] == 'I') &&
                (spelling[6] == 't' || spelling[6] == 'T') &&
                (spelling[7] == 'y' || spelling[7] == 'Y')) {
                spelling += 8;
            } else {
                spelling += 3;
            }
            if (end) {
                *end = (char *)spelling;
            }
            double infinity = 1e309;
            return negative ? -infinity : infinity;
        }
        if ((spelling[0] == 'n' || spelling[0] == 'N') &&
            (spelling[1] == 'a' || spelling[1] == 'A') &&
            (spelling[2] == 'n' || spelling[2] == 'N')) {
            spelling += 3;
            if (*spelling == '(') {
                const char *close = spelling + 1;
                while (*close != 0 && *close != ')') {
                    close++;
                }
                if (*close == ')') {
                    spelling = close + 1;
                }
            }
            if (end) {
                *end = (char *)spelling;
            }
            double not_a_number = 0.0;
            unsigned short *words = (unsigned short *)&not_a_number;
            words[3] = 0x7FF8u;
            return negative ? -not_a_number : not_a_number;
        }
    }
    double value = 0.0;
    int digits = 0;
    while (*cursor >= '0' && *cursor <= '9') {
        value = value * 10.0 + (double)(*cursor - '0');
        cursor++;
        digits++;
    }
    if (*cursor == '.') {
        cursor++;
        double scale = 0.1;
        while (*cursor >= '0' && *cursor <= '9') {
            value += (double)(*cursor - '0') * scale;
            scale *= 0.1;
            cursor++;
            digits++;
        }
    }
    if (digits > 0 && (*cursor == 'e' || *cursor == 'E')) {
        const char *exponent_start = cursor;
        cursor++;
        int exponent_negative = 0;
        if (*cursor == '+' || *cursor == '-') {
            exponent_negative = *cursor == '-';
            cursor++;
        }
        int exponent = 0;
        int exponent_digits = 0;
        while (*cursor >= '0' && *cursor <= '9') {
            if (exponent < 10000) {
                exponent = exponent * 10 + (*cursor - '0');
            }
            cursor++;
            exponent_digits++;
        }
        if (exponent_digits == 0) {
            cursor = exponent_start;
        } else if (value != 0.0) {
            /* Bound both the exponent value and its work: 1e2000000000 must
             * saturate quickly instead of spinning two billion iterations. A
             * negative exponent is applied in chunks no larger than 10^300 so
             * a large value divided by a large power stays representable. */
            if (exponent_negative) {
                int remaining = exponent;
                while (remaining > 0 && value != 0.0) {
                    const int chunk = remaining > 300 ? 300 : remaining;
                    double factor = 1.0;
                    for (int index = 0; index < chunk; index++) {
                        factor *= 10.0;
                    }
                    value /= factor;
                    remaining -= chunk;
                }
                if (remaining > 0) {
                    value = 0.0;
                }
            } else if (exponent > 309) {
                value = 1e309;
            } else {
                double factor = 1.0;
                for (int index = 0; index < exponent; index++) {
                    factor *= 10.0;
                }
                value *= factor;
            }
        }
    }
    if (end) {
        *end = (char *)(digits > 0 ? cursor : text);
    }
    return negative ? -value : value;
}

long double strtold(const char *text, char **end) {
    /* long double is 64-bit IEEE on this target, so the double parse is exact
     * for every value either type can represent. */
    return (long double)strtod(text, end);
}
double atof(const char *text) {
    return strtod(text, 0);
}

float strtof(const char *text, char **end) {
    return (float)strtod(text, end);
}

long long llabs(long long value) {
    return value < 0 ? -value : value;
}

double fabs(double value) {    return value < 0.0 ? -value : value;
}

static int double_is_nonfinite(double value) {
    unsigned short *words = (unsigned short *)&value;
    return ((words[3] >> 4) & 0x7FFu) == 0x7FFu;
}

static double make_nan(void) {
    double value = 0.0;
    unsigned short *words = (unsigned short *)&value;
    words[3] = 0x7FF8u;
    return value;
}

/* Truncate a positive finite double to its integer part by clearing the
 * fractional mantissa bits. This never converts through a 32-bit long, which
 * is undefined once the value reaches 2^31. */
static double truncate_magnitude(double value) {
    unsigned short *words = (unsigned short *)&value;
    const int biased = ((words[3] >> 4) & 0x7FFu);
    const int exponent = biased - 1023;
    if (exponent >= 52) {
        return value;
    }
    if (exponent < 0) {
        return 0.0;
    }
    int bits = 52 - exponent;
    double result = value;
    unsigned short *out = (unsigned short *)&result;
    int index = 0;
    while (bits > 0 && index < 4) {
        const int take = bits > 16 ? 16 : bits;
        const unsigned int mask = (1u << take) - 1u;
        out[index] = (unsigned short)(out[index] & ~mask);
        bits -= take;
        index++;
    }
    return result;
}

double floor(double value) {
    if (value != value || double_is_nonfinite(value) || value == 0.0) {
        return value;
    }
    const int negative = double_is_negative(value);
    const double magnitude = negative ? -value : value;
    const double truncated = truncate_magnitude(magnitude);
    if (!negative) {
        return truncated;
    }
    if (truncated == magnitude) {
        return -truncated;
    }
    return -(truncated + 1.0);
}

double ceil(double value) {
    if (value != value || double_is_nonfinite(value) || value == 0.0) {
        return value;
    }
    const int negative = double_is_negative(value);
    const double magnitude = negative ? -value : value;
    const double truncated = truncate_magnitude(magnitude);
    if (!negative) {
        if (truncated == magnitude) {
            return truncated;
        }
        return truncated + 1.0;
    }
    return -truncated;
}

double sqrt(double value) {
    if (value != value) {
        return value;
    }
    unsigned short *words = (unsigned short *)&value;
    const int biased = ((words[3] >> 4) & 0x7FFu);
    if (biased == 0x7FFu) {
        if ((words[3] >> 15) != 0) {
            errno = EDOM;
            return make_nan();
        }
        return value;
    }
    if (value == 0.0) {
        return value;
    }
    if (value < 0.0) {
        errno = EDOM;
        return make_nan();
    }
    double estimate;
    if (biased == 0) {
        estimate = 1e-160;
    } else {
        const int half = ((biased - 1023) / 2) + 1023;
        estimate = 1.0;
        unsigned short *estimate_words = (unsigned short *)&estimate;
        estimate_words[3] = (unsigned short)((half & 0x7FF) << 4);
    }
    for (int iteration = 0; iteration < 32; iteration++) {
        estimate = (estimate + value / estimate) / 2.0;
    }
    return estimate;
}

div_t div(int numerator, int denominator) {
    div_t result;
    result.quot = numerator / denominator;
    result.rem = numerator % denominator;
    return result;
}

ldiv_t ldiv(long numerator, long denominator) {
    ldiv_t result;
    result.quot = numerator / denominator;
    result.rem = numerator % denominator;
    return result;
}

lldiv_t lldiv(long long numerator, long long denominator) {
    lldiv_t result;
    result.quot = numerator / denominator;
    result.rem = numerator % denominator;
    return result;
}
int abs(int value) {
    return value < 0 ? -value : value;
}

static int digit_value(char character) {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'z') {
        return character - 'a' + 10;
    }
    if (character >= 'A' && character <= 'Z') {
        return character - 'A' + 10;
    }
    return 99;
}

/*
 * Parse an integer with strto*'s prefix rules into a 64-bit magnitude. The
 * prefix is only consumed when a valid digit follows it, so "0x" alone reads
 * as a zero digit and leaves the 'x' unconsumed. The caller applies the target
 * width limit, sign, and ERANGE policy; `overflow` is set when the magnitude
 * does not fit in 64 bits.
 */
static unsigned long long integer_parse(const char *text, char **end, int base,
                                        int *negative, int *overflow,
                                        int *invalid) {
    const char *cursor = text;
    *negative = 0;
    *overflow = 0;
    *invalid = 0;
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' ||
           *cursor == '\r' || *cursor == '\v' || *cursor == '\f') {
        cursor++;
    }
    if (*cursor == '-') {
        *negative = 1;
        cursor++;
    } else if (*cursor == '+') {
        cursor++;
    }
    if (base == 0 || base == 16) {
        if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X') &&
            digit_value(cursor[2]) < 16) {
            base = 16;
            cursor += 2;
        } else if (base == 0) {
            base = cursor[0] == '0' ? 8 : 10;
        }
    }
    if (base < 2 || base > 36) {
        *invalid = 1;
        if (end) {
            *end = (char *)text;
        }
        return 0;
    }
    const unsigned long long maximum = 18446744073709551615ULL;
    unsigned long long value = 0;
    int digits = 0;
    while (digit_value(*cursor) < base) {
        const unsigned int digit = (unsigned int)digit_value(*cursor);
        if (value > (maximum - (unsigned long long)digit) /
                        (unsigned long long)base) {
            *overflow = 1;
        } else {
            value = value * (unsigned long long)base + (unsigned long long)digit;
        }
        cursor++;
        digits++;
    }
    if (end) {
        *end = (char *)(digits > 0 ? cursor : text);
    }
    return value;
}

long strtol(const char *text, char **end, int base) {
    int negative = 0;
    int overflow = 0;
    int invalid = 0;
    const unsigned long long value =
        integer_parse(text, end, base, &negative, &overflow, &invalid);
    if (invalid) {
        errno = EINVAL;
        return 0;
    }
    const unsigned long long limit =
        negative ? 2147483648ULL : 2147483647ULL;
    if (overflow || value > limit) {
        errno = ERANGE;
        return negative ? (-2147483647L - 1) : 2147483647L;
    }
    if (negative) {
        if (value == 2147483648ULL) {
            return -2147483647L - 1;
        }
        return -(long)value;
    }
    return (long)value;
}

unsigned long strtoul(const char *text, char **end, int base) {
    int negative = 0;
    int overflow = 0;
    int invalid = 0;
    const unsigned long long value =
        integer_parse(text, end, base, &negative, &overflow, &invalid);
    if (invalid) {
        errno = EINVAL;
        return 0;
    }
    if (overflow || value > 4294967295ULL) {
        errno = ERANGE;
        return 4294967295UL;
    }
    const unsigned long result = (unsigned long)value;
    return negative ? 0UL - result : result;
}

void srand(unsigned int seed) {
    random_state = seed;
}

int rand(void) {
    return sys_random();
}

char *strrchr(const char *text, int character) {
    char target = (char)character;
    const char *last = 0;
    while (*text) {
        if (*text == target) {
            last = text;
        }
        text++;
    }
    if (target == 0) {
        return (char *)text;
    }
    return (char *)last;
}

char *strncat(char *destination, const char *source, unsigned int count) {
    char *cursor = destination;
    while (*cursor) {
        cursor++;
    }
    unsigned int index = 0;
    while (index < count && source[index]) {
        cursor[index] = source[index];
        index++;
    }
    cursor[index] = 0;
    return destination;
}

void qsort(void *base, unsigned int count, unsigned int size,
           int (*compare)(const void *, const void *)) {
    unsigned char *bytes = (unsigned char *)base;
    for (unsigned int index = 1; index < count; index++) {
        unsigned int position = index;
        while (position > 0 &&
               compare(bytes + (position - 1) * size,
                       bytes + position * size) > 0) {
            for (unsigned int byte = 0; byte < size; byte++) {
                unsigned char temporary = bytes[(position - 1) * size + byte];
                bytes[(position - 1) * size + byte] =
                    bytes[position * size + byte];
                bytes[position * size + byte] = temporary;
            }
            position--;
        }
    }
}

void *bsearch(const void *key, const void *base, unsigned int count,
              unsigned int size,
              int (*compare)(const void *, const void *)) {
    const unsigned char *bytes = (const unsigned char *)base;
    unsigned int low = 0;
    unsigned int high = count;
    while (low < high) {
        unsigned int middle = low + (high - low) / 2;
        int result = compare(key, bytes + middle * size);
        if (result == 0) {
            return (void *)(bytes + middle * size);
        }
        if (result < 0) {
            high = middle;
        } else {
            low = middle + 1;
        }
    }
    return 0;
}

char *strdup(const char *source) {    unsigned int length = strlen(source);
    char *result = (char *)malloc(length + 1);
    if (result == 0) {
        return 0;
    }
    char *cursor = result;
    while (*source) {
        *cursor = *source;
        cursor++;
        source++;
    }
    *cursor = 0;
    return result;
}

char *strndup(const char *source, unsigned int maximum) {
    unsigned int length = 0;
    while (length < maximum && source[length] != 0) {
        length++;
    }
    char *result = (char *)malloc(length + 1);
    if (result == 0) {
        return 0;
    }
    for (unsigned int index = 0; index < length; index++) {
        result[index] = source[index];
    }
    result[length] = 0;
    return result;
}

int strcoll(const char *left, const char *right) {
    return strcmp(left, right);
}

unsigned int strxfrm(char *destination, const char *source,
                     unsigned int count) {
    unsigned int length = strlen(source);
    if (count > 0) {
        unsigned int copied = length < count - 1 ? length : count - 1;
        for (unsigned int index = 0; index < copied; index++) {
            destination[index] = source[index];
        }
        destination[copied] = 0;
    }
    return length;
}

void *memccpy(void *destination, const void *source, int character,
              unsigned int count) {
    unsigned char *to = (unsigned char *)destination;
    const unsigned char *from = (const unsigned char *)source;
    for (unsigned int index = 0; index < count; index++) {
        to[index] = from[index];
        if (from[index] == (unsigned char)character) {
            return to + index + 1;
        }
    }
    return 0;
}

void *memchr(const void *memory, int character, unsigned int count) {
    const unsigned char *bytes = (const unsigned char *)memory;
    const unsigned char target = (unsigned char)character;
    for (unsigned int index = 0; index < count; index++) {
        if (bytes[index] == target) {
            return (void *)(bytes + index);
        }
    }
    return 0;
}

unsigned int strnlen(const char *text, unsigned int limit) {
    unsigned int length = 0;
    while (length < limit && text[length]) {
        length++;
    }
    return length;
}

int memcmp(const void *left, const void *right, unsigned int count) {
    const unsigned char *a = (const unsigned char *)left;
    const unsigned char *b = (const unsigned char *)right;
    for (unsigned int index = 0; index < count; index++) {
        if (a[index] != b[index]) {
            return (int)a[index] - (int)b[index];
        }
    }
    return 0;
}

void abort(void) {
    __krc_exit_now(134);
}

static int host_result(int result) {
    if (result < 0) {
        krc_errno = -result;
        return -1;
    }
    return result;
}

/*
 * Standard input. The common display's line editor owns typing and echo:
 * READ_LINE_PREFILL answers DISPLAY_NOT_READY while the line is still being
 * edited (or before its first poll arms the editor) and returns the completed
 * line length. getchar polls until a line is ready, then serves its bytes
 * followed by '\n'. DISPLAY_END_OF_INPUT (or a hard display failure) is end of
 * input: -1, permanently. This matches the kr216 and kr232 stdio contract; the
 * host console/COM path remains available through SYS 34 for callers that want
 * the debug serial stream directly.
 */
#define KRC_STDIO_LINE_CAPACITY 256

static char stdin_line[KRC_STDIO_LINE_CAPACITY];
static int stdin_position;
static int stdin_length;
static int stdin_has_line;
static int stdin_end;

static int stdin_fetch(void) {
    int length;
    do {
        length = display_read_line(stdin_line, (int)sizeof stdin_line, 0);
    } while (length == DISPLAY_NOT_READY);
    if (length < 0) {
        stdin_end = 1;
        return 0;
    }
    stdin_position = 0;
    stdin_length = length;
    stdin_has_line = 1;
    return 1;
}

static int standard_input_char(void) {
    if (stdin_has_line == 0 && stdin_end != 0) {
        return -1;
    }
    if (stdin_has_line == 0 && stdin_fetch() == 0) {
        return -1;
    }
    if (stdin_position < stdin_length) {
        return (unsigned char)stdin_line[stdin_position++];
    }
    stdin_has_line = 0;
    return '\n';
}

int open(const char *path, int flags) {
    return host_result(krc_sys_open(path, flags));
}

int close(int descriptor) {
    return host_result(krc_sys_close(descriptor));
}

int read(int descriptor, void *buffer, int count) {
    return host_result(krc_sys_read(descriptor, buffer, count));
}

int write(int descriptor, const void *buffer, int count) {
    return host_result(krc_sys_write(descriptor, buffer, count));
}

int seek(int descriptor, int offset, int whence) {
    return host_result(krc_sys_seek(descriptor, offset, whence));
}

int unlink(const char *path) {
    return host_result(krc_sys_unlink(path));
}

int rename(const char *old_path, const char *new_path) {
    return host_result(krc_sys_rename(old_path, new_path));
}

int stat(const char *path, void *buffer, int capacity) {
    return host_result(krc_sys_stat(path, buffer, capacity));
}

int truncate(const char *path, int length) {
    return host_result(krc_sys_truncate(path, length));
}

int getcwd(char *buffer, int capacity) {
    return host_result(krc_sys_getcwd(buffer, capacity));
}

int chdir(const char *path) {
    return host_result(krc_sys_chdir(path));
}

int dup(int descriptor) {
    return host_result(krc_sys_dup(descriptor));
}

int dup2(int source, int target) {
    return host_result(krc_sys_dup2(source, target));
}

int sys_time(void) {
    return krc_sys_time();
}

/* krc extension (ADR 0081): milliseconds, not the POSIX seconds of <unistd.h>'s
   sleep; the host releases the CPU and answers 0 in R0. */
void sleep(unsigned long milliseconds) {
    (void)krc_sys_sleep(milliseconds);
}

int sys_argc(void) {
    return krc_sys_argc();
}

int sys_arg(int index, char *buffer, int size) {
    return host_result(krc_sys_arg(index, buffer, size));
}

char *strerror(int code) {
    switch (code) {
    case 0:
        return "no error";
    case 2:
        return "No such file or directory";
    case 12:
        return "Cannot allocate memory";
    case 22:
        return "Invalid argument";
    case 33:
        return "Domain error";
    case 34:
        return "Result out of range";
    default:
        return "Unknown error";
    }
}

struct FILE;
int fprintf(struct FILE *stream, const char *format, ...);

void perror(const char *prefix) {
    if (prefix != 0 && *prefix != 0) {
        fprintf(__krc_stderr_stream(), "%s: %s\n", prefix, strerror(krc_errno));
    } else {
        fprintf(__krc_stderr_stream(), "%s\n", strerror(krc_errno));
    }
}

struct FILE {
    int descriptor;
    int eof;
    int error;
    int pushback;
    char temporary_path[32];
};

static struct FILE standard_input = {0, 0, 0, -1};
static struct FILE standard_output = {1, 0, 0, -1};
static struct FILE standard_error = {2, 0, 0, -1};

struct FILE *__krc_stdin_stream(void) {
    return &standard_input;
}

struct FILE *__krc_stdout_stream(void) {
    return &standard_output;
}

struct FILE *__krc_stderr_stream(void) {
    return &standard_error;
}

static int stdio_flags(const char *mode, int *ok) {
    int flags = 0;
    int plus = 0;
    *ok = 1;
    if (mode == 0 || *mode == 0) {
        *ok = 0;
        return 0;
    }
    if (*mode == 'r') {
        flags = 0;
    } else if (*mode == 'w') {
        flags = 1 | 4 | 8;
    } else if (*mode == 'a') {
        flags = 1 | 4 | 16;
    } else {
        *ok = 0;
        return 0;
    }
    for (const char *cursor = mode + 1; *cursor != 0; ++cursor) {
        if (*cursor == '+') {
            plus = 1;
        }
    }
    if (plus) {
        flags = (flags & ~3) | 2;
    }
    return flags;
}

struct FILE *fopen(const char *path, const char *mode) {
    int ok = 0;
    const int flags = stdio_flags(mode, &ok);
    if (!ok) {
        krc_errno = 22;
        return 0;
    }
    const int descriptor = open(path, flags);
    if (descriptor < 0) {
        return 0;
    }
    struct FILE *stream = (struct FILE *)malloc(sizeof(struct FILE));
    if (stream == 0) {
        close(descriptor);
        krc_errno = 12;
        return 0;
    }
    stream->descriptor = descriptor;
    stream->eof = 0;
    stream->error = 0;
    stream->pushback = -1;
    stream->temporary_path[0] = 0;
    return stream;
}

int feof(struct FILE *stream) {
    return stream != 0 && stream->eof != 0;
}

int ferror(struct FILE *stream) {
    return stream != 0 && stream->error != 0;
}

void clearerr(struct FILE *stream) {
    if (stream != 0) {
        stream->eof = 0;
        stream->error = 0;
    }
}
int fclose(struct FILE *stream) {
    if (stream == 0 || stream == &standard_input ||
        stream == __krc_stdout_stream() || stream == __krc_stderr_stream()) {
        return 0;
    }
    const int result = close(stream->descriptor);
    if (stream->temporary_path[0] != 0) {
        (void)unlink(stream->temporary_path);
    }
    free(stream);
    return result;
}

int fflush(struct FILE *stream) {
    (void)stream;
    return 0;
}

int fseek(struct FILE *stream, long offset, int origin) {
    if (stream == 0) {
        return -1;
    }
    const int result = seek(stream->descriptor, (int)offset, origin);
    if (result < 0) {
        stream->error = 1;
        return -1;
    }
    stream->eof = 0;
    stream->pushback = -1;
    return 0;
}

long ftell(struct FILE *stream) {
    if (stream == 0) {
        return -1;
    }
    return (long)seek(stream->descriptor, 0, 1);
}

/* Standard input is the display line editor, not a host descriptor. The
 * descriptor-0 path serves the same bytes and newline/EOF behaviour as the
 * old getchar-only helper, so fread(stdin)/fgets(stdin)/getc(stdin) all see
 * the same logical stdin. */
static unsigned int standard_input_read(unsigned char *bytes,
                                        unsigned int capacity) {
    unsigned int got = 0;
    while (got < capacity) {
        const int character = standard_input_char();
        if (character < 0) {
            break;
        }
        bytes[got++] = (unsigned char)character;
    }
    return got;
}

unsigned int fread(void *buffer, unsigned int size, unsigned int count,
                   struct FILE *stream) {
    if (stream == 0 || buffer == 0 || size == 0 || count == 0) {
        return 0;
    }
    const unsigned int total = size * count;
    if (total == 0) {
        return 0;
    }
    unsigned char *bytes = (unsigned char *)buffer;
    unsigned int got = 0;
    if (stream->pushback >= 0) {
        bytes[got++] = (unsigned char)stream->pushback;
        stream->pushback = -1;
    }
    if (got < total) {
        if (stream->descriptor == 0) {
            const unsigned int more =
                standard_input_read(bytes + got, total - got);
            got += more;
            if (more == 0) {
                stream->eof = 1;
            }
        } else {
            const int result =
                read(stream->descriptor, bytes + got, (int)(total - got));
            if (result < 0) {
                stream->error = 1;
                return got / size;
            }
            if (result == 0) {
                stream->eof = 1;
            }
            got += (unsigned int)result;
        }
    }
    return got / size;
}

unsigned int fwrite(const void *buffer, unsigned int size, unsigned int count,
                    struct FILE *stream) {
    if (stream == 0 || size == 0 || count == 0) {
        return 0;
    }
    const unsigned int total = size * count;
    const int result = write(stream->descriptor, buffer, (int)total);
    if (result < 0) {
        stream->error = 1;
        return 0;
    }
    return (unsigned int)result / size;
}

int getc(struct FILE *stream) {
    if (stream == 0) {
        return -1;
    }
    if (stream->pushback >= 0) {
        const int value = stream->pushback;
        stream->pushback = -1;
        return value;
    }
    unsigned char value = 0;
    if (fread(&value, 1, 1, stream) != 1) {
        return -1;
    }
    return (int)value;
}

int ungetc(int character, struct FILE *stream) {
    if (stream == 0 || character < 0) {
        return -1;
    }
    stream->pushback = character & 0xFF;
    stream->eof = 0;
    return character & 0xFF;
}

int setvbuf(struct FILE *stream, char *buffer, int mode, unsigned int size) {
    (void)stream;
    (void)buffer;
    (void)mode;
    (void)size;
    return 0;
}

char *fgets(char *buffer, int size, struct FILE *stream) {
    if (buffer == 0 || size <= 0 || stream == 0) {
        return 0;
    }
    int index = 0;
    while (index + 1 < size) {
        const int character = getc(stream);
        if (character < 0) {
            break;
        }
        buffer[index++] = (char)character;
        if (character == '\n') {
            break;
        }
    }
    if (index == 0) {
        return 0;
    }
    buffer[index] = 0;
    return buffer;
}

int getdelim(char **line, unsigned int *capacity, int delimiter,
             struct FILE *stream) {
    if (line == 0 || capacity == 0 || stream == 0) {
        return -1;
    }
    if (*line == 0 || *capacity == 0) {
        if (*line == 0) {
            *capacity = 128;
            *line = (char *)malloc(*capacity);
            if (*line == 0) {
                return -1;
            }
        } else {
            /* A caller buffer with *capacity == 0 is still the caller's
             * allocation: grow it with realloc, never replace the pointer. */
            *capacity = 128;
            char *larger = (char *)realloc(*line, *capacity);
            if (larger == 0) {
                return -1;
            }
            *line = larger;
        }
    }
    unsigned int length = 0;
    for (;;) {
        const int character = getc(stream);
        if (character < 0) {
            if (length == 0) {
                return -1;
            }
            break;
        }
        if (length + 1 >= *capacity) {
            if (*capacity > 2147483647u) {
                return -1;
            }
            const unsigned int grown = *capacity * 2;
            if (grown <= *capacity) {
                return -1;
            }
            char *larger = (char *)realloc(*line, grown);
            if (larger == 0) {
                return -1;
            }
            *line = larger;
            *capacity = grown;
        }
        (*line)[length++] = (char)character;
        if (character == delimiter) {
            break;
        }
    }
    (*line)[length] = 0;
    return (int)length;
}

int getline(char **line, unsigned int *capacity, struct FILE *stream) {
    return getdelim(line, capacity, '\n', stream);
}

int vfprintf(struct FILE *stream, const char *format, va_list arguments) {
    if (stream == 0 || format == 0) {
        return -1;
    }
    va_list measure = arguments;
    const int length = vsnprintf(0, 0u, format, measure);
    if (length < 0) {
        return -1;
    }
    char *buffer = (char *)malloc((unsigned int)length + 1u);
    if (buffer == 0) {
        errno = ENOMEM;
        return -1;
    }
    vsnprintf(buffer, (unsigned int)length + 1u, format, arguments);
    const int written = (int)fwrite(buffer, 1, (unsigned int)length, stream);
    free(buffer);
    return written;
}

int fprintf(struct FILE *stream, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int result = vfprintf(stream, format, arguments);
    va_end(arguments);
    return result;
}

int vprintf(const char *format, va_list arguments) {
    return vfprintf(__krc_stdout_stream(), format, arguments);
}

int fgetc(struct FILE *stream) {
    return getc(stream);
}

int getchar(void) {
    if (__krc_stdin_stream()->descriptor == 0) {
        return standard_input_char();
    }
    return fgetc(__krc_stdin_stream());
}

int fputc(int character, struct FILE *stream) {
    const unsigned char value = (unsigned char)character;
    if (fwrite(&value, 1, 1, stream) != 1) {
        return -1;
    }
    return character;
}

int putchar(int character) {
    return fputc(character, __krc_stdout_stream());
}

int remove(const char *path) {
    return unlink(path);
}

static int scan_space(char character) {
    if (character == ' ' || character == '\t' || character == '\n' ||
        character == '\r' || character == 11 || character == 12) {
        return 1;
    }
    return 0;
}

static void skip_space(const char **cursor) {
    while (scan_space(**cursor)) {
        (*cursor)++;
    }
}

/* Scan one integer conversion. `width` counts sign, prefix and digits, as the
 * C field-width rule says. Base 0 detects 0x/0 prefixes and a leading zero;
 * an explicit base 16 accepts 0x only when a hex digit follows it. */
static int scan_integer(const char **cursor, int base, int width, long *value,
                        int *negative) {
    const char *text = *cursor;
    int sign = 1;
    int used = 0;
    if (width == 0 || used < width) {
        if (*text == '-') {
            sign = -1;
            text++;
            used++;
        } else if (*text == '+') {
            text++;
            used++;
        }
    }
    if (base == 0 || base == 16) {
        if ((width == 0 || used + 2 <= width) && text[0] == '0' &&
            (text[1] == 'x' || text[1] == 'X') && digit_value(text[2]) < 16) {
            base = 16;
            text += 2;
            used += 2;
        } else if (base == 0) {
            base = text[0] == '0' ? 8 : 10;
        }
    }
    long result = 0;
    int digits = 0;
    while (width == 0 || used < width) {
        const int digit = digit_value(*text);
        if (digit < 0 || digit >= base) {
            break;
        }
        result = result * base + digit;
        text++;
        used++;
        digits++;
    }
    if (digits == 0) {
        return 0;
    }
    *cursor = text;
    *value = sign * result;
    *negative = sign < 0;
    return 1;
}

static int scan_float(const char **cursor, int width, double *value) {
    char buffer[512];
    const char *text = *cursor;
    int limit = width == 0 ? (int)sizeof(buffer) - 1 : width;
    if (limit > (int)sizeof(buffer) - 1) {
        limit = (int)sizeof(buffer) - 1;
    }
    int length = 0;
    while (length < limit && text[length] != 0) {
        buffer[length] = text[length];
        length++;
    }
    buffer[length] = 0;
    char *end = 0;
    const double result = strtod(buffer, &end);
    if (end == buffer) {
        return 0;
    }
    *cursor = text + (end - buffer);
    *value = result;
    return 1;
}

static int scan_text(const char *input, const char *format,
                     va_list arguments) {
    const char *cursor = input;
    int assigned = 0;
    while (*format) {
        if (scan_space(*format)) {
            skip_space(&cursor);
            while (scan_space(*format)) {
                format++;
            }
            continue;
        }
        if (*format != '%') {
            if (*cursor != *format) {
                break;
            }
            cursor++;
            format++;
            continue;
        }
        format++;
        int suppress = 0;
        if (*format == '*') {
            suppress = 1;
            format++;
        }
        int width = 0;
        while (*format >= '0' && *format <= '9') {
            if (width < 1000000) {
                width = width * 10 + (*format - '0');
            }
            format++;
        }
        int length = 0; /* 0 none, 1 h, 2 hh, 3 l, 4 ll, 5 z/j/t, 6 L */
        if (*format == 'h') {
            format++;
            if (*format == 'h') {
                format++;
                length = 2;
            } else {
                length = 1;
            }
        } else if (*format == 'l') {
            format++;
            if (*format == 'l') {
                format++;
                length = 4;
            } else {
                length = 3;
            }
        } else if (*format == 'z' || *format == 'j' || *format == 't') {
            format++;
            length = 5;
        } else if (*format == 'L') {
            format++;
            length = 6;
        }
        const char conversion = *format;
        if (conversion == '%') {
            if (*cursor != '%') {
                break;
            }
            cursor++;
            format++;
            continue;
        }
        if (conversion == 0) {
            break;
        }
        format++;
        if (conversion == 'd' || conversion == 'i' || conversion == 'u' ||
            conversion == 'x' || conversion == 'X' || conversion == 'o') {
            skip_space(&cursor);
            const int base = conversion == 'x' || conversion == 'X' ? 16
                              : conversion == 'o' ? 8
                              : conversion == 'i' ? 0
                                                  : 10;
            long value = 0;
            int negative = 0;
            if (!scan_integer(&cursor, base, width, &value, &negative)) {
                break;
            }
            if (!suppress) {
                if (length == 1) {
                    *va_arg(arguments, short *) = (short)value;
                } else if (length == 2) {
                    *va_arg(arguments, signed char *) = (signed char)value;
                } else if (length >= 3) {
                    *va_arg(arguments, long *) = value;
                } else if (conversion == 'u' || conversion == 'x' ||
                           conversion == 'X' || conversion == 'o') {
                    *va_arg(arguments, unsigned int *) = (unsigned int)value;
                } else {
                    *va_arg(arguments, int *) = (int)value;
                }
                assigned++;
            }
        } else if (conversion == 'f' || conversion == 'e' || conversion == 'g' ||
                   conversion == 'E' || conversion == 'G') {
            skip_space(&cursor);
            double value = 0.0;
            if (!scan_float(&cursor, width, &value)) {
                break;
            }
            if (!suppress) {
                if (length >= 3) {
                    *va_arg(arguments, double *) = value;
                } else {
                    *va_arg(arguments, float *) = (float)value;
                }
                assigned++;
            }
        } else if (conversion == 's') {
            skip_space(&cursor);
            if (*cursor == 0) {
                break;
            }
            char *destination = suppress ? 0 : va_arg(arguments, char *);
            int copied = 0;
            while (*cursor != 0 && !scan_space(*cursor) &&
                   (width == 0 || copied < width)) {
                if (destination) {
                    destination[copied] = *cursor;
                }
                copied++;
                cursor++;
            }
            if (destination) {
                destination[copied] = 0;
                assigned++;
            }
        } else if (conversion == 'c') {
            const int count = width == 0 ? 1 : width;
            char *destination = suppress ? 0 : va_arg(arguments, char *);
            int copied = 0;
            while (copied < count && cursor[copied] != 0) {
                copied++;
            }
            if (copied < count) {
                break;
            }
            if (destination) {
                for (int index = 0; index < count; index++) {
                    destination[index] = cursor[index];
                }
                assigned++;
            }
            cursor += count;
        } else if (conversion == '[') {
            unsigned char set[256];
            for (int index = 0; index < 256; index++) {
                set[index] = 0;
            }
            int negate = 0;
            if (*format == '^') {
                negate = 1;
                format++;
            }
            int first = 1;
            while (*format != 0 && (*format != ']' || first)) {
                unsigned char low = (unsigned char)*format;
                first = 0;
                if (format[1] == '-' && format[2] != 0 && format[2] != ']') {
                    unsigned char high = (unsigned char)format[2];
                    if (high >= low) {
                        for (int value = low; value <= high; value++) {
                            set[value] = 1;
                        }
                    }
                    format += 3;
                } else {
                    set[low] = 1;
                    format++;
                }
            }
            if (*format != ']') {
                break;
            }
            format++;
            char *destination = suppress ? 0 : va_arg(arguments, char *);
            int copied = 0;
            while (*cursor != 0 && (width == 0 || copied < width)) {
                const int member = set[(unsigned char)*cursor] != 0;
                if ((negate && member) || (!negate && !member)) {
                    break;
                }
                if (destination) {
                    destination[copied] = *cursor;
                }
                copied++;
                cursor++;
            }
            if (copied == 0) {
                break;
            }
            if (destination) {
                destination[copied] = 0;
                assigned++;
            }
        } else {
            break;
        }
    }
    return assigned;
}

int sscanf(const char *input, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int assigned = scan_text(input, format, arguments);
    va_end(arguments);
    return assigned;
}

int vsscanf(const char *input, const char *format, va_list arguments) {
    return scan_text(input, format, arguments);
}

int vfscanf(struct FILE *stream, const char *format, va_list arguments) {
    if (stream == 0) {
        return -1;
    }
    /* Read the whole stream into a growing buffer: the old fixed 4096-byte
     * chunk silently discarded every later field, so a conversion after the
     * first 4095 bytes failed even though the data was there. */
    unsigned int capacity = 4096;
    unsigned int length = 0;
    char *buffer = (char *)malloc(capacity);
    if (buffer == 0) {
        return -1;
    }
    for (;;) {
        if (length + 1 >= capacity) {
            if (capacity > 2147483647u) {
                break;
            }
            const unsigned int grown = capacity * 2;
            char *larger = (char *)realloc(buffer, grown);
            if (larger == 0) {
                free(buffer);
                return -1;
            }
            buffer = larger;
            capacity = grown;
        }
        const unsigned int request = capacity - length - 1;
        const int got = (int)fread(buffer + length, 1, request, stream);
        if (got <= 0) {
            break;
        }
        length += (unsigned int)got;
        if ((unsigned int)got < request) {
            break;
        }
    }
    buffer[length] = 0;
    const int assigned = scan_text(buffer, format, arguments);
    free(buffer);
    return assigned;
}

int fscanf(struct FILE *stream, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int assigned = vfscanf(stream, format, arguments);
    va_end(arguments);
    return assigned;
}

int scanf(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int assigned = vfscanf(__krc_stdin_stream(), format, arguments);
    va_end(arguments);
    return assigned;
}

long time(long *result) {
    const long now = (long)sys_time();
    if (result != 0) {
        *result = now;
    }
    return now;
}

double difftime(long end, long beginning) {
    return (double)end - (double)beginning;
}

long clock(void) {
    return (long)sys_time() * 1000000L;
}

long labs(long value) {
    return value < 0 ? -value : value;
}

long long atoll(const char *text) {
    return strtoll(text, 0, 10);
}

long long strtoll(const char *text, char **end, int base) {
    int negative = 0;
    int overflow = 0;
    int invalid = 0;
    const unsigned long long value =
        integer_parse(text, end, base, &negative, &overflow, &invalid);
    if (invalid) {
        errno = EINVAL;
        return 0;
    }
    const unsigned long long limit =
        negative ? 9223372036854775808ULL : 9223372036854775807ULL;
    if (overflow || value > limit) {
        errno = ERANGE;
        return negative ? (-9223372036854775807LL - 1)
                        : 9223372036854775807LL;
    }
    if (negative) {
        if (value == 9223372036854775808ULL) {
            return -9223372036854775807LL - 1;
        }
        return -(long long)value;
    }
    return (long long)value;
}

unsigned long long strtoull(const char *text, char **end, int base) {
    int negative = 0;
    int overflow = 0;
    int invalid = 0;
    const unsigned long long value =
        integer_parse(text, end, base, &negative, &overflow, &invalid);
    if (invalid) {
        errno = EINVAL;
        return 0;
    }
    if (overflow) {
        errno = ERANGE;
        return 18446744073709551615ULL;
    }
    return negative ? 0ULL - value : value;
}

void _Exit(int status) {
    __krc_exit_now(status);
}

int isalpha(int character) {
    return (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z');
}

int isdigit(int character) {
    return character >= '0' && character <= '9';
}

int isalnum(int character) {
    return isalpha(character) || isdigit(character);
}

int isblank(int character) {
    return character == ' ' || character == '\t';
}

int iscntrl(int character) {
    return (character >= 0 && character < 32) || character == 127;
}

int isgraph(int character) {
    return character >= 33 && character <= 126;
}

int islower(int character) {
    return character >= 'a' && character <= 'z';
}

int isprint(int character) {
    return character >= 32 && character <= 126;
}

int ispunct(int character) {
    return isgraph(character) && !isalnum(character);
}

int isspace(int character) {
    return character == ' ' || (character >= 9 && character <= 13);
}

int isupper(int character) {
    return character >= 'A' && character <= 'Z';
}

int isxdigit(int character) {
    return isdigit(character) || (character >= 'a' && character <= 'f') ||
           (character >= 'A' && character <= 'F');
}

int tolower(int character) {
    return isupper(character) ? character + ('a' - 'A') : character;
}

int toupper(int character) {
    return islower(character) ? character - ('a' - 'A') : character;
}

double fmin(double left, double right) {
    return left < right ? left : right;
}

double fmax(double left, double right) {
    return left > right ? left : right;
}

int fputs(const char *text, struct FILE *stream) {
    const unsigned int length = strlen(text);
    if (fwrite(text, 1, length, stream) != length) {
        return -1;
    }
    return 0;
}

int putc(int character, struct FILE *stream) {
    return fputc(character, stream);
}

int setbuf(struct FILE *stream, char *buffer) {
    return setvbuf(stream, buffer, buffer == 0 ? 2 : 0, 1024);
}

int fgetpos(struct FILE *stream, long *position) {
    const long offset = ftell(stream);
    if (offset < 0) {
        return -1;
    }
    *position = offset;
    return 0;
}

int fsetpos(struct FILE *stream, const long *position) {
    return fseek(stream, *position, 0);
}

struct FILE *freopen(const char *path, const char *mode,
                    struct FILE *stream) {
    if (stream == 0) {
        return fopen(path, mode);
    }
    struct FILE *opened = fopen(path, mode);
    if (opened == 0) {
        return 0;
    }
    if (stream != __krc_stdin_stream() && stream != __krc_stdout_stream() &&
        stream != __krc_stderr_stream()) {
        (void)close(stream->descriptor);
        if (stream->temporary_path[0] != 0) {
            (void)unlink(stream->temporary_path);
        }
    }
    *stream = *opened;
    free(opened);
    return stream;
}

static void temporary_name(char *buffer) {
    unsigned int value = (unsigned int)sys_random();
    char digits[8];
    int count = 0;
    do {
        digits[count++] = (char)('0' + value % 10U);
        value /= 10U;
    } while (value != 0U);
    buffer[0] = 'k'; buffer[1] = 'r'; buffer[2] = '3'; buffer[3] = '2';
    buffer[4] = '_'; buffer[5] = 't'; buffer[6] = 'm'; buffer[7] = 'p'; buffer[8] = '_';
    int position = 9;
    while (count > 0) {
        buffer[position++] = digits[--count];
    }
    buffer[position] = 0;
}

struct FILE *tmpfile(void) {
    char path[32];
    temporary_name(path);
    struct FILE *stream = fopen(path, "wb+");
    if (stream != 0) {
        for (int index = 0; index < 32; index++) {
            stream->temporary_path[index] = path[index];
        }
    }
    return stream;
}

char *tmpnam(char *buffer) {
    static char storage[32];
    if (buffer == 0) {
        buffer = storage;
    }
    temporary_name(buffer);
    return buffer;
}

static long days_from_civil(long year, long month, long day) {
    year -= month <= 2 ? 1 : 0;
    const long era = (year >= 0 ? year : year - 399) / 400;
    const unsigned int year_of_era = (unsigned int)(year - era * 400);
    const unsigned int day_of_year =
        (153U * (unsigned int)(month + (month > 2 ? -3 : 9)) + 2U) / 5U +
        (unsigned int)day - 1U;
    const unsigned int day_of_era =
        year_of_era * 365U + year_of_era / 4U - year_of_era / 100U +
        day_of_year;
    return era * 146097L + (long)day_of_era - 719468L;
}

static void civil_from_days(long days, long *year, long *month, long *day) {
    days += 719468L;
    const long era = (days >= 0 ? days : days - 146096L) / 146097L;
    const unsigned int day_of_era = (unsigned int)(days - era * 146097L);
    const unsigned int year_of_era =
        (day_of_era - day_of_era / 1460U + day_of_era / 36524U -
         day_of_era / 146096U) /
        365U;
    const long result_year = (long)year_of_era + era * 400L;
    const unsigned int day_of_year =
        day_of_era -
        (365U * year_of_era + year_of_era / 4U - year_of_era / 100U);
    const unsigned int month_prime = (5U * day_of_year + 2U) / 153U;
    const unsigned int result_day =
        day_of_year - (153U * month_prime + 2U) / 5U + 1U;
    const unsigned int result_month =
        month_prime + (month_prime < 10U ? 3U : (unsigned int)-9);
    *year = result_year + (result_month <= 2U ? 1L : 0L);
    *month = (long)result_month;
    *day = (long)result_day;
}

static struct tm time_result;

struct tm *gmtime(const time_t *value) {
    if (value == 0) {
        return 0;
    }
    long seconds = (long)*value;
    long days = seconds / 86400L;
    long remainder = seconds % 86400L;
    if (remainder < 0) {
        remainder += 86400L;
        days--;
    }
    long year = 0;
    long month = 0;
    long day = 0;
    civil_from_days(days, &year, &month, &day);
    time_result.tm_sec = (int)(remainder % 60L);
    time_result.tm_min = (int)((remainder / 60L) % 60L);
    time_result.tm_hour = (int)(remainder / 3600L);
    time_result.tm_mday = (int)day;
    time_result.tm_mon = (int)month - 1;
    time_result.tm_year = (int)year - 1900;
    time_result.tm_wday = (int)((days + 4L) % 7L);
    if (time_result.tm_wday < 0) {
        time_result.tm_wday += 7;
    }
    time_result.tm_yday =
        (int)(days - days_from_civil(year, 1, 1));
    time_result.tm_isdst = 0;
    return &time_result;
}

struct tm *localtime(const time_t *value) {
    return gmtime(value);
}

time_t mktime(struct tm *value) {
    if (value == 0) {
        return -1;
    }
    /* Normalise an out-of-range month first, then let the civil-day and
       second arithmetic carry any out-of-range day/time fields. */
    long year = (long)value->tm_year + 1900L;
    long month = (long)value->tm_mon;
    long month_carry = month / 12L;
    long month_remainder = month % 12L;
    if (month_remainder < 0) {
        month_remainder += 12L;
        month_carry -= 1L;
    }
    year += month_carry;
    month = month_remainder;
    const long days = days_from_civil(year, month + 1L, 1L) +
                      ((long)value->tm_mday - 1L);
    const long seconds = days * 86400L + (long)value->tm_hour * 3600L +
                         (long)value->tm_min * 60L + (long)value->tm_sec;
    long day_number = seconds / 86400L;
    long within_day = seconds % 86400L;
    if (within_day < 0) {
        within_day += 86400L;
        day_number -= 1L;
    }
    long normal_year = 0;
    long normal_month = 0;
    long normal_day = 0;
    civil_from_days(day_number, &normal_year, &normal_month, &normal_day);
    value->tm_year = (int)(normal_year - 1900L);
    value->tm_mon = (int)(normal_month - 1L);
    value->tm_mday = (int)normal_day;
    value->tm_hour = (int)(within_day / 3600L);
    value->tm_min = (int)((within_day % 3600L) / 60L);
    value->tm_sec = (int)(within_day % 60L);
    long weekday = (day_number + 4L) % 7L;
    if (weekday < 0) {
        weekday += 7L;
    }
    value->tm_wday = (int)weekday;
    value->tm_yday =
        (int)(day_number - days_from_civil(normal_year, 1L, 1L));
    value->tm_isdst = 0;
    return (time_t)seconds;
}

static const char *const short_months[] = {"Jan", "Feb", "Mar", "Apr",
                                           "May", "Jun", "Jul", "Aug",
                                           "Sep", "Oct", "Nov", "Dec"};
static const char *const long_months[] = {
    "January", "February", "March",     "April",   "May",      "June",
    "July",    "August",   "September", "October", "November", "December"};
static const char *const short_days[] = {"Sun", "Mon", "Tue", "Wed",
                                         "Thu", "Fri", "Sat"};
static const char *const long_days[] = {"Sunday",   "Monday", "Tuesday",
                                        "Wednesday", "Thursday", "Friday",
                                        "Saturday"};

static void append_character(char *buffer, unsigned int size,
                            unsigned int *used, char character) {
    if (*used + 1 < size) {
        buffer[(*used)++] = character;
        buffer[*used] = 0;
    }
}

static void append_text(char *buffer, unsigned int size, unsigned int *used,
                        const char *text) {
    while (*text != 0 && *used + 1 < size) {
        buffer[(*used)++] = *text++;
    }
    buffer[*used] = 0;
}

static void append_number(char *buffer, unsigned int size, unsigned int *used,
                          long value, unsigned int width, char padding) {
    char digits[16];
    unsigned int count = 0;
    unsigned int magnitude =
        value < 0 ? (unsigned int)(-value) : (unsigned int)value;
    do {
        digits[count++] = (char)('0' + magnitude % 10U);
        magnitude /= 10U;
    } while (magnitude != 0);
    while (count < width) {
        digits[count++] = padding;
    }
    if (value < 0 && *used + 1 < size) {
        buffer[(*used)++] = '-';
    }
    while (count > 0 && *used + 1 < size) {
        buffer[(*used)++] = digits[--count];
    }
    buffer[*used] = 0;
}

static void append_format(char *buffer, unsigned int size, unsigned int *used,
                          const char *format, const struct tm *value) {
    const unsigned int available =
        *used < size ? size - *used : 0;
    *used += (unsigned int)strftime(buffer + *used, available, format, value);
}

size_t strftime(char *buffer, size_t size, const char *format,
                const struct tm *value) {
    if (buffer == 0 || size == 0 || format == 0 || value == 0) {
        return 0;
    }
    unsigned int used = 0;
    buffer[0] = 0;
    for (const char *cursor = format; *cursor != 0; ++cursor) {
        if (*cursor != '%') {
            append_character(buffer, (unsigned int)size, &used, *cursor);
            continue;
        }
        ++cursor;
        switch (*cursor) {
        case 'Y':
            append_number(buffer, (unsigned int)size, &used,
                          (long)value->tm_year + 1900L, 4, '0');
            break;
        case 'y':
            append_number(buffer, (unsigned int)size, &used,
                          ((long)value->tm_year + 1900L) % 100L, 2, '0');
            break;
        case 'm':
            append_number(buffer, (unsigned int)size, &used,
                          (long)value->tm_mon + 1L, 2, '0');
            break;
        case 'd':
            append_number(buffer, (unsigned int)size, &used,
                          (long)value->tm_mday, 2, '0');
            break;
        case 'e':
            append_number(buffer, (unsigned int)size, &used,
                          (long)value->tm_mday, 2, ' ');
            break;
        case 'H':
            append_number(buffer, (unsigned int)size, &used,
                          (long)value->tm_hour, 2, '0');
            break;
        case 'M':
            append_number(buffer, (unsigned int)size, &used,
                          (long)value->tm_min, 2, '0');
            break;
        case 'S':
            append_number(buffer, (unsigned int)size, &used,
                          (long)value->tm_sec, 2, '0');
            break;
        case 'j':
            append_number(buffer, (unsigned int)size, &used,
                          (long)value->tm_yday + 1L, 3, '0');
            break;
        case 'a':
            if (value->tm_wday >= 0 && value->tm_wday < 7) {
                append_text(buffer, (unsigned int)size, &used,
                            short_days[value->tm_wday]);
            }
            break;
        case 'A':
            if (value->tm_wday >= 0 && value->tm_wday < 7) {
                append_text(buffer, (unsigned int)size, &used,
                            long_days[value->tm_wday]);
            }
            break;
        case 'b':
            if (value->tm_mon >= 0 && value->tm_mon < 12) {
                append_text(buffer, (unsigned int)size, &used,
                            short_months[value->tm_mon]);
            }
            break;
        case 'B':
            if (value->tm_mon >= 0 && value->tm_mon < 12) {
                append_text(buffer, (unsigned int)size, &used,
                            long_months[value->tm_mon]);
            }
            break;
        case 'p':
            append_text(buffer, (unsigned int)size, &used,
                        value->tm_hour < 12 ? "AM" : "PM");
            break;
        case 'Z':
            append_text(buffer, (unsigned int)size, &used, "UTC");
            break;
        case 'z':
            append_text(buffer, (unsigned int)size, &used, "+0000");
            break;
        case 'C':
            append_number(buffer, (unsigned int)size, &used,
                          ((long)value->tm_year + 1900L) / 100L, 2, '0');
            break;
        case 'D':
            append_format(buffer, (unsigned int)size, &used, "%m/%d/%y", value);
            break;
        case 'h':
            if (value->tm_mon >= 0 && value->tm_mon < 12) {
                append_text(buffer, (unsigned int)size, &used,
                            short_months[value->tm_mon]);
            }
            break;
        case 'n':
            append_character(buffer, (unsigned int)size, &used, '\n');
            break;
        case 't':
            append_character(buffer, (unsigned int)size, &used, '\t');
            break;
        case 'F':
            append_format(buffer, (unsigned int)size, &used, "%Y-%m-%d", value);
            break;
        case 'T':
            append_format(buffer, (unsigned int)size, &used, "%H:%M:%S", value);
            break;
        case 'R':
            append_format(buffer, (unsigned int)size, &used, "%H:%M", value);
            break;
        case 'x':
            append_format(buffer, (unsigned int)size, &used, "%m/%d/%y", value);
            break;
        case 'c':
            append_format(buffer, (unsigned int)size, &used,
                          "%a %b %e %H:%M:%S %Y", value);
            break;
        case '%':
            append_text(buffer, (unsigned int)size, &used, "%");
            break;
        case 0:
            return used;
        default:
            append_text(buffer, (unsigned int)size, &used, "%");
            append_character(buffer, (unsigned int)size, &used, *cursor);
            break;
        }
    }
    return used;
}

char *asctime(const struct tm *value) {
    static char result[32];
    if (value == 0) {
        return 0;
    }
    strftime(result, sizeof(result), "%a %b %e %H:%M:%S %Y\n", value);
    return result;
}

char *ctime(const time_t *value) {
    return asctime(localtime(value));
}

void __krc_assert_fail(const char *expression, const char *file, int line) {
    fprintf(__krc_stderr_stream(), "assertion failed: %s (%s:%d)\n",
            expression, file, line);
    abort();
}

static int fold_case(int character) {
    if (character >= 'A' && character <= 'Z') {
        return character + ('a' - 'A');
    }
    return character;
}

int strcasecmp(const char *left, const char *right) {
    while (*left != 0 && *right != 0) {
        const int difference =
            fold_case((unsigned char)*left) - fold_case((unsigned char)*right);
        if (difference != 0) {
            return difference;
        }
        left++;
        right++;
    }
    return fold_case((unsigned char)*left) - fold_case((unsigned char)*right);
}

int strncasecmp(const char *left, const char *right, size_t count) {
    size_t index = 0;
    while (index < count && left[index] != 0 && right[index] != 0) {
        const int difference = fold_case((unsigned char)left[index]) -
                               fold_case((unsigned char)right[index]);
        if (difference != 0) {
            return difference;
        }
        index++;
    }
    if (index == count) {
        return 0;
    }
    return fold_case((unsigned char)left[index]) -
           fold_case((unsigned char)right[index]);
}

char *strsep(char **text, const char *delimiters) {
    if (text == 0 || *text == 0) {
        return 0;
    }
    char *start = *text;
    char *cursor = start;
    while (*cursor != 0) {
        if (character_in_set(*cursor, delimiters)) {
            *cursor = 0;
            *text = cursor + 1;
            return start;
        }
        cursor++;
    }
    *text = 0;
    return start;
}

int vdprintf(int descriptor, const char *format, va_list arguments) {
    va_list measure = arguments;
    const int length = vsnprintf(0, 0u, format, measure);
    if (length < 0) {
        return -1;
    }
    char *buffer = (char *)malloc((unsigned int)length + 1u);
    if (buffer == 0) {
        errno = ENOMEM;
        return -1;
    }
    vsnprintf(buffer, (unsigned int)length + 1u, format, arguments);
    const int count = write(descriptor, buffer, length);
    free(buffer);
    return count;
}

int dprintf(int descriptor, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int result = vdprintf(descriptor, format, arguments);
    va_end(arguments);
    return result;
}

struct FILE *fdopen(int descriptor, const char *mode) {
    (void)mode;
    if (descriptor < 0) {
        return 0;
    }
    struct FILE *stream = (struct FILE *)malloc(sizeof(struct FILE));
    if (stream == 0) {
        return 0;
    }
    stream->descriptor = descriptor;
    stream->eof = 0;
    stream->error = 0;
    stream->pushback = -1;
    stream->temporary_path[0] = 0;
    return stream;
}

int fileno(struct FILE *stream) {
    return stream == 0 ? -1 : stream->descriptor;
}

void *memmem(const void *haystack, unsigned int haystack_length,
             const void *needle, unsigned int needle_length) {
    const unsigned char *hay = (const unsigned char *)haystack;
    const unsigned char *pin = (const unsigned char *)needle;
    if (needle_length == 0) {
        return (void *)haystack;
    }
    if (haystack_length < needle_length) {
        return 0;
    }
    for (unsigned int index = 0; index + needle_length <= haystack_length;
         index++) {
        unsigned int offset = 0;
        while (offset < needle_length && hay[index + offset] == pin[offset]) {
            offset++;
        }
        if (offset == needle_length) {
            return (void *)(hay + index);
        }
    }
    return 0;
}

int strerror_r(int error, char *buffer, unsigned int size) {
    if (buffer == 0 || size == 0) {
        return -1;
    }
    const char *message = strerror(error);
    unsigned int index = 0;
    while (message[index] != 0 && index + 1 < size) {
        buffer[index] = message[index];
        index++;
    }
    buffer[index] = 0;
    return 0;
}

static char locale_empty[] = "";
static char locale_dot[] = ".";
static char locale_c[] = "C";

static struct lconv locale_info = {
    locale_dot, locale_empty, locale_empty, locale_empty, locale_empty,
    locale_dot, locale_empty, locale_empty, locale_empty, locale_empty,
    (char)127, (char)127, (char)127, (char)127, (char)127, (char)127,
    (char)127, (char)127, (char)127, (char)127, (char)127, (char)127,
    (char)127, (char)127
};

char *setlocale(int category, const char *locale) {
    (void)category;
    if (locale == 0) {
        return locale_c;
    }
    if (locale[0] == 0 || (locale[0] == 'C' && locale[1] == 0)) {
        return locale_c;
    }
    return 0;
}

struct lconv *localeconv(void) {
    return &locale_info;
}

struct environment_entry {
    char *name;
    char *value;
};

static struct environment_entry environment_table[16];
static int environment_count;

char *getenv(const char *name) {
    if (name == 0) {
        return 0;
    }
    for (int index = 0; index < environment_count; index++) {
        if (strcmp(environment_table[index].name, name) == 0) {
            return environment_table[index].value;
        }
    }
    return 0;
}

int setenv(const char *name, const char *value, int overwrite) {
    if (name == 0 || value == 0 || *name == 0) {
        return -1;
    }
    for (int index = 0; index < environment_count; index++) {
        if (strcmp(environment_table[index].name, name) == 0) {
            if (!overwrite) {
                return 0;
            }
            char *copy = strdup(value);
            if (copy == 0) {
                return -1;
            }
            free(environment_table[index].value);
            environment_table[index].value = copy;
            return 0;
        }
    }
    if (environment_count >= 16) {
        return -1;
    }
    char *name_copy = strdup(name);
    char *value_copy = strdup(value);
    if (name_copy == 0 || value_copy == 0) {
        free(name_copy);
        free(value_copy);
        return -1;
    }
    environment_table[environment_count].name = name_copy;
    environment_table[environment_count].value = value_copy;
    environment_count++;
    return 0;
}

int unsetenv(const char *name) {
    if (name == 0) {
        return -1;
    }
    for (int index = 0; index < environment_count; index++) {
        if (strcmp(environment_table[index].name, name) == 0) {
            free(environment_table[index].name);
            free(environment_table[index].value);
            environment_count--;
            environment_table[index] = environment_table[environment_count];
            return 0;
        }
    }
    return 0;
}

static void (*atexit_handlers[32])(void);
static int atexit_handler_count;

int atexit(void (*function)(void)) {
    if (function == 0 || atexit_handler_count >= 32) {
        return -1;
    }
    atexit_handlers[atexit_handler_count++] = function;
    return 0;
}

void __krc_run_atexit(void) {
    while (atexit_handler_count > 0) {
        atexit_handler_count--;
        atexit_handlers[atexit_handler_count]();
    }
}

static void (*quick_exit_handlers[16])(void);
static int quick_exit_handler_count;

int at_quick_exit(void (*function)(void)) {
    if (function == 0 || quick_exit_handler_count >= 16) {
        return -1;
    }
    quick_exit_handlers[quick_exit_handler_count++] = function;
    return 0;
}

void quick_exit(int status) {
    while (quick_exit_handler_count > 0) {
        quick_exit_handler_count--;
        quick_exit_handlers[quick_exit_handler_count]();
    }
    _Exit(status);
}

/* The timer page's TICKS register is the free-running retired-instruction
   counter; the device increments it on every tick, which is once per retired
   instruction on a single core. */
unsigned krc_cycles(void) {
    return *(volatile unsigned int *)(0xFFF00014u);
}
/*
 * Wide atomic objects (8-byte integers and later aggregate atomics) cannot use
 * the KR32 word LL/SC pair directly. The compiler brackets them with these
 * helpers; the lock table lives in the runtime so every translation unit in the
 * image shares it. Collisions serialise unrelated objects but preserve the
 * sequentially consistent contract.
 */
static int __krc_atomic_locks[64];

static int *__krc_atomic_lock_slot(void *address) {
    int index = (((int)address) >> 2) & 63;
    return &__krc_atomic_locks[index];
}

void __krc_atomic_lock(void *address) {
    int *lock = __krc_atomic_lock_slot(address);
    int expected = 0;
    while (!__atomic_compare_exchange_n(lock, &expected, 1, 0, 0, 0)) {
        expected = 0;
    }
}

void __krc_atomic_unlock(void *address) {
    int *lock = __krc_atomic_lock_slot(address);
    __atomic_store_n(lock, 0, 0);
}

/*
 * Aggregate atomic operations. An atomic struct or union is a byte image of
 * the value type; the compiler allocates a temporary of the value and calls
 * these helpers with the object's address and the image's size. The hash lock
 * is held across the whole copy or compare, so the operation is atomic with
 * respect to every other atomic access to the same object (and to other
 * objects that hash to the same slot).
 *
 * Compare-exchange compares value bits only. The compiler passes a byte mask
 * (`compare`) with a 1 bit for every bit that participates in the value
 * representation; padding bits -- whole padding bytes of a struct, bit-field
 * padding, and a union's trailing alignment padding -- have a 0 bit there and
 * do not take part in the comparison. On a match the whole desired image is
 * copied; on a mismatch the whole observed image is written through expected.
 */
static void __krc_atomic_copy_bytes(unsigned char *to, const unsigned char *from,
                                    unsigned size) {
    unsigned index = 0;
    while (index < size) {
        to[index] = from[index];
        index++;
    }
}

void __krc_atomic_load_bytes(void *object, void *out, unsigned size) {
    __krc_atomic_lock(object);
    __krc_atomic_copy_bytes((unsigned char *)out, (const unsigned char *)object,
                            size);
    __krc_atomic_unlock(object);
}

void __krc_atomic_store_bytes(void *object, const void *value, unsigned size) {
    __krc_atomic_lock(object);
    __krc_atomic_copy_bytes((unsigned char *)object, (const unsigned char *)value,
                            size);
    __krc_atomic_unlock(object);
}

void __krc_atomic_exchange_bytes(void *object, void *inout, unsigned size) {
    __krc_atomic_lock(object);
    unsigned char *object_bytes = (unsigned char *)object;
    unsigned char *value_bytes = (unsigned char *)inout;
    unsigned index = 0;
    while (index < size) {
        unsigned char saved = object_bytes[index];
        object_bytes[index] = value_bytes[index];
        value_bytes[index] = saved;
        index++;
    }
    __krc_atomic_unlock(object);
}

int __krc_atomic_compare_exchange_bytes(void *object, void *expected,
                                        const void *desired,
                                        const unsigned char *compare,
                                        unsigned size) {
    __krc_atomic_lock(object);
    unsigned char *object_bytes = (unsigned char *)object;
    unsigned char *expected_bytes = (unsigned char *)expected;
    const unsigned char *desired_bytes = (const unsigned char *)desired;
    unsigned index = 0;
    int equal = 1;
    while (index < size) {
        if (((object_bytes[index] ^ expected_bytes[index]) & compare[index]) != 0) {
            equal = 0;
            break;
        }
        index++;
    }
    if (equal) {
        __krc_atomic_copy_bytes(object_bytes, desired_bytes, size);
    } else {
        __krc_atomic_copy_bytes(expected_bytes, object_bytes, size);
    }
    __krc_atomic_unlock(object);
    return equal;
}
