/*
 * The kr216 C runtime. Standard input and output are the host text display (SYS 5, see
 * <krc/display.h> and docs/display-abi.md): putchar/puts write through PUT_CHAR and
 * PUT_STRING, and the catalog-selected printf_standard.c or printf_minimal.c provides the
 * printf family. getchar/getc read host-edited lines through READ_LINE. The console device
 * (SYS 1/SYS 2, kr216-isa.md section 14) is the debug serial port, not stdio; a program that
 * wants it calls __krc_debug_write or __krc_write directly.
 */

#include <stdarg.h>
#include <stdlib.h>

#include <krc/display.h>

#include "printf_internal.h"

int fputc(int character, struct FILE *stream);
unsigned int fwrite(const void *buffer, unsigned int size,
                    unsigned int count, struct FILE *stream);
int getchar(void);
struct FILE *__krc_stdin_stream(void);
struct FILE *__krc_stdout_stream(void);
struct FILE *__krc_stderr_stream(void);

/* The family libc memory shape (krcm/docs/memory-abi.md): memcpy, memmove and memset
 * build one six-word request and call the SYS 6 trampoline in syscalls.s, so the strict
 * functions are defined once for every target. */
#include "../../common/runtime/memory.inc"

int __krc_write(int fd, const char *buffer, int count);
void __krc_exit(int status);

/*
 * The file host services (SYS 35-39, kr216-isa.md section 13.1). The trampolines are
 * assembly in syscalls.s; they use kr32's host-service numbers so the guest runtime
 * source reads the same on both machines.
 */
int __krc_file_open(const char *path, int flags);
int __krc_file_close(int descriptor);
int __krc_file_read(int descriptor, void *buffer, int count);
int __krc_file_write(int descriptor, const void *buffer, int count);
int __krc_file_seek(int descriptor, int offset, int whence);
void __krc_sleep(unsigned long milliseconds);
void *malloc(unsigned int size);
void *calloc(unsigned int count, unsigned int size);
void *realloc(void *pointer, unsigned int size);
void free(void *pointer);
void _Unwind_Resume(void *exception);

void *__krc_dynamic_cast(unsigned char *object, unsigned char *target_type);

unsigned long __krc_negate32(unsigned long value);
void __krc_negate64(unsigned int *value);
unsigned long __krc_f64_to_u32(double value);
unsigned long long __krc_f64_to_u64(double value);

/*
 * Single-inheritance RTTI: the object's vptr at offset 0 points at the first
 * virtual slot, the typeinfo pointer sits one word below it, and each typeinfo
 * links its base at +6. No address adjustment is needed for single
 * inheritance.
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
    typeinfo = *(unsigned char **)(vptr - 2);
    while (typeinfo != 0) {
        if (typeinfo == target_type) {
            return object;
        }
        typeinfo = *(unsigned char **)(typeinfo + 6);
    }
    return 0;
}

static unsigned char *__krc_catch_object;

int __krc_eh_matches(void *thrown, void *candidate) {
    unsigned char *typeinfo = (unsigned char *)thrown;
    while (typeinfo != 0) {
        if (typeinfo == (unsigned char *)candidate) {
            return 1;
        }
        typeinfo = *(unsigned char **)(typeinfo + 6);
    }
    return 0;
}

void *__cxa_allocate_exception(unsigned int size) {
    unsigned char *block = (unsigned char *)malloc(size + 8);
    if (block == 0) {
        return 0;
    }
    return block + 8;
}

void __cxa_free_exception(void *object) {
    if (object != 0) {
        free((unsigned char *)object - 8);
    }
}

void *__cxa_begin_catch(void *object) {
    __krc_catch_object = (unsigned char *)object;
    return object;
}

void __cxa_end_catch(void) {
    if (__krc_catch_object != 0) {
        unsigned char *header = __krc_catch_object - 8;
        void (*destructor)(void *) = *(void (**)(void *))(header + 2);
        if (destructor != 0) {
            destructor(__krc_catch_object);
        }
        free(header);
        __krc_catch_object = 0;
    }
}

void __cxa_rethrow(void) {
    _Unwind_Resume(__krc_catch_object);
}

/*
 * Terminates a program whose by-value catch parameter cannot be initialised
 * because a copy constructor threw (ADR 0065). The standard calls
 * std::terminate, and the program exits with the uncaught-exception status --
 * the same value the unwinder uses when no frame handles an exception. The IR
 * enters this after ending the catch the handler had begun.
 */
void __krc_eh_terminate(void) {
    __krc_exit(134);
}

unsigned int strlen(const char *text) {
    unsigned int length = 0;
    while (text[length] != 0) {
        length++;
    }
    return length;
}

int strncmp(const char *left, const char *right, unsigned int count) {
    while (count > 0) {
        const unsigned char a = (unsigned char)(*left++);
        const unsigned char b = (unsigned char)(*right++);
        if (a != b || a == 0) {
            return a < b ? -1 : (a > b ? 1 : 0);
        }
        count--;
    }
    return 0;
}

