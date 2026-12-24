/*
 * KR216 standard printf family: the complete formatter and its public entry
 * points. The catalog's required printf group selects this unit for the
 * standard/default choice; printf_minimal.c is the compact alternative.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "printf_internal.h"

void *memset(void *destination, int value, unsigned int count);
void __krc_negate64(unsigned int *value);
int __krc_file_write(int descriptor, const void *buffer, int count);

/*
 * printf fields. Width and precision are accumulated as unsigned int and
 * saturate at KRC_PRINTF_FIELD_LIMIT -- the largest positive 16-bit int -- so a
 * long digit run cannot wrap the field to a small width; `*` widths fold
 * INT_MIN through unsigned arithmetic instead of negating it. The conversions
 * are %%, %c, %s, %d/%i, %u, %o, %x/%X, %p, %f/%F, %e/%E, %g/%G, %a/%A and
 * %n, with h/hh/l/ll/z/j/t/L length modifiers and the - 0 + space # flags; %F
 * spells infinity and NaN in upper case. snprintf/sprintf/vsnprintf/vsprintf
 * share the same formatter through emit_char; vprintf/fprintf/vfprintf write
 * the display for the null stdout/stderr handles and a real FILE's descriptor
 * otherwise; dprintf/vdprintf write a descriptor directly. %n stores through
 * int, long, long long or signed char for the plain, l, ll and hh lengths
 * (h/z/j/t map to their 16- or 64-bit counterparts).
 */
/* The formatting engine writes through emit_char so the same conversions serve
 * printf (display) and snprintf/sprintf (a caller buffer). Only one output sink
 * is active at a time; KR216 is single-threaded and the runtime is not
 * reentrant. format_limit is the number of payload bytes the sink may take,
 * excluding the terminator. */
static char *format_buffer;
static char format_discard;
static unsigned int format_limit;
static unsigned int format_count;

static void emit_char(int character) {
    if (format_buffer == 0) {
        putchar(character);
        return;
    }
    if (format_count < format_limit) {
        format_buffer[format_count] = (char)character;
    }
    format_count++;
}

static void emit_repeat(int character, unsigned int count) {
    while (count > 0) {
        emit_char(character);
        count--;
    }
}

static void emit_chars(const char *text, unsigned int count) {
    for (unsigned int i = 0; i < count; i++) {
        emit_char(text[i]);
    }
}

static void emit_reverse(const char *digits, unsigned int count) {
    while (count > 0) {
        count--;
        emit_char(digits[count]);
    }
}
#define KRC_PRINTF_FIELD_LIMIT 32767u
/* %f prints at most this many fractional digits. The fixed-point conversion
 * below multiplies the 53-bit significand by 5^precision in 16-bit limbs;
 * 5^15 (30,517,578,125) fits the three-limb powers in five_power_table and the
 * four-limb significand, and 15 is also the cap the family print_fixed
 * applies. */
#define KRC_PRINTF_FLOAT_PRECISION_LIMIT 15u

#define KRC_PRINT_LEFT 0x01u
#define KRC_PRINT_ZERO 0x02u
#define KRC_PRINT_PLUS 0x04u
#define KRC_PRINT_SPACE 0x08u
#define KRC_PRINT_ALT 0x10u
/* Internal only: %F selects the upper-case infinity and NaN spellings. */
#define KRC_PRINT_UPPER 0x20u
/* Internal only: %g drops trailing fraction zeros (unless '#'). */
#define KRC_PRINT_TRIM 0x40u

static char hex_digit(unsigned int digit, int uppercase) {
    if (digit < 10) {
        return (char)('0' + digit);
    }
    return (char)((uppercase ? 'A' : 'a') + digit - 10);
}

static int format_sign(int negative, unsigned int flags) {
    if (negative) {
        return '-';
    }
    if ((flags & KRC_PRINT_PLUS) != 0) {
        return '+';
    }
    if ((flags & KRC_PRINT_SPACE) != 0) {
        return ' ';
    }
    return 0;
}

/* Collect the digits of one value least-significant first and return how many
 * there are. A zero value is one '0' unless a precision of zero suppresses it.
 * The bases are 8, 10 and 16; `uppercase` selects A-F or a-f for hex. */
static unsigned int collect_unsigned(unsigned int value, unsigned int base,
                                     unsigned int precision, int precision_set,
                                     int uppercase, char *digits) {
    unsigned int count = 0;
    if (value == 0) {
        if (precision_set && precision == 0) {
            return 0;
        }
        digits[count++] = '0';
        return count;
    }
    while (value != 0) {
        digits[count++] = hex_digit(value % base, uppercase);
        value /= base;
    }
    return count;
}

static unsigned int collect_unsigned_long(unsigned long value, unsigned int base,
                                          unsigned int precision, int precision_set,
                                          int uppercase, char *digits) {
    unsigned int count = 0;
    if (value == 0) {
        if (precision_set && precision == 0) {
            return 0;
        }
        digits[count++] = '0';
        return count;
    }
    while (value != 0) {
        digits[count++] = hex_digit((unsigned int)(value % base), uppercase);
        value /= base;
    }
    return count;
}

static unsigned int collect_unsigned_long_long(unsigned long long value,
                                               unsigned int base,
                                               unsigned int precision,
                                               int precision_set, int uppercase,
                                               char *digits) {
    unsigned int words[4];
    unsigned int *source = (unsigned int *)&value;
    int i = 0;
    while (i < 4) {
        words[i] = source[i];
        i++;
    }
    unsigned int bytes[8];
    i = 0;
    while (i < 8) {
        bytes[i] = (words[i / 2] >> ((i % 2) * 8)) & 0xFFu;
        i++;
    }
    int non_zero = 0;
    i = 7;
    while (i >= 0) {
        if (bytes[i] != 0) non_zero = 1;
        i--;
    }
    if (non_zero == 0) {
        if (precision_set && precision == 0) {
            return 0;
        }
        digits[0] = '0';
        return 1;
    }
    /* Repeated division of the eight little-endian bytes by the base. A 16-bit
       unsigned int holds the running value: remainder < 16, so
       remainder * 256 + 255 stays below 4096. */
    unsigned int count = 0;
    while (non_zero != 0) {
        unsigned int remainder = 0;
        int byte = 7;
        while (byte >= 0) {
            const unsigned int current = remainder * 256 + bytes[byte];
            bytes[byte] = current / base;
            remainder = current % base;
            byte--;
        }
        digits[count++] = hex_digit(remainder, uppercase);
        non_zero = 0;
        byte = 7;
        while (byte >= 0) {
            if (bytes[byte] != 0) non_zero = 1;
            byte--;
        }
    }
    return count;
}

/* Emit one integer field: padding and sign go before the precision zeros and
 * then the collected digits, in the order C requires. `prefix_kind` is 0 for
 * none, 1 for the 0x of %#x and 2 for the 0X of %#X; `minimum_digits` is the
 * precision, or the alternate-form minimum for %#o. The 0 flag is honoured only
 * when no precision was written. */
static unsigned int emit_field(const char *digits, unsigned int count,
                               int negative, int prefix_kind, unsigned int flags,
                               unsigned int width, unsigned int minimum_digits,
                               int precision_set) {
    char sign = format_sign(negative, flags);
    unsigned int zeros = 0;
    unsigned int padding = 0;
    unsigned int body = 0;
    unsigned int written = 0;
    if (minimum_digits > count) {
        zeros = minimum_digits - count;
    }
    body = (unsigned int)(sign != 0) + (prefix_kind != 0 ? 2u : 0u) + zeros +
           count;
    if (width > body) {
        padding = width - body;
    }
    if ((flags & KRC_PRINT_LEFT) == 0 &&
        ((flags & KRC_PRINT_ZERO) == 0 || precision_set)) {
        emit_repeat(' ', padding);
        written += padding;
    }
    if (sign != 0) {
        emit_char(sign);
        written++;
    }
    if (prefix_kind != 0) {
        emit_char('0');
        emit_char(prefix_kind == 1 ? 'x' : 'X');
        written += 2;
    }
    if ((flags & KRC_PRINT_LEFT) == 0 &&
        (flags & KRC_PRINT_ZERO) != 0 && precision_set == 0) {
        emit_repeat('0', padding);
        written += padding;
    }
    emit_repeat('0', zeros);
    written += zeros;
    emit_reverse(digits, count);
    written += count;
    if ((flags & KRC_PRINT_LEFT) != 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    return written;
}

/* The family runtime prints "(null)" for a null %s. The text is a file-scope
 * array of character constants rather than a string literal: KR216 gives each
 * object its own .str.0 symbol, so a literal in the runtime would collide with
 * the program's first literal at link time, and a function-local static would
 * add a __static_guard symbol that collides the same way with a C++ program. */
static const char null_text[] = {'(', 'n', 'u', 'l', 'l', ')', 0};

/* Emit one %s field: a precision limits how many characters are read from the
 * string; a width pads with spaces on the side the left flag selects. */
static unsigned int emit_text(const char *text, unsigned int flags,
                              unsigned int width, unsigned int precision,
                              int precision_set) {
    unsigned int length = 0;
    unsigned int padding = 0;
    unsigned int written = 0;
    if (text == 0) {
        text = null_text;
    }
    while (text[length] != 0 && (precision_set == 0 || length < precision)) {
        length++;
    }
    if (width > length) {
        padding = width - length;
    }
    if ((flags & KRC_PRINT_LEFT) == 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    emit_chars(text, length);
    written += length;
    if ((flags & KRC_PRINT_LEFT) != 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    return written;
}

static unsigned int emit_character(int character, unsigned int flags,
                                   unsigned int width) {
    unsigned int padding = width > 1u ? width - 1u : 0u;
    unsigned int written = 0;
    if ((flags & KRC_PRINT_LEFT) == 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    emit_char(character);
    written++;
    if ((flags & KRC_PRINT_LEFT) != 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    return written;
}

/* The spellings are arrays of character constants for the same reason as
 * null_text: a string literal in the runtime would collide with the program's
 * .str.0 symbol, and a function-local static would add a colliding guard. */
static const char infinity_text[] = {'i', 'n', 'f', 0};
static const char not_a_number_text[] = {'n', 'a', 'n', 0};
static const char uppercase_infinity_text[] = {'I', 'N', 'F', 0};
static const char uppercase_not_a_number_text[] = {'N', 'A', 'N', 0};

/* Emit a three-character infinity or NaN with the sign and width rules for
 * floating conversions; the 0 flag is ignored, so padding is always spaces. */
static unsigned int emit_special(const char *text, int negative,
                                 unsigned int flags, unsigned int width) {
    char sign = format_sign(negative, flags);
    unsigned int padding = 0;
    unsigned int written = 0;
    unsigned int body = 0;
    body = 3u + (unsigned int)(sign != 0);
    if (width > body) {
        padding = width - body;
    }
    if ((flags & KRC_PRINT_LEFT) == 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    if (sign != 0) {
        emit_char(sign);
        written++;
    }
    emit_chars(text, 3u);
    written += 3u;
    if ((flags & KRC_PRINT_LEFT) != 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    return written;
}

/* Drop trailing fraction zeros from a fixed-point or mantissa digit string
 * (unless the alternate form keeps them) so %g can pass the result to the
 * normal float padding code. */
static void trim_float_digits(const char **digits, unsigned int *count,
                              unsigned int *precision) {
    unsigned int zeros = 0;
    while (zeros < *precision) {
        if (zeros < *count && (*digits)[zeros] != '0') {
            break;
        }
        zeros++;
    }
    if (zeros > 0) {
        const unsigned int drop = zeros < *count ? zeros : *count;
        *digits += drop;
        *count -= drop;
        *precision -= zeros;
    }
}

/* Emit a fixed-point field. `digits` holds the decimal digits of
 * round(|value| * 10^precision) least-significant first, and `count` is how
 * many there are; the last `precision` digits are the fractional part. A value
 * whose scaled form has fewer than `precision` digits gets leading fractional
 * zeros, and a zero integer part is printed as a single '0'. For floats the 0
 * flag pads with zeros after the sign even when a precision is present. */
static unsigned int emit_float_field(const char *digits, unsigned int count,
                                     int negative, unsigned int flags,
                                     unsigned int width, unsigned int precision,
                                     int alternate) {
    char sign = format_sign(negative, flags);
    unsigned int integer_digits = 1;
    unsigned int leading_frac_zeros = 0;
    unsigned int point = 0;
    unsigned int body = 0;
    unsigned int padding = 0;
    unsigned int written = 0;
    const int zero_pad = (flags & KRC_PRINT_LEFT) == 0 &&
                         (flags & KRC_PRINT_ZERO) != 0;
    if ((flags & KRC_PRINT_TRIM) != 0 && alternate == 0) {
        trim_float_digits(&digits, &count, &precision);
    }
    if (count > precision) {
        integer_digits = count - precision;
    } else {
        leading_frac_zeros = precision - count;
    }
    if (precision > 0 || alternate) {
        point = 1;
    }
    body = (unsigned int)(sign != 0) + integer_digits + point + precision;
    if (width > body) {
        padding = width - body;
    }
    if ((flags & KRC_PRINT_LEFT) == 0 && zero_pad == 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    if (sign != 0) {
        emit_char(sign);
        written++;
    }
    if (zero_pad) {
        emit_repeat('0', padding);
        written += padding;
    }
    if (count > precision) {
        emit_reverse(digits + precision, count - precision);
        written += count - precision;
    } else {
        emit_char('0');
        written++;
    }
    if (point != 0) {
        emit_char('.');
        written++;
    }
    if (precision > 0) {
        emit_repeat('0', leading_frac_zeros);
        written += leading_frac_zeros;
        const unsigned int fractional =
            count > precision ? precision : count;
        emit_reverse(digits, fractional);
        written += fractional;
    }
    if ((flags & KRC_PRINT_LEFT) != 0) {
        emit_repeat(' ', padding);
        written += padding;
    }
    return written;
}


/* Multiply two 16-bit values, add a 16-bit addend, and split the 32-bit result
 * into its low and high words. The helper is kept for code size, not for
 * correctness: the 32-bit multiply lowering is correct since G-237, but
 * inlining the two call sites made emit_float 594 bytes larger (a net +398
 * bytes after dropping this 196-byte helper) in the startrek image. */
static unsigned int multiply_add_16(unsigned int left, unsigned int right,
                                    unsigned int addend,
                                    unsigned int *high) {
    const unsigned long result = (unsigned long)left * right + addend;
    *high = (unsigned int)(result >> 16);
    return (unsigned int)(result & 0xFFFFu);
}

/* Convert the big scaled integer to decimal digits (least-significant first)
 * four at a time; return the significant digit count. `scaled` is destroyed. */
static unsigned int float_decimal_from_scaled(unsigned int *float_scaled,
                                              char *float_decimal) {
    int top = 79;
    while (top > 0 && float_scaled[top] == 0) {
        top--;
    }
    unsigned int digit_count = 0;
    if (top == 0 && float_scaled[0] == 0) {
        float_decimal[0] = '0';
        return 1;
    }
    for (;;) {
        unsigned int remainder = 0;
        for (int i = top; i >= 0; i--) {
            const unsigned long current =
                ((unsigned long)remainder << 16) | float_scaled[i];
            float_scaled[i] = (unsigned int)(current / 10UL);
            remainder = (unsigned int)(current % 10UL);
        }
        float_decimal[digit_count++] = (char)('0' + remainder);
        while (top > 0 && float_scaled[top] == 0) {
            top--;
        }
        if (top == 0 && float_scaled[0] == 0) {
            break;
        }
    }
    while (digit_count > 1 && float_decimal[digit_count - 1] == '0') {
        digit_count--;
    }
    return digit_count;
}

/* 5^p for p = 0..18, three little-endian 16-bit limbs each. %g can ask for up
 * to 18 fractional digits (precision 15 with exponent -4..-1). The table is
 * smaller than computing the power in a loop. */
static const unsigned int five_power_table[57] = {
    1u, 0u, 0u, 5u, 0u, 0u, 25u, 0u,
    0u, 125u, 0u, 0u, 625u, 0u, 0u, 3125u,
    0u, 0u, 15625u, 0u, 0u, 12589u, 1u, 0u,
    62945u, 5u, 0u, 52581u, 29u, 0u, 761u, 149u,
    0u, 3805u, 745u, 0u, 19025u, 3725u, 0u, 29589u,
    18626u, 0u, 16873u, 27596u, 1u, 18829u, 6909u, 7u,
    28609u, 34546u, 35u, 11973u, 41660u, 177u, 59865u, 11692u, 888u,
};

/* Half of one unit in the last decimal place for 0..15 fractional digits;
 * %e/%g use it to detect a mantissa rounding up to 10.0. */
static const double half_decimal_table[16] = {
    0.5, 0.05, 0.005, 0.0005, 0.00005, 0.000005, 0.0000005, 0.00000005,
    0.000000005, 0.0000000005, 0.00000000005, 0.000000000005,
    0.0000000000005, 0.00000000000005, 0.000000000000005,
    0.0000000000000005,
};

/*
 * Fixed-point %f. The double is decomposed into its 53-bit significand m and
 * binary exponent e (a finite value is m * 2^e), and
 *
 *     |value| * 10^precision = m * 5^precision * 2^(e + precision)
 *
 * is computed exactly in 16-bit limbs. A nonnegative shift of the product is
 * the exact integer to print; a negative shift divides it by 2^k with
 * round-half-to-even on the dropped bits. The decimal digits of that integer
 * are extracted four at a time by repeated division by 10000, so the printed
 * value is the correctly rounded decimal expansion of the binary double, not a
 * double-arithmetic approximation, for every finite magnitude and precision up
 * to KRC_PRINTF_FLOAT_PRECISION_LIMIT. Infinity and NaN are read from the
 * exponent bits before any arithmetic.
 *
 * The working buffers are local to this function rather than file-scope .bss:
 * a program that uses printf but never calls %f should not carry 550 bytes of
 * image data, and startrek's 64 KiB layout has no room for it. The buffers use
 * about 1.4 KiB of stack only while %f runs.
 */
/* Scale the product by 2^shift into the 80-limb scaled integer. */
static void float_shift_left(const unsigned int *float_product, int shift,
                             unsigned int *float_scaled) {
    const int word_shift = shift / 16;
    const int bit_shift = shift % 16;
    for (int i = 0; i < 9; i++) {
        if (float_product[i] == 0) {
            continue;
        }
        const unsigned long moved = (unsigned long)float_product[i] << bit_shift;
        if (i + word_shift < 80) {
            float_scaled[i + word_shift] |= (unsigned int)(moved & 0xFFFFu);
        }
        if (bit_shift != 0 && i + word_shift + 1 < 80) {
            float_scaled[i + word_shift + 1] |= (unsigned int)(moved >> 16);
        }
    }
}

/* Divide the product by 2^right into the low limbs of the scaled integer. */
static void float_shift_right_bits(const unsigned int *float_product, int right,
                                   unsigned int *float_scaled) {
    const int word_shift = right / 16;
    const int bit_shift = right % 16;
    for (int i = 0; i < 9; i++) {
        const int source_index = i + word_shift;
        unsigned long moved = 0;
        if (source_index < 9) {
            moved = (unsigned long)float_product[source_index] >> bit_shift;
            if (bit_shift != 0 && source_index + 1 < 9) {
                moved |= (unsigned long)float_product[source_index + 1]
                         << (16 - bit_shift);
            }
        }
        float_scaled[i] = (unsigned int)(moved & 0xFFFFu);
    }
}

/* Round the right-shifted result half-to-even on the dropped bits: bit right-1
 * is the half bit and the lower bits are sticky. */
static void float_round_right(const unsigned int *float_product, int right,
                              unsigned int *float_scaled) {
    const int bit_index = right - 1;
    int round_bit = 0;
    int sticky = 0;
    if (bit_index >= 0 && bit_index < 9 * 16) {
        const int sticky_word = bit_index / 16;
        const int sticky_bit = bit_index % 16;
        round_bit = (float_product[sticky_word] >> sticky_bit) & 1;
        for (int limb = 0; limb < sticky_word; limb++) {
            if (float_product[limb] != 0) {
                sticky = 1;
            }
        }
        if (sticky_bit > 0 &&
            (float_product[sticky_word] & ((1u << sticky_bit) - 1u)) != 0) {
            sticky = 1;
        }
    }
    if (round_bit != 0 && (sticky != 0 || (float_scaled[0] & 1u) != 0)) {
        unsigned int carry = 1;
        for (int i = 0; i < 10 && carry != 0; i++) {
            const unsigned int old = float_scaled[i];
            float_scaled[i] = (unsigned int)(old + carry);
            carry = float_scaled[i] < old ? 1u : 0u;
        }
    }
}

static void float_shift_right(const unsigned int *float_product, int right,
                              unsigned int *float_scaled) {
    float_shift_right_bits(float_product, right, float_scaled);
    float_round_right(float_product, right, float_scaled);
}

/* Scale the product by 2^(binary_exponent + precision) into scaled, rounding
 * half-to-even when the shift is right. */
static void float_shift_round(const unsigned int *float_product,
                              int binary_exponent, unsigned int precision,
                              unsigned int *float_scaled) {
    memset(float_scaled, 0, 80 * sizeof(unsigned int));
    const int shift = binary_exponent + (int)precision;
    if (shift >= 0) {
        float_shift_left(float_product, shift, float_scaled);
    } else {
        float_shift_right(float_product, 0 - shift, float_scaled);
    }
}

/* Multiply the 53-bit significand by 5^precision into a nine-limb product. */
static void float_multiply_power(const unsigned int *float_mantissa,
                                 unsigned int precision,
                                 unsigned int *float_product) {
    memset(float_product, 0, 9 * sizeof(unsigned int));
    for (int i = 0; i < 4; i++) {
        unsigned int carry = 0;
        for (int limb = 0; limb < 3; limb++) {
            unsigned int high = 0;
            const unsigned int low = multiply_add_16(
                float_mantissa[i], five_power_table[precision * 3 + limb],
                float_product[i + limb], &high);
            unsigned int sum = low + carry;
            if (sum < low) {
                high++;
            }
            float_product[i + limb] = sum;
            carry = high;
        }
        int carry_index = i + 3;
        while (carry != 0 && carry_index < 9) {
            const unsigned int sum = float_product[carry_index] + carry;
            carry = sum < float_product[carry_index] ? 1u : 0u;
            float_product[carry_index] = sum;
            carry_index++;
        }
    }
}

static unsigned int emit_float(double value, unsigned int flags,
                               unsigned int width, unsigned int precision) {
    unsigned int float_mantissa[4];
    unsigned int float_product[9];
    unsigned int float_scaled[80];
    char float_decimal[340];
    unsigned int *source = (unsigned int *)&value;
    const unsigned int word0 = source[0];
    const unsigned int word1 = source[1];
    const unsigned int word2 = source[2];
    const unsigned int word3 = source[3];
    const int negative = (word3 >> 15) & 1;
    const unsigned int exponent = (word3 >> 4) & 0x7FFu;
    const unsigned int mantissa_bits = word0 | word1 | word2 | (word3 & 0xFu);
    if (exponent == 0x7FFu) {
        /* An if/else, not a ternary: KR216's conditional lowering mis-types
           an array-valued select, and the two spellings are arrays. */
        const char *text;
        if (mantissa_bits != 0) {
            text = not_a_number_text;
            if ((flags & KRC_PRINT_UPPER) != 0) {
                text = uppercase_not_a_number_text;
            }
        } else {
            text = infinity_text;
            if ((flags & KRC_PRINT_UPPER) != 0) {
                text = uppercase_infinity_text;
            }
        }
        return emit_special(text, negative, flags, width);
    }
    float_mantissa[0] = word0;
    float_mantissa[1] = word1;
    float_mantissa[2] = word2;
    float_mantissa[3] = word3 & 0xFu;
    int binary_exponent;
    if (exponent == 0) {
        binary_exponent = -1074;
    } else {
        float_mantissa[3] |= 0x10u;
        binary_exponent = (int)exponent - 1075;
    }
    float_multiply_power(float_mantissa, precision, float_product);

    float_shift_round(float_product, binary_exponent, precision, float_scaled);

    const unsigned int digit_count =
        float_decimal_from_scaled(float_scaled, float_decimal);
    return emit_float_field(float_decimal, digit_count, negative, flags, width,
                            precision, (flags & KRC_PRINT_ALT) != 0);
}

/* Emit a normalized mantissa plus the e+dd suffix. The width is reduced by
 * the suffix for right-aligned fields; left-aligned fields print the suffix
 * before their trailing spaces. */
static unsigned int emit_exp_body(double mantissa, unsigned int flags,
                                  unsigned int width, unsigned int precision,
                                  int exponent, int upper) {
    const unsigned int eabs =
        exponent < 0 ? (unsigned int)(0 - exponent) : (unsigned int)exponent;
    const unsigned int suffix = 2u + (eabs >= 100u ? 3u : 2u);
    unsigned int written = 0;
    if ((flags & KRC_PRINT_LEFT) != 0) {
        written = emit_float(mantissa,
                             flags & ~(KRC_PRINT_LEFT | KRC_PRINT_ZERO), 0u,
                             precision);
    } else {
        written = emit_float(mantissa, flags,
                             width > suffix ? width - suffix : 0u, precision);
    }
    emit_char(upper ? 'E' : 'e');
    emit_char(exponent < 0 ? '-' : '+');
    unsigned int divisor = eabs >= 100u ? 100u : 10u;
    while (divisor != 0u) {
        emit_char((char)('0' + (eabs / divisor) % 10u));
        divisor /= 10u;
    }
    written += suffix;
    if ((flags & KRC_PRINT_LEFT) != 0) {
        if (width > written) {
            emit_repeat(' ', width - written);
            written = width;
        }
    }
    return written;
}

/* Move a finite double into [1, 10) and return its magnitude; set the decimal
 * exponent and sign, and fold a rounding carry at the requested precision
 * into the exponent. */
static double float_normalize(double magnitude, int *exponent_out,
                              unsigned int precision) {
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
        if (magnitude >= 10.0 - half_decimal_table[precision]) {
            magnitude = magnitude / 10.0;
            exponent++;
        }
    }
    *exponent_out = exponent;
    return magnitude;
}

static double float_to_mantissa(double value, int *exponent_out,
                                int *negative_out, unsigned int precision) {
    unsigned int *source = (unsigned int *)&value;
    const int negative = (source[3] >> 15) & 1;
    *negative_out = negative;
    return float_normalize(negative ? 0.0 - value : value, exponent_out,
                           precision);
}

/* %e/%E/%g/%G share double normalization and the fixed emitter's mantissa
 * rounding. %g picks scientific notation outside [-4, precision), trims
 * trailing zeros unless '#', and uses a fixed field with the computed
 * fractional precision in the other case. */
static unsigned int emit_exponent_general(double value, unsigned int flags,
                                          unsigned int width,
                                          unsigned int precision,
                                          char conversion) {
    const int upper = conversion == 'E' || conversion == 'G';
    const int general = conversion == 'g' || conversion == 'G';
    unsigned int *source = (unsigned int *)&value;
    if (((source[3] >> 4) & 0x7FFu) == 0x7FFu) {
        return emit_float(value, flags | (upper ? KRC_PRINT_UPPER : 0u), width,
                          precision);
    }
    const unsigned int mantissa_precision = general ? precision - 1u : precision;
    int negative = 0;
    int exponent = 0;
    const double magnitude = float_to_mantissa(
        value, &exponent, &negative, mantissa_precision);
    double mantissa = magnitude;
    if (negative) {
        mantissa = 0.0 - magnitude;
    }
    if (magnitude == 0.0) {
        mantissa = value;
    }
    if (general) {
        if (exponent < -4 || exponent >= (int)precision) {
            if ((flags & KRC_PRINT_ALT) == 0) {
                flags |= KRC_PRINT_TRIM;
            }
            return emit_exp_body(mantissa, flags, width, mantissa_precision,
                                 exponent, upper);
        }
        const unsigned int fraction =
            (unsigned int)((int)precision - 1 - exponent);
        if ((flags & KRC_PRINT_ALT) == 0) {
            flags |= KRC_PRINT_TRIM;
        }
        return emit_float(value, flags, width, fraction);
    }
    return emit_exp_body(mantissa, flags, width, precision, exponent, upper);
}

/* Extract the 13 fraction nibbles of a double, most significant first. */
static void hex_float_nibbles(const unsigned int *source,
                              unsigned char *nibbles) {
    for (int i = 0; i < 13; i++) {
        const int bitpos = 48 - 4 * i;
        const int word_index = bitpos / 16;
        unsigned int word = source[word_index];
        if (word_index == 3) {
            word &= 0xFu;
        }
        nibbles[i] =
            (unsigned char)((word >> (bitpos % 16)) & 0xFu);
    }
}

/* Round the kept fraction nibbles half-to-even at `kept`; carry into the
 * leading hex digit when the kept nibbles were all f. */
static void hex_float_round(unsigned char *nibbles, unsigned int kept,
                            unsigned int *leading) {
    const unsigned int first = nibbles[kept];
    int round_up = 0;
    if (first > 8u) {
        round_up = 1;
    } else if (first == 8u) {
        int sticky = 0;
        for (unsigned int j = kept + 1u; j < 13u; j++) {
            if (nibbles[j] != 0) {
                sticky = 1;
            }
        }
        const unsigned int last =
            kept > 0u ? (unsigned int)nibbles[kept - 1u] : *leading;
        if (sticky != 0 || (last & 1u) != 0) {
            round_up = 1;
        }
    }
    if (round_up != 0) {
        unsigned int j = kept;
        unsigned int carry = 1;
        while (j > 0u && carry != 0) {
            j--;
            const unsigned int digit = (unsigned int)nibbles[j] + carry;
            carry = digit >> 4;
            nibbles[j] = (unsigned char)(digit & 0xFu);
        }
        *leading += carry;
    }
}

/* Append the p-exponent (at least one decimal digit) to a hex float body. */
static unsigned int hex_float_exponent(char *out, unsigned int length,
                                       int exponent, int upper) {
    out[length++] = upper ? 'P' : 'p';
    out[length++] = exponent < 0 ? '-' : '+';
    const unsigned int eabs =
        exponent < 0 ? (unsigned int)(0 - exponent) : (unsigned int)exponent;
    unsigned int divisor = 1u;
    while (eabs / divisor >= 10u) {
        divisor *= 10u;
    }
    for (;;) {
        out[length++] = (char)('0' + (eabs / divisor) % 10u);
        if (divisor == 1u) {
            break;
        }
        divisor /= 10u;
    }
    out[length] = 0;
    return length;
}

/* Build the unpadded %a/%A body: sign, 0x prefix, leading nibble, fraction and
 * p-exponent. Returns its length (without NUL). */
static unsigned int hex_float_body(char *out, const unsigned char *nibbles,
                                   unsigned int kept, unsigned int leading,
                                   int exponent, int negative,
                                   unsigned int flags, int upper) {
    unsigned int length = 0;
    const char sign = format_sign(negative, flags);
    if (sign != 0) {
        out[length++] = sign;
    }
    out[length++] = '0';
    out[length++] = upper ? 'X' : 'x';
    out[length++] = hex_digit(leading, upper);
    if (kept > 0u || (flags & KRC_PRINT_ALT) != 0) {
        out[length++] = '.';
    }
    for (unsigned int i = 0; i < kept; i++) {
        const unsigned int nibble =
            i < 13u ? (unsigned int)nibbles[i] : 0u;
        out[length++] = hex_digit(nibble, upper);
    }
    return hex_float_exponent(out, length, exponent, upper);
}

static unsigned int hex_float_emit(const char *out, unsigned int length,
                                   int negative, unsigned int flags,
                                   unsigned int width) {
    const unsigned int sign_length =
        format_sign(negative, flags) != 0 ? 1u : 0u;
    const unsigned int padding = width > length ? width - length : 0u;
    if ((flags & KRC_PRINT_LEFT) == 0 && (flags & KRC_PRINT_ZERO) != 0 &&
        padding != 0) {
        unsigned int written = sign_length + 2u;
        emit_chars(out, sign_length + 2u);
        emit_repeat('0', padding);
        written += padding;
        emit_chars(out + sign_length + 2u, length - (sign_length + 2u));
        written += length - (sign_length + 2u);
        return written;
    }
    return emit_text(out, flags & ~KRC_PRINT_ZERO, width, 0u, 0);
}

/* Decode the leading hex digit, binary exponent and fraction nibbles of a
 * finite double. */
static void hex_float_parts(const unsigned int *source,
                            unsigned char *nibbles, unsigned int *leading_out,
                            int *exponent_out) {
    const unsigned int exponent_bits = (source[3] >> 4) & 0x7FFu;
    if (exponent_bits == 0) {
        *leading_out = 0;
        if ((source[0] | source[1] | source[2] | (source[3] & 0xFu)) == 0) {
            *exponent_out = 0;
        } else {
            *exponent_out = -1022;
        }
    } else {
        *leading_out = 1;
        *exponent_out = (int)exponent_bits - 1023;
    }
    hex_float_nibbles(source, nibbles);
}

/* %a/%A: print the sign, 0x prefix, leading hex digit, fraction nibbles and
 * p-exponent of a finite double. The default precision is the 13 nibbles that
 * represent the 52 fraction bits exactly; trailing zeros are dropped unless
 * '#'. An explicit precision rounds half-to-even to that many hex digits. */
static unsigned int emit_hex_float(double value, unsigned int flags,
                                   unsigned int width, unsigned int precision,
                                   int precision_set, int upper) {
    unsigned int *source = (unsigned int *)&value;
    const unsigned int word3 = source[3];
    if (((word3 >> 4) & 0x7FFu) == 0x7FFu) {
        return emit_float(value,
                          flags | (upper ? KRC_PRINT_UPPER : 0u), width, 0u);
    }
    const int negative = (word3 >> 15) & 1;
    int exponent = 0;
    unsigned int leading = 0;
    unsigned char nibbles[13];
    hex_float_parts(source, nibbles, &leading, &exponent);
    unsigned int kept = precision_set ? precision : 13u;
    if (kept > 20u) {
        kept = 20u;
    }
    int trim = 0;
    if (precision_set == 0) {
        trim = (flags & KRC_PRINT_ALT) == 0;
    }
    if (precision_set && kept < 13u) {
        hex_float_round(nibbles, kept, &leading);
    }
    if (trim != 0) {
        while (kept > 0u && nibbles[kept - 1u] == 0u) {
            kept--;
        }
    }
    char out[48];
    const unsigned int length =
        hex_float_body(out, nibbles, kept, leading, exponent, negative,
                       flags, upper);
    return hex_float_emit(out, length, negative, flags, width);
}

static unsigned int format_float_conversion(va_list *arguments,
                                            char conversion,
                                            unsigned int flags,
                                            unsigned int width,
                                            unsigned int precision,
    int precision_set) {
    const double value = va_arg(*arguments, double);
    if (conversion == 'a' || conversion == 'A') {
        return emit_hex_float(value, flags, width, precision, precision_set,
                              conversion == 'A');
    }
    if (precision_set == 0) {
        precision = 6u;
    }
    if ((conversion == 'g' || conversion == 'G') && precision == 0) {
        precision = 1u;
    }
    if (precision > KRC_PRINTF_FLOAT_PRECISION_LIMIT) {
        precision = KRC_PRINTF_FLOAT_PRECISION_LIMIT;
    }
    if (conversion == 'f' || conversion == 'F') {
        return emit_float(value,
                          flags | (conversion == 'F' ? KRC_PRINT_UPPER : 0u),
                          width, precision);
    }
    return emit_exponent_general(value, flags, width, precision, conversion);
}

static unsigned int format_pointer(va_list *arguments, unsigned int flags,
                                   unsigned int width, unsigned int precision,
                                   int precision_set) {
    char digits[24];
    const unsigned int value = (unsigned int)va_arg(*arguments, void *);
    const unsigned int count =
        collect_unsigned(value, 16, precision, precision_set, 0, digits);
    return emit_field(digits, count, 0, 1,
                      flags & ~(KRC_PRINT_PLUS | KRC_PRINT_SPACE |
                                KRC_PRINT_ALT),
                      width, precision_set ? precision : 0u, precision_set);
}

/* Store a %n count at the width selected by the l/ll length modifier. The
 * helper keeps the 32- and 64-bit stores out of the large format_output frame. */
static void store_count(void *target, int long_count, int narrow,
                        unsigned int written) {
    if (target == 0) {
        return;
    }
    if (long_count >= 2) {
        *(long long *)target = (long long)written;
    } else if (long_count == 1) {
        *(long *)target = (long)written;
    } else if (narrow != 0) {
        *(signed char *)target = (signed char)written;
    } else {
        *(int *)target = (int)written;
    }
}

/* Pull one integer vararg at the width selected by the l/ll modifier. Narrow
 * values are widened to 64 bits so the same collector serves every length; this
 * replaces the three duplicated conversion branches in format_output. */
static unsigned long long take_unsigned(va_list *arguments, int long_count,
                                        int narrow) {
    if (long_count >= 2) {
        return va_arg(*arguments, unsigned long long);
    }
    if (long_count == 1) {
        return (unsigned long long)va_arg(*arguments, unsigned long);
    }
    unsigned int value = va_arg(*arguments, unsigned int);
    if (narrow != 0) {
        value &= 0xFFu;
    }
    return (unsigned long long)value;
}

static long long take_signed(va_list *arguments, int long_count, int narrow) {
    if (long_count >= 2) {
        return va_arg(*arguments, long long);
    }
    if (long_count == 1) {
        return (long long)(long)va_arg(*arguments, long);
    }
    int value = va_arg(*arguments, int);
    if (narrow != 0) {
        value = (int)(signed char)value;
    }
    return (long long)value;
}

static unsigned int format_integer(va_list *arguments, int conversion,
                                   int long_count, int narrow,
                                   unsigned int flags, unsigned int width,
                                   unsigned int precision, int precision_set) {
    char digits[24];
    const int signed_conversion = conversion == 'd' || conversion == 'i';
    const int uppercase = conversion == 'X';
    const unsigned int base =
        (conversion == 'u' || signed_conversion)
            ? 10u
            : (conversion == 'o' ? 8u : 16u);
    int negative = 0;
    unsigned long long value;
    if (signed_conversion) {
        const long long signed_value =
            take_signed(arguments, long_count, narrow);
        value = (unsigned long long)signed_value;
        if ((((unsigned int *)&signed_value)[3] & 0x8000u) != 0) {
            negative = 1;
            __krc_negate64((unsigned int *)&value);
        }
    } else {
        value = take_unsigned(arguments, long_count, narrow);
    }
    const unsigned int count = collect_unsigned_long_long(
        value, base, precision, precision_set, uppercase, digits);
    unsigned int field_precision = precision_set ? precision : 0u;
    int prefix_kind = 0;
    if (signed_conversion) {
        /* %d/%i keep all flags and the computed sign. */
    } else if (conversion == 'u') {
        flags &= ~(KRC_PRINT_PLUS | KRC_PRINT_SPACE | KRC_PRINT_ALT);
    } else if (conversion == 'o') {
        flags &= ~(KRC_PRINT_PLUS | KRC_PRINT_SPACE);
        if ((flags & KRC_PRINT_ALT) != 0) {
            /* %#o forces the first digit to be 0, increasing the precision
               only when the digits do not already start with one. */
            unsigned int alternate_minimum = count;
            if (count == 0 || digits[count - 1] != '0') {
                alternate_minimum = count + 1;
            }
            if (alternate_minimum > field_precision) {
                field_precision = alternate_minimum;
            }
            if (field_precision == 0) {
                field_precision = 1;
            }
        }
    } else {
        flags &= ~(KRC_PRINT_PLUS | KRC_PRINT_SPACE);
        if ((flags & KRC_PRINT_ALT) != 0 && value != 0) {
            prefix_kind = uppercase ? 2 : 1;
        }
    }
    return emit_field(digits, count, negative, prefix_kind, flags, width,
                      field_precision, precision_set);
}

static int parse_flags(const char *format, int index,
                       unsigned int *flags_out) {
    unsigned int flags = 0;
    for (;;) {
        const char flag = format[index];
        if (flag == '-') {
            flags |= KRC_PRINT_LEFT;
            index++;
        } else if (flag == '0') {
            flags |= KRC_PRINT_ZERO;
            index++;
        } else if (flag == '+') {
            flags |= KRC_PRINT_PLUS;
            index++;
        } else if (flag == ' ') {
            flags |= KRC_PRINT_SPACE;
            index++;
        } else if (flag == '#') {
            flags |= KRC_PRINT_ALT;
            index++;
        } else {
            break;
        }
    }
    *flags_out = flags;
    return index;
}

static int parse_width(const char *format, int index, va_list *arguments,
                       unsigned int *flags_io, unsigned int *width_out) {
    unsigned int width = 0;
    unsigned int flags = *flags_io;
    if (format[index] == '*') {
        index++;
        const int argument = va_arg(*arguments, int);
        if (argument < 0) {
            flags |= KRC_PRINT_LEFT;
            width = 0u - (unsigned int)argument;
        } else {
            width = (unsigned int)argument;
        }
        if (width > KRC_PRINTF_FIELD_LIMIT) {
            width = KRC_PRINTF_FIELD_LIMIT;
        }
    } else {
        while (format[index] >= '0' && format[index] <= '9') {
            const unsigned int digit = (unsigned int)(format[index] - '0');
            if (width > (KRC_PRINTF_FIELD_LIMIT - digit) / 10u) {
                width = KRC_PRINTF_FIELD_LIMIT;
            } else {
                width = width * 10u + digit;
            }
            index++;
        }
    }
    *flags_io = flags;
    *width_out = width;
    return index;
}

static int parse_precision(const char *format, int index, va_list *arguments,
                           unsigned int *precision_out,
                           int *precision_set_out) {
    unsigned int precision = 0;
    int precision_set = 0;
    if (format[index] == '.') {
        precision_set = 1;
        index++;
        if (format[index] == '*') {
            index++;
            const int argument = va_arg(*arguments, int);
            if (argument < 0) {
                precision_set = 0;
            } else {
                precision = (unsigned int)argument;
                if (precision > KRC_PRINTF_FIELD_LIMIT) {
                    precision = KRC_PRINTF_FIELD_LIMIT;
                }
            }
        } else {
            while (format[index] >= '0' && format[index] <= '9') {
                const unsigned int digit = (unsigned int)(format[index] - '0');
                if (precision > (KRC_PRINTF_FIELD_LIMIT - digit) / 10u) {
                    precision = KRC_PRINTF_FIELD_LIMIT;
                } else {
                    precision = precision * 10u + digit;
                }
                index++;
            }
        }
    }
    *precision_out = precision;
    *precision_set_out = precision_set;
    return index;
}

static int parse_length(const char *format, int index, int *long_count_out,
                        int *narrow_out) {
    int long_count = 0;
    int narrow = 0;
    while (format[index] == 'l') {
        long_count++;
        index++;
    }
    /* int/short/size_t/ptrdiff_t are all 16 bits on KR216, so h, z and t need
     * only be consumed; hh narrows integer and %n values to 8 bits; j is
     * intmax_t (long long); L is long double (the 64-bit double). */
    if (format[index] == 'h') {
        index++;
        if (format[index] == 'h') {
            narrow = 1;
            index++;
        }
    } else if (format[index] == 'j') {
        long_count = 2;
        index++;
    } else if (format[index] == 'z' || format[index] == 't' ||
               format[index] == 'L') {
        index++;
    }
    *long_count_out = long_count;
    *narrow_out = narrow;
    return index;
}

static int format_output(const char *format, va_list arguments) {
    unsigned int written = 0;
    int index = 0;
    while (format[index] != 0) {
        if (format[index] != '%') {
            emit_char(format[index]);
            written++;
            index++;
            continue;
        }
        const int spec_start = index;
        unsigned int flags = 0;
        unsigned int width = 0;
        unsigned int precision = 0;
        int precision_set = 0;
        int long_count = 0;
        int narrow = 0;
        index = parse_flags(format, index + 1, &flags);
        index = parse_width(format, index, &arguments, &flags, &width);
        index = parse_precision(format, index, &arguments, &precision,
                                &precision_set);
        index = parse_length(format, index, &long_count, &narrow);
        const char conversion = format[index];
        if (conversion == '%') {
            emit_char('%');
            written++;
            index++;
            continue;
        }
        if (conversion == 'c') {
            written += emit_character(va_arg(arguments, int), flags, width);
            index++;
            continue;
        }
        if (conversion == 's') {
            written += emit_text(va_arg(arguments, const char *), flags, width,
                                 precision, precision_set);
            index++;
            continue;
        }
        if (conversion == 'f' || conversion == 'F' ||
            conversion == 'e' || conversion == 'E' ||
            conversion == 'g' || conversion == 'G' ||
            conversion == 'a' || conversion == 'A') {
            written += format_float_conversion(&arguments, conversion, flags,
                                               width, precision, precision_set);
            index++;
            continue;
        }
        if (conversion == 'n') {
            store_count(va_arg(arguments, void *), long_count, narrow, written);
            index++;
            continue;
        }
        if (conversion == 'd' || conversion == 'i' || conversion == 'u' ||
            conversion == 'o' || conversion == 'x' || conversion == 'X') {
            written += format_integer(&arguments, conversion, long_count,
                                      narrow, flags, width, precision,
                                      precision_set);
            index++;
            continue;
        }
        if (conversion == 'p') {
            written += format_pointer(&arguments, flags, width, precision,
                                      precision_set);
            index++;
            continue;
        }
        if (conversion == 0) {
            emit_chars(format + spec_start, (unsigned int)(index - spec_start));
            written += (unsigned int)(index - spec_start);
            break;
        }
        emit_chars(format + spec_start, (unsigned int)(index - spec_start + 1));
        written += (unsigned int)(index - spec_start + 1);
        index++;
    }
    return (int)written;
}

/* Write through the formatting engine into a caller buffer. A bounded sink
 * (snprintf/vsnprintf) stores at most size-1 payload bytes and always
 * terminates when size is nonzero; an unbounded sink (sprintf/vsprintf) uses
 * the whole 64 KiB address space as its limit. The return value is always the
 * length the format would have produced, as C requires. */
static int format_into(char *buffer, unsigned int size, int bounded,
                       const char *format, va_list arguments) {
    char *saved_buffer = format_buffer;
    unsigned int saved_limit = format_limit;
    unsigned int saved_count = format_count;
    const unsigned int limit =
        bounded ? (size > 0u ? size - 1u : 0u) : 0xFFFFu;
    /* A zero-sized snprintf still consumes the format and counts the would-be
     * output; point the sink at a one-byte discard slot with a zero limit so
     * emit_char stays on the buffered path without writing. */
    if (bounded && size == 0u) {
        format_buffer = &format_discard;
    } else {
        format_buffer = buffer;
    }
    format_limit = limit;
    format_count = 0;
    const int written = format_output(format, arguments);
    const unsigned int count = format_count;
    format_buffer = saved_buffer;
    format_limit = saved_limit;
    format_count = saved_count;
    if (bounded) {
        if (size > 0u) {
            buffer[count < limit ? count : limit] = 0;
        }
    } else if (count < limit) {
        buffer[count] = 0;
    }
    return written;
}

int vsnprintf(char *buffer, unsigned int size, const char *format,
              va_list arguments) {
    return format_into(buffer, size, 1, format, arguments);
}

int vsprintf(char *buffer, const char *format, va_list arguments) {
    return format_into(buffer, 0u, 0, format, arguments);
}

int snprintf(char *buffer, unsigned int size, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = format_into(buffer, size, 1, format, arguments);
    va_end(arguments);
    return written;
}

int sprintf(char *buffer, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = format_into(buffer, 0u, 0, format, arguments);
    va_end(arguments);
    return written;
}

int printf(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = format_output(format, arguments);
    va_end(arguments);
    return written;
}

int vprintf(const char *format, va_list arguments) {
    return format_output(format, arguments);
}

/* dprintf/vdprintf format into a heap buffer sized by a counting pass, then
 * write it to the host descriptor through SYS 38. */
int vdprintf(int descriptor, const char *format, va_list arguments) {
    va_list copy;
    va_copy(copy, arguments);
    const int needed = vsnprintf((char *)0, 0u, format, copy);
    va_end(copy);
    if (needed < 0) {
        return -1;
    }
    char *buffer = (char *)malloc((unsigned int)needed + 1u);
    if (buffer == 0) {
        return -1;
    }
    const int written =
        vsnprintf(buffer, (unsigned int)needed + 1u, format, arguments);
    if (written < 0) {
        free(buffer);
        return -1;
    }
    const int result = __krc_file_write(descriptor, buffer, needed);
    free(buffer);
    return result < 0 ? -1 : result;
}

int dprintf(int descriptor, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vdprintf(descriptor, format, arguments);
    va_end(arguments);
    return written;
}

/* stdout/stderr are the null display handles; a real FILE from fopen/fdopen
 * routes through its descriptor. */
int vfprintf(struct FILE *stream, const char *format, va_list arguments) {
    if (stream == 0) {
        return format_output(format, arguments);
    }
    const int written = vdprintf(stream->descriptor, format, arguments);
    if (written < 0) {
        stream->error = 1;
    }
    return written;
}

int fprintf(struct FILE *stream, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    const int written = vfprintf(stream, format, arguments);
    va_end(arguments);
    return written;
}