int strcmp(const char *left, const char *right) {
    int index = 0;
    while (left[index] != 0 && left[index] == right[index]) {
        index++;
    }
    return (unsigned char)left[index] - (unsigned char)right[index];
}

char *strcpy(char *destination, const char *source) {
    int index = 0;
    while (source[index] != 0) {
        destination[index] = source[index];
        index++;
    }
    destination[index] = 0;
    return destination;
}

/*
 * The rest of the <string.h> subset the portable examples use. The shared
 * header declares more; a call to a function outside this subset still fails at
 * link. The 16-bit guards cover the size arithmetic: strdup refuses a string
 * whose terminator would not fit the 16-bit size word, and strcat/strncat stop
 * before the result length would wrap. The destination buffer's capacity stays
 * the caller's responsibility, as in the family runtime.
 */
char *strcat(char *destination, const char *source) {
    const unsigned int base = strlen(destination);
    const unsigned int extra = strlen(source);
    if (extra > 0xFFFFu - base) {
        return destination;
    }
    unsigned int index = 0;
    while (index < extra) {
        destination[base + index] = source[index];
        index++;
    }
    destination[base + extra] = 0;
    return destination;
}

char *strncpy(char *destination, const char *source, unsigned int count) {
    unsigned int index = 0;
    while (index < count && source[index] != 0) {
        destination[index] = source[index];
        index++;
    }
    while (index < count) {
        destination[index] = 0;
        index++;
    }
    return destination;
}

char *strncat(char *destination, const char *source, unsigned int count) {
    const unsigned int base = strlen(destination);
    unsigned int limit = count;
    if (limit > 0xFFFFu - base) {
        limit = 0xFFFFu - base;
    }
    unsigned int index = 0;
    while (index < limit && source[index] != 0) {
        destination[base + index] = source[index];
        index++;
    }
    destination[base + index] = 0;
    return destination;
}

char *strchr(const char *text, int character) {
    const char target = (char)character;
    while (*text != 0) {
        if (*text == target) {
            return (char *)text;
        }
        text++;
    }
    return target == 0 ? (char *)text : 0;
}

char *strrchr(const char *text, int character) {
    const char target = (char)character;
    const char *last = 0;
    while (*text != 0) {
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

char *strstr(const char *text, const char *needle) {
    if (*needle == 0) {
        return (char *)text;
    }
    while (*text != 0) {
        const char *left = text;
        const char *right = needle;
        while (*left != 0 && *right != 0 && *left == *right) {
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

char *strdup(const char *source) {
    const unsigned int length = strlen(source);
    /* length + 1 is an unsigned int on this target; a 65535-byte string would
       wrap the allocation size to zero. */
    if (length == 0xFFFFu) {
        return 0;
    }
    char *result = (char *)malloc(length + 1);
    if (result == 0) {
        return 0;
    }
    unsigned int index = 0;
    while (index < length) {
        result[index] = source[index];
        index++;
    }
    result[length] = 0;
    return result;
}

static int character_in_set(char character, const char *set) {
    while (*set != 0) {
        if (*set == character) {
            return 1;
        }
        set++;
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
    while (*text != 0 && character_in_set(*text, delimiters)) {
        text++;
    }
    if (*text == 0) {
        token_cursor = text;
        return 0;
    }
    char *token = text;
    while (*text != 0 && !character_in_set(*text, delimiters)) {
        text++;
    }
    if (*text != 0) {
        *text = 0;
        text++;
    }
    token_cursor = text;
    return token;
}

int memcmp(const void *left, const void *right, unsigned int count) {
    const unsigned char *a = (const unsigned char *)left;
    const unsigned char *b = (const unsigned char *)right;
    unsigned int index = 0;
    while (index < count) {
        if (a[index] != b[index]) {
            return (int)a[index] - (int)b[index];
        }
        index++;
    }
    return 0;
}

void *memchr(const void *memory, int character, unsigned int count) {
    const unsigned char *bytes = (const unsigned char *)memory;
    const unsigned char target = (unsigned char)character;
    unsigned int index = 0;
    while (index < count) {
        if (bytes[index] == target) {
            return (void *)(bytes + index);
        }
        index++;
    }
    return 0;
}

/* The family heap (krc/targets/common/runtime/heap.inc). KR216's pointers and
   unsigned int are 16 bits, so the block header is four bytes, requests round
   up to a multiple of 2, and the bounds arithmetic stays inside 16 bits: the
   cursor never advances past __heap_end and a request too large for the 16-bit
   size word is refused instead of wrapping. */
#define KRC_HEAP_ALIGNMENT 2u
#define KRC_HEAP_SIZE_TYPE unsigned int
#define KRC_HEAP_START_SYMBOL __heap_start
#define KRC_HEAP_END_SYMBOL __heap_end
#include "../../common/runtime/heap.inc"

unsigned long __krc_udiv32(unsigned long numerator, unsigned long denominator) {
    unsigned int *n = (unsigned int *)&numerator;
    unsigned int *d = (unsigned int *)&denominator;
    unsigned int nlow = n[0];
    unsigned int nhigh = n[1];
    const unsigned int dlow = d[0];
    const unsigned int dhigh = d[1];
    if (dlow == 0 && dhigh == 0) {
        return 0;
    }
    unsigned int qlow = 0;
    unsigned int qhigh = 0;
    unsigned int rlow = 0;
    unsigned int rhigh = 0;
    int bit = 0;
    while (bit < 32) {
        qhigh = (qhigh << 1) | (qlow >> 15);
        qlow = qlow << 1;
        rhigh = (rhigh << 1) | (rlow >> 15);
        rlow = rlow << 1;
        rlow = rlow | ((nhigh >> 15) & 1);
        nhigh = (nhigh << 1) | (nlow >> 15);
        nlow = nlow << 1;
        if (rhigh > dhigh || (rhigh == dhigh && rlow >= dlow)) {
            const unsigned int old = rlow;
            rlow = rlow - dlow;
            const unsigned int borrow = rlow > old ? 1 : 0;
            rhigh = rhigh - dhigh - borrow;
            qlow = qlow | 1;
        }
        bit++;
    }
    unsigned long quotient;
    unsigned int *q = (unsigned int *)&quotient;
    q[0] = qlow;
    q[1] = qhigh;
    return quotient;
}

unsigned long __krc_urem32(unsigned long numerator, unsigned long denominator) {
    unsigned int *n = (unsigned int *)&numerator;
    unsigned int *d = (unsigned int *)&denominator;
    unsigned int nlow = n[0];
    unsigned int nhigh = n[1];
    const unsigned int dlow = d[0];
    const unsigned int dhigh = d[1];
    if (dlow == 0 && dhigh == 0) {
        return 0;
    }
    unsigned int rlow = 0;
    unsigned int rhigh = 0;
    int bit = 0;
    while (bit < 32) {
        rhigh = (rhigh << 1) | (rlow >> 15);
        rlow = rlow << 1;
        rlow = rlow | ((nhigh >> 15) & 1);
        nhigh = (nhigh << 1) | (nlow >> 15);
        nlow = nlow << 1;
        if (rhigh > dhigh || (rhigh == dhigh && rlow >= dlow)) {
            const unsigned int old = rlow;
            rlow = rlow - dlow;
            const unsigned int borrow = rlow > old ? 1 : 0;
            rhigh = rhigh - dhigh - borrow;
        }
        bit++;
    }
    unsigned long remainder;
    unsigned int *r = (unsigned int *)&remainder;
    r[0] = rlow;
    r[1] = rhigh;
    return remainder;
}

unsigned long __krc_shl32(unsigned long value, unsigned int count) {
    unsigned int *words = (unsigned int *)&value;
    while (count != 0) {
        const unsigned int carry = words[0] >> 15;
        words[0] = words[0] << 1;
        words[1] = (words[1] << 1) | carry;
        count = count - 1;
    }
    return value;
}

unsigned long __krc_shr32(unsigned long value, unsigned int count) {
    unsigned int *words = (unsigned int *)&value;
    while (count != 0) {
        const unsigned int carry = words[1] & 1;
        words[1] = words[1] >> 1;
        words[0] = (words[0] >> 1) | (carry << 15);
        count = count - 1;
    }
    return value;
}

unsigned long __krc_sar32(unsigned long value, unsigned int count) {
    unsigned int *words = (unsigned int *)&value;
    while (count != 0) {
        const unsigned int carry = words[1] & 1;
        words[0] = (words[0] >> 1) | (carry << 15);
        words[1] = (words[1] >> 1) | (words[1] & 0x8000);
        count = count - 1;
    }
    return value;
}

unsigned long __krc_negate32(unsigned long value) {
    unsigned int *words = (unsigned int *)&value;
    unsigned int low = ~words[0];
    unsigned int high = ~words[1];
    low = low + 1;
    high = high + (low == 0 ? 1 : 0);
    words[0] = low;
    words[1] = high;
    return value;
}

long __krc_sdiv32(long numerator, long denominator) {
    unsigned int *np = (unsigned int *)&numerator;
    unsigned int *dp = (unsigned int *)&denominator;
    const int nneg = np[1] >> 15;
    const int dneg = dp[1] >> 15;
    unsigned long left = (unsigned long)numerator;
    unsigned long right = (unsigned long)denominator;
    if (nneg != 0) {
        left = __krc_negate32(left);
    }
    if (dneg != 0) {
        right = __krc_negate32(right);
    }
    unsigned long quotient = __krc_udiv32(left, right);
    if (nneg != dneg) {
        quotient = __krc_negate32(quotient);
    }
    return (long)quotient;
}

long __krc_srem32(long numerator, long denominator) {
    unsigned int *np = (unsigned int *)&numerator;
    unsigned int *dp = (unsigned int *)&denominator;
    const int nneg = np[1] >> 15;
    const int dneg = dp[1] >> 15;
    unsigned long left = (unsigned long)numerator;
    unsigned long right = (unsigned long)denominator;
    if (nneg != 0) {
        left = __krc_negate32(left);
    }
    if (dneg != 0) {
        right = __krc_negate32(right);
    }
    unsigned long remainder = __krc_urem32(left, right);
    if (nneg != 0) {
        remainder = __krc_negate32(remainder);
    }
    return (long)remainder;
}

double __krc_i32_to_f64(long value) {
    unsigned int *words = (unsigned int *)&value;
    const int negative = words[1] >> 15;
    if (negative != 0) {
        value = (long)__krc_negate32((unsigned long)value);
        words = (unsigned int *)&value;
    }
    double result = 0.0;
    int i = 1;
    while (i >= 0) {
        result = result * 65536.0 + (double)words[i];
        i--;
    }
    if (negative != 0) {
        result = 0.0 - result;
    }
    return result;
}

double __krc_u32_to_f64(unsigned long value) {
    unsigned int *words = (unsigned int *)&value;
    double result = 0.0;
    int i = 1;
    while (i >= 0) {
        result = result * 65536.0 + (double)words[i];
        i--;
    }
    return result;
}

double __krc_i64_to_f64(long long value) {
    unsigned int *words = (unsigned int *)&value;
    const int negative = words[3] >> 15;
    if (negative != 0) {
        __krc_negate64(words);
    }
    double result = 0.0;
    int i = 3;
    while (i >= 0) {
        result = result * 65536.0 + (double)words[i];
        i--;
    }
    if (negative != 0) {
        result = 0.0 - result;
    }
    return result;
}

double __krc_u64_to_f64(unsigned long long value) {
    unsigned int *words = (unsigned int *)&value;
    double result = 0.0;
    int i = 3;
    while (i >= 0) {
        result = result * 65536.0 + (double)words[i];
        i--;
    }
    return result;
}

long __krc_f64_to_i32(double value) {
    if (value < 0.0) {
        double t = 0.0 - value;
        return (long)__krc_negate32(__krc_f64_to_u32(t));
    }
    return (long)__krc_f64_to_u32(value);
}

unsigned long __krc_f64_to_u32(double value) {
    unsigned long result = 0;
    unsigned int *words = (unsigned int *)&result;
    double t = value;
    words[1] = (unsigned int)(t / 65536.0);
    t = t - (double)words[1] * 65536.0;
    words[0] = (unsigned int)t;
    return result;
}

long long __krc_f64_to_i64(double value) {
    if (value < 0.0) {
        double t = 0.0 - value;
        unsigned long long result = __krc_f64_to_u64(t);
        __krc_negate64((unsigned int *)&result);
        return (long long)result;
    }
    return (long long)__krc_f64_to_u64(value);
}

unsigned long long __krc_f64_to_u64(double value) {
    unsigned long long result = 0;
    unsigned int *words = (unsigned int *)&result;
    double t = value;
    words[3] = (unsigned int)(t / 281474976710656.0);
    t = t - (double)words[3] * 281474976710656.0;
    words[2] = (unsigned int)(t / 4294967296.0);
    t = t - (double)words[2] * 4294967296.0;
    words[1] = (unsigned int)(t / 65536.0);
    t = t - (double)words[1] * 65536.0;
    words[0] = (unsigned int)t;
    return result;
}

void __krc_udiv64(unsigned int *numerator, unsigned int *denominator, unsigned int *out) {
    unsigned int n[4];
    unsigned int d[4];
    unsigned int q[4];
    unsigned int r[4];
    int i = 0;
    while (i < 4) {
        n[i] = numerator[i];
        d[i] = denominator[i];
        q[i] = 0;
        r[i] = 0;
        i++;
    }
    if ((d[0] | d[1] | d[2] | d[3]) != 0) {
        int word = 3;
        while (word >= 0) {
            unsigned int mask = 0x8000;
            int pos = 0;
            while (pos < 16) {
                r[3] = (r[3] << 1) | (r[2] >> 15);
                r[2] = (r[2] << 1) | (r[1] >> 15);
                r[1] = (r[1] << 1) | (r[0] >> 15);
                r[0] = r[0] << 1;
                r[0] = r[0] | (n[3] >> 15);
                n[3] = (n[3] << 1) | (n[2] >> 15);
                n[2] = (n[2] << 1) | (n[1] >> 15);
                n[1] = (n[1] << 1) | (n[0] >> 15);
                n[0] = n[0] << 1;
                int ge = 1;
                int j = 3;
                while (j >= 0) {
                    if (r[j] > d[j]) {
                        ge = 1;
                        break;
                    }
                    if (r[j] < d[j]) {
                        ge = 0;
                        break;
                    }
                    j--;
                }
                if (ge) {
                    unsigned int borrow = 0;
                    int k = 0;
                    while (k < 4) {
                        const unsigned int sub = d[k] + borrow;
                        borrow = r[k] < sub;
                        r[k] = r[k] - sub;
                        k++;
                    }
                    q[word] = q[word] | mask;
                }
                mask = mask >> 1;
                pos++;
            }
            word--;
        }
    }
    i = 0;
    while (i < 4) {
        out[i] = q[i];
        i++;
    }
}

void __krc_urem64(unsigned int *numerator, unsigned int *denominator, unsigned int *out) {
    unsigned int n[4];
    unsigned int d[4];
    unsigned int r[4];
    int i = 0;
    while (i < 4) {
        n[i] = numerator[i];
        d[i] = denominator[i];
        r[i] = 0;
        i++;
    }
    if ((d[0] | d[1] | d[2] | d[3]) != 0) {
        int bit = 0;
        while (bit < 64) {
            r[3] = (r[3] << 1) | (r[2] >> 15);
            r[2] = (r[2] << 1) | (r[1] >> 15);
            r[1] = (r[1] << 1) | (r[0] >> 15);
            r[0] = r[0] << 1;
            r[0] = r[0] | (n[3] >> 15);
            n[3] = (n[3] << 1) | (n[2] >> 15);
            n[2] = (n[2] << 1) | (n[1] >> 15);
            n[1] = (n[1] << 1) | (n[0] >> 15);
            n[0] = n[0] << 1;
            int ge = 1;
            int j = 3;
            while (j >= 0) {
                if (r[j] > d[j]) {
                    ge = 1;
                    break;
                }
                if (r[j] < d[j]) {
                    ge = 0;
                    break;
                }
                j--;
            }
            if (ge) {
                unsigned int borrow = 0;
                int k = 0;
                while (k < 4) {
                    const unsigned int sub = d[k] + borrow;
                    borrow = r[k] < sub;
                    r[k] = r[k] - sub;
                    k++;
                }
            }
            bit++;
        }
    }
    i = 0;
    while (i < 4) {
        out[i] = r[i];
        i++;
    }
}

void __krc_negate64(unsigned int *value) {
    unsigned int carry = 1;
    int i = 0;
    while (i < 4) {
        value[i] = ~value[i];
        const unsigned int old = value[i];
        value[i] = value[i] + carry;
        carry = old > value[i];
        i++;
    }
}

void __krc_sdiv64(unsigned int *numerator, unsigned int *denominator, unsigned int *out) {
    unsigned int n[4];
    unsigned int d[4];
    unsigned int q[4];
    int i = 0;
    while (i < 4) {
        n[i] = numerator[i];
        d[i] = denominator[i];
        q[i] = 0;
        i++;
    }
    const int nneg = n[3] >> 15;
    const int dneg = d[3] >> 15;
    if (nneg != 0) {
        __krc_negate64(n);
    }
    if (dneg != 0) {
        __krc_negate64(d);
    }
    __krc_udiv64(n, d, q);
    if (nneg != dneg) {
        __krc_negate64(q);
    }
    i = 0;
    while (i < 4) {
        out[i] = q[i];
        i++;
    }
}

void __krc_srem64(unsigned int *numerator, unsigned int *denominator, unsigned int *out) {
    unsigned int n[4];
    unsigned int d[4];
    unsigned int r[4];
    int i = 0;
    while (i < 4) {
        n[i] = numerator[i];
        d[i] = denominator[i];
        r[i] = 0;
        i++;
    }
    const int nneg = n[3] >> 15;
    const int dneg = d[3] >> 15;
    if (nneg != 0) {
        __krc_negate64(n);
    }
    if (dneg != 0) {
        __krc_negate64(d);
    }
    __krc_urem64(n, d, r);
    if (nneg != 0) {
        __krc_negate64(r);
    }
    i = 0;
    while (i < 4) {
        out[i] = r[i];
        i++;
    }
}

void __krc_mul64(unsigned int *left, unsigned int *right, unsigned int *out) {
    unsigned long long a;
    unsigned long long b;
    unsigned long long result = 0;
    unsigned int *ap = (unsigned int *)&a;
    unsigned int *bp = (unsigned int *)&b;
    ap[0] = left[0];
    ap[1] = left[1];
    ap[2] = left[2];
    ap[3] = left[3];
    bp[0] = right[0];
    bp[1] = right[1];
    bp[2] = right[2];
    bp[3] = right[3];
    int bit = 0;
    while (bit < 64) {
        if ((b & 1) != 0) {
            result = result + a;
        }
        a = a << 1;
        b = b >> 1;
        bit++;
    }
    unsigned int *rp = (unsigned int *)&result;
    out[0] = rp[0];
    out[1] = rp[1];
    out[2] = rp[2];
    out[3] = rp[3];
}

void __krc_shl64(unsigned int *words, unsigned int count) {
    while (count != 0) {
        words[3] = (words[3] << 1) | (words[2] >> 15);
        words[2] = (words[2] << 1) | (words[1] >> 15);
        words[1] = (words[1] << 1) | (words[0] >> 15);
        words[0] = words[0] << 1;
        count = count - 1;
    }
}

void __krc_shr64(unsigned int *words, unsigned int count) {
    while (count != 0) {
        words[0] = (words[0] >> 1) | (words[1] << 15);
        words[1] = (words[1] >> 1) | (words[2] << 15);
        words[2] = (words[2] >> 1) | (words[3] << 15);
        words[3] = words[3] >> 1;
        count = count - 1;
    }
}

void __krc_sar64(unsigned int *words, unsigned int count) {
    while (count != 0) {
        const unsigned int sign = words[3] & 0x8000;
        words[0] = (words[0] >> 1) | (words[1] << 15);
        words[1] = (words[1] >> 1) | (words[2] << 15);
        words[2] = (words[2] >> 1) | (words[3] << 15);
        words[3] = (words[3] >> 1) | sign;
        count = count - 1;
    }
}

static struct FILE standard_input = {0, 0, 0, -1};
static struct FILE standard_output = {1, 0, 0, -1};
static struct FILE standard_error = {2, 0, 0, -1};

int putchar(int c) {
    return fputc(c, &standard_output);
}

int puts(const char *text) {
    const unsigned int length = strlen(text);
    if (fwrite(text, 1u, length, &standard_output) != length ||
        fputc('\n', &standard_output) == -1) {
        return -1;
    }
    return (int)(length + 1);
}

/*
 * The debug serial port: the console device, not stdin/stdout. stdio never calls this; a
 * program that wants the COM stream (a boot log, a crash message) calls it explicitly.
 */
int __krc_debug_write(const char *buffer, int count) {
    return __krc_write(1, buffer, count);
}

/*
 * The <unistd.h> and <krc/host.h> file API: each wrapper is one SYS trampoline, so a
 * guest that includes either header links against the runtime instead of declaring the
 * host call itself. This profile has no errno, so a failure is the host's negative code
 * (kr216-isa.md section 13.1) passed through unchanged rather than folded to -1.
 */
int open(const char *path, int flags) {
    return __krc_file_open(path, flags);
}

int close(int descriptor) {
    return __krc_file_close(descriptor);
}

int read(int descriptor, void *buffer, int count) {
    return __krc_file_read(descriptor, buffer, count);
}

int write(int descriptor, const void *buffer, int count) {
    return __krc_file_write(descriptor, buffer, count);
}

int seek(int descriptor, int offset, int whence) {
    return __krc_file_seek(descriptor, offset, whence);
}

/* krc extension (ADR 0081): milliseconds, not the POSIX seconds of <unistd.h>'s
   sleep. The argument is a 32-bit unsigned long, which this ABI passes as the
   R2:R3 pair; the emulator releases the host CPU and answers 0 in R2:R3. */
void sleep(unsigned long milliseconds) {
    __krc_sleep(milliseconds);
}

/*
 * Standard input. The host owns the line editor: it echoes typing at the cursor and completes
 * a line on Enter, and READ_LINE answers -2 while the line is still being edited. getchar
 * polls until the host has a line, then serves its bytes from this buffer followed by '\n'.
 * A hard display failure and the host closing its input (DISPLAY_END_OF_INPUT) are end of
 * input, which is -1; both are permanent, so the flag stays set.
 */
#define KRC_STDIO_LINE_CAPACITY 256

static char stdin_line[KRC_STDIO_LINE_CAPACITY];
static int stdin_position;  /* next byte of stdin_line to serve */
static int stdin_length;    /* bytes in stdin_line */
static int stdin_has_line;  /* a fetched line still has bytes and its '\n' to serve */
static int stdin_end;       /* end of input reached; getchar answers -1 */

static int stdin_fetch(void) {
    int length;
    do {
        length = display_read_line(stdin_line, (int)sizeof stdin_line, 0);
    } while (length == DISPLAY_NOT_READY);
    if (length < 0) {
        /* DISPLAY_END_OF_INPUT, or the display cannot deliver a line at all. */
        stdin_end = 1;
        return 0;
    }
    stdin_position = 0;
    stdin_length = length;
    stdin_has_line = 1;
    return 1;
}

/* Open FILE streams over the SYS 35-39 file API. A real FILE is an unbuffered
 * descriptor wrapper allocated by fopen/fdopen; the standard streams stay the
 * null display/line-editor handles (stdin/stdout/stderr return null), so
 * getc(null) and fprintf(null, ...) keep their console behavior. */


static int file_mode_flags(const char *mode) {
    if (mode == 0 || mode[0] == 0) {
        return -1;
    }
    int flags;
    if (mode[0] == 'r') {
        flags = 0;
    } else if (mode[0] == 'w') {
        flags = 1 | 4 | 8;
    } else if (mode[0] == 'a') {
        flags = 1 | 4 | 16;
    } else {
        return -1;
    }
    int plus = 0;
    for (const char *cursor = mode + 1; *cursor != 0; cursor++) {
        if (*cursor == '+') {
            plus = 1;
        }
    }
    if (plus != 0) {
        flags = (flags & ~3) | 2;
    }
    return flags;
}

static struct FILE *file_allocate(int descriptor) {
    struct FILE *stream = (struct FILE *)malloc(sizeof(struct FILE));
    if (stream == 0) {
        return 0;
    }
    stream->descriptor = descriptor;
    stream->eof = 0;
    stream->error = 0;
    stream->pushback = -1;
    return stream;
}

struct FILE *fopen(const char *path, const char *mode) {
    const int flags = file_mode_flags(mode);
    if (flags < 0) {
        return 0;
    }
    const int descriptor = __krc_file_open(path, flags);
    if (descriptor < 0) {
        return 0;
    }
    struct FILE *stream = file_allocate(descriptor);
    if (stream == 0) {
        __krc_file_close(descriptor);
    }
    return stream;
}

struct FILE *fdopen(int descriptor, const char *mode) {
    if (descriptor < 0 || file_mode_flags(mode) < 0) {
        return 0;
    }
    return file_allocate(descriptor);
}

struct FILE *freopen(const char *path, const char *mode,
                     struct FILE *stream) {
    if (stream == 0) {
        return fopen(path, mode);
    }
    const int flags = file_mode_flags(mode);
    if (flags < 0) {
        return 0;
    }
    const int descriptor = __krc_file_open(path, flags);
    if (descriptor < 0) {
        return 0;
    }
    if (stream->descriptor > 2) {
        (void)__krc_file_close(stream->descriptor);
    }
    stream->descriptor = descriptor;
    stream->eof = 0;
    stream->error = 0;
    stream->pushback = -1;
    return stream;
}

int fileno(struct FILE *stream) {
    return stream == 0 ? -1 : stream->descriptor;
}

int fclose(struct FILE *stream) {
    if (stream == 0 || stream == &standard_input ||
        stream == &standard_output || stream == &standard_error) {
        return 0;
    }
    const int result = __krc_file_close(stream->descriptor);
    free(stream);
    return result < 0 ? -1 : 0;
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

int fflush(struct FILE *stream) {
    (void)stream;
    return 0;
}

int setvbuf(struct FILE *stream, char *buffer, int mode, unsigned int size) {
    (void)stream;
    (void)buffer;
    (void)mode;
    (void)size;
    return 0;
}

int setbuf(struct FILE *stream, char *buffer) {
    (void)stream;
    (void)buffer;
    return 0;
}

int fseek(struct FILE *stream, long offset, int origin) {
    if (stream == 0) {
        return -1;
    }
    const int result =
        __krc_file_seek(stream->descriptor, (int)offset, origin);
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
    const int result = __krc_file_seek(stream->descriptor, 0, 1);
    if (result < 0) {
        stream->error = 1;
        return -1;
    }
    return (long)result;
}

unsigned int fread(void *buffer, unsigned int size, unsigned int count,
                   struct FILE *stream) {
    if (stream == 0 || buffer == 0 || size == 0 || count == 0) {
        return 0;
    }
    unsigned int total = size * count;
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
            while (got < total) {
                const int character = getchar();
                if (character < 0) {
                    stream->eof = 1;
                    break;
                }
                bytes[got++] = (unsigned char)character;
            }
        } else {
            const int result =
                __krc_file_read(stream->descriptor, bytes + got,
                                (int)(total - got));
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
    if (stream == 0 || buffer == 0 || size == 0 || count == 0) {
        return 0;
    }
    const unsigned int total = size * count;
    if (total == 0) {
        return 0;
    }
    const int result =
        __krc_file_write(stream->descriptor, buffer, (int)total);
    if (result < 0) {
        stream->error = 1;
        return 0;
    }
    return (unsigned int)result / size;
}

int getc(struct FILE *stream) {
    if (stream == 0) {
        return getchar();
    }
    if (stream->pushback >= 0) {
        const int pushed = stream->pushback;
        stream->pushback = -1;
        return pushed;
    }
    if (stream == &standard_input && stream->descriptor == 0) {
        return getchar();
    }
    unsigned char byte = 0;
    const int result = __krc_file_read(stream->descriptor, &byte, 1);
    if (result == 1) {
        return (int)byte;
    }
    if (result == 0) {
        stream->eof = 1;
    } else {
        stream->error = 1;
    }
    return -1;
}

int fgetc(struct FILE *stream) {
    return getc(stream);
}

int getchar(void) {
    if (standard_input.descriptor != 0) {
        return fgetc(&standard_input);
    }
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

int ungetc(int character, struct FILE *stream) {
    if (stream == 0 || character < 0) {
        return -1;
    }
    stream->pushback = (int)(unsigned char)character;
    stream->eof = 0;
    return stream->pushback;
}

char *fgets(char *buffer, int size, struct FILE *stream) {
    if (buffer == 0 || size <= 0) {
        return 0;
    }
    int used = 0;
    while (used < size - 1) {
        const int character = getc(stream);
        if (character < 0) {
            break;
        }
        buffer[used++] = (char)character;
        if (character == '\n') {
            break;
        }
    }
    if (used == 0) {
        return 0;
    }
    buffer[used] = 0;
    return buffer;
}

/* getline/getdelim: read a delimited line from a FILE stream into a growing
 * buffer. kr216's size_t is 16 bits, so the capacity doubling refuses to wrap
 * instead of hanging. */
int getdelim(char **line, size_t *capacity, int delimiter,
             struct FILE *stream) {
    if (line == 0 || capacity == 0) {
        return -1;
    }
    if (*line == 0 || *capacity == 0) {
        *capacity = 128;
        *line = (char *)malloc(*capacity);
        if (*line == 0) {
            return -1;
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
            if (*capacity > 32767) {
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

int getline(char **line, size_t *capacity, struct FILE *stream) {
    return getdelim(line, capacity, '\n', stream);
}

int fputc(int character, struct FILE *stream) {
    if (stream == 0) {
        return putchar(character);
    }
    const unsigned char byte = (unsigned char)character;
    const int result = __krc_file_write(stream->descriptor, &byte, 1);
    if (result != 1) {
        stream->error = 1;
        return -1;
    }
    return (int)byte;
}

int putc(int character, struct FILE *stream) {
    return fputc(character, stream);
}

int fputs(const char *text, struct FILE *stream) {
    if (text == 0) {
        return -1;
    }
    if (stream == 0) {
        while (*text != 0) {
            putchar(*text);
            text++;
        }
        return 0;
    }
    unsigned int length = 0;
    while (text[length] != 0) {
        length++;
    }
    if (length == 0) {
        return 0;
    }
    return fwrite(text, 1u, length, stream) == length ? 0 : -1;
}

int fgetpos(struct FILE *stream, long *position) {
    if (position == 0) {
        return -1;
    }
    const long offset = ftell(stream);
    if (offset < 0) {
        return -1;
    }
    *position = offset;
    return 0;
}

int fsetpos(struct FILE *stream, const long *position) {
    if (position == 0) {
        return -1;
    }
    return fseek(stream, *position, 0);
}

struct FILE *__krc_stdin_stream(void) {
    return &standard_input;
}

struct FILE *__krc_stdout_stream(void) {
    return &standard_output;
}

struct FILE *__krc_stderr_stream(void) {
    return &standard_error;
}

/*
 * The 32-bit LCG KR32 and KR232 use, so the same seed gives the same sequence on every target
 * with a 32-bit long. kr216's unsigned int is 16 bits; the state is an unsigned long.
 */
static unsigned long random_state = 1;

void srand(unsigned int seed) {
    random_state = seed;
}

int sys_random(void) {
    random_state = random_state * 1103515245UL + 12345UL;
    return (int)((random_state >> 16) & 0x7FFFUL);
}

int rand(void) {
    return sys_random();
}

/*
 * Process termination and the atexit/quick_exit registries. kr216's crt0
 * calls __krc_run_atexit on a return from main, and exit() does the same
 * before invoking the exit syscall. _Exit and abort stop through __krc_exit
 * directly, without running any handler.
 */
/* The registries are integer arrays with a non-zero initialiser so they live in
   .data, not .bss: the kr216 backend puts function-pointer arrays in .bss (no
   data relocations), and crt0 always calls __krc_run_atexit, so a .bss registry
   would retain the whole section and with it heap_next/free_head, defeating GC
   pruning of the unused allocator. Slot 0 is a sentinel and atexit_next is the
   first free slot (1..32); handler pointers are stored as 16-bit addresses. */
static unsigned int atexit_handlers[33] = {1};
static int atexit_next = 1;

int atexit(void (*function)(void)) {
    if (function == 0 || atexit_next >= 33) {
        return -1;
    }
    atexit_handlers[atexit_next++] =
        (unsigned int)(unsigned long)(void (*)(void))function;
    return 0;
}

void __krc_run_atexit(void) {
    while (atexit_next > 1) {
        atexit_next--;
        void (*handler)(void) =
            (void (*)(void))(unsigned long)atexit_handlers[atexit_next];
        handler();
    }
}

void _Exit(int status) {
    __krc_exit(status);
}

void exit(int status) {
    __krc_run_atexit();
    __krc_exit(status);
}

void abort(void) {
    __krc_exit(134);
}

void __krc_assert_fail(const char *expression, const char *file, int line) {
    /* Keep this tiny: on KR216 a no-GC image is close to __heap_end, and a
       verbose diagnostic here (the first version was ~1 KiB) left no heap for
       the program. The expression and source file are the two useful names;
       line reporting is omitted to preserve the heap budget. No string literal
       is used, so libc.c cannot collide with a program's .str.0 on kr216. */
    (void)line;
    puts(expression);
    puts(file);
    abort();
}

static unsigned int quick_exit_handlers[17] = {1};
static int quick_exit_next = 1;

int at_quick_exit(void (*function)(void)) {
    if (function == 0 || quick_exit_next >= 17) {
        return -1;
    }
    quick_exit_handlers[quick_exit_next++] =
        (unsigned int)(unsigned long)(void (*)(void))function;
    return 0;
}

void quick_exit(int status) {
    while (quick_exit_next > 1) {
        quick_exit_next--;
        void (*handler)(void) =
            (void (*)(void))(unsigned long)quick_exit_handlers[quick_exit_next];
        handler();
    }
    _Exit(status);
}

/* kr216 has no host file-dialog vector, so the declared service reports the
 * family's "dialog backend unavailable" status rather than failing to link. */
int sys_open_dialog(char *buffer, int size) {
    (void)buffer;
    (void)size;
    return -2;
}
