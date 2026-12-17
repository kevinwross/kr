/*
 * The kr216 C runtime. Standard input and output are the host text display (SYS 5, see
 * <krc/display.h> and docs/display-abi.md): putchar/puts/printf write through PUT_CHAR and
 * PUT_STRING, and getchar/getc read host-edited lines through READ_LINE. The console device
 * (SYS 1/SYS 2, kr216-isa.md section 14) is the debug serial port, not stdio; a program that
 * wants it calls __krc_debug_write or __krc_write directly.
 */

#include <stdarg.h>
#include <stdlib.h>

#include <krc/display.h>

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

int putchar(int c) {
    display_putc(c & 0xFF);
    return c;
}

int puts(const char *text) {
    const unsigned int length = strlen(text);
    display_puts(text);
    putchar('\n');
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

int getchar(void) {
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

/* <stdio.h> declares getc over the incomplete FILE type. Only stdin exists on this profile. */
struct FILE;

int getc(struct FILE *stream) {
    (void)stream;
    return getchar();
}

struct FILE *__krc_stdin_stream(void) {
    return 0;
}

/* The console is the only stream KR216 exposes; both output streams name it. */
struct FILE *__krc_stdout_stream(void) {
    return 0;
}

struct FILE *__krc_stderr_stream(void) {
    return 0;
}

/*
 * printf fields. Width and precision are accumulated as unsigned int and
 * saturate at KRC_PRINTF_FIELD_LIMIT -- the largest positive 16-bit int -- so a
 * long digit run cannot wrap the field to a small width; `*` widths fold
 * INT_MIN through unsigned arithmetic instead of negating it. The conversions
 * are %%, %c, %s, %d/%i, %u, %o, %x/%X, %p, %f/%F and %n, with h/hh/l/ll/z/j/t/L
 * length modifiers and the - 0 + space # flags; %F spells infinity and NaN in
 * upper case. snprintf/sprintf/vsnprintf/vsprintf share the same formatter
 * through emit_char; vprintf/fprintf/vfprintf route to the display because
 * KR216 has no open FILE streams. Forms still outside the subset --
 * %e/%E/%g/%G/%a/%A -- print their whole specifier literally, and
 * dprintf/vdprintf have no implementation. %n stores through int, long,
 * long long or signed char for the plain, l, ll and hh lengths (h/z/j/t map
 * to their 16- or 64-bit counterparts).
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

static char hex_digit(unsigned int digit, int uppercase) {
    if (digit < 10) {
        return (char)('0' + digit);
    }
    return (char)((uppercase ? 'A' : 'a') + digit - 10);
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
    char sign = 0;
    unsigned int zeros = 0;
    unsigned int padding = 0;
    unsigned int body = 0;
    unsigned int written = 0;
    unsigned int index = 0;
    if (negative) {
        sign = '-';
    } else if ((flags & KRC_PRINT_PLUS) != 0) {
        sign = '+';
    } else if ((flags & KRC_PRINT_SPACE) != 0) {
        sign = ' ';
    }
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
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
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
        for (index = 0; index < padding; index++) {
            emit_char('0');
            written++;
        }
    }
    for (index = 0; index < zeros; index++) {
        emit_char('0');
        written++;
    }
    while (count > 0) {
        emit_char(digits[--count]);
        written++;
    }
    if ((flags & KRC_PRINT_LEFT) != 0) {
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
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
    unsigned int index = 0;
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
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
    }
    for (index = 0; index < length; index++) {
        emit_char(text[index]);
        written++;
    }
    if ((flags & KRC_PRINT_LEFT) != 0) {
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
    }
    return written;
}

static unsigned int emit_character(int character, unsigned int flags,
                                   unsigned int width) {
    unsigned int padding = width > 1u ? width - 1u : 0u;
    unsigned int written = 0;
    unsigned int index = 0;
    if ((flags & KRC_PRINT_LEFT) == 0) {
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
    }
    emit_char(character);
    written++;
    if ((flags & KRC_PRINT_LEFT) != 0) {
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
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
    char sign = 0;
    unsigned int padding = 0;
    unsigned int written = 0;
    unsigned int index = 0;
    unsigned int body = 0;
    if (negative) {
        sign = '-';
    } else if ((flags & KRC_PRINT_PLUS) != 0) {
        sign = '+';
    } else if ((flags & KRC_PRINT_SPACE) != 0) {
        sign = ' ';
    }
    body = 3u + (unsigned int)(sign != 0);
    if (width > body) {
        padding = width - body;
    }
    if ((flags & KRC_PRINT_LEFT) == 0) {
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
    }
    if (sign != 0) {
        emit_char(sign);
        written++;
    }
    for (index = 0; index < 3u; index++) {
        emit_char(text[index]);
        written++;
    }
    if ((flags & KRC_PRINT_LEFT) != 0) {
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
    }
    return written;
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
    char sign = 0;
    unsigned int integer_digits = 1;
    unsigned int leading_frac_zeros = 0;
    unsigned int point = 0;
    unsigned int body = 0;
    unsigned int padding = 0;
    unsigned int written = 0;
    unsigned int index = 0;
    const int zero_pad = (flags & KRC_PRINT_LEFT) == 0 &&
                         (flags & KRC_PRINT_ZERO) != 0;
    if (negative) {
        sign = '-';
    } else if ((flags & KRC_PRINT_PLUS) != 0) {
        sign = '+';
    } else if ((flags & KRC_PRINT_SPACE) != 0) {
        sign = ' ';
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
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
    }
    if (sign != 0) {
        emit_char(sign);
        written++;
    }
    if (zero_pad) {
        for (index = 0; index < padding; index++) {
            emit_char('0');
            written++;
        }
    }
    if (count > precision) {
        for (index = count; index > precision; index--) {
            emit_char(digits[index - 1]);
            written++;
        }
    } else {
        emit_char('0');
        written++;
    }
    if (point != 0) {
        emit_char('.');
        written++;
    }
    if (precision > 0) {
        for (index = 0; index < leading_frac_zeros; index++) {
            emit_char('0');
            written++;
        }
        const unsigned int fractional =
            count > precision ? precision : count;
        for (index = fractional; index > 0; index--) {
            emit_char(digits[index - 1]);
            written++;
        }
    }
    if ((flags & KRC_PRINT_LEFT) != 0) {
        for (index = 0; index < padding; index++) {
            emit_char(' ');
            written++;
        }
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

/* 5^p for p = 0..15, three little-endian 16-bit limbs each. The table is 96
 * bytes of data; computing the power in a loop measured 276 bytes larger in
 * the startrek image because the loop's 32-bit carry chain costs more code
 * than the table. */
static const unsigned int five_power_table[48] = {
    1u, 0u, 0u, 5u, 0u, 0u, 25u, 0u,
    0u, 125u, 0u, 0u, 625u, 0u, 0u, 3125u,
    0u, 0u, 15625u, 0u, 0u, 12589u, 1u, 0u,
    62945u, 5u, 0u, 52581u, 29u, 0u, 761u, 149u,
    0u, 3805u, 745u, 0u, 19025u, 3725u, 0u, 29589u,
    18626u, 0u, 16873u, 27596u, 1u, 18829u, 6909u, 7u,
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
static unsigned int emit_float(double value, unsigned int flags,
                               unsigned int width, unsigned int precision,
                               int precision_set) {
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
    if (precision_set == 0) {
        precision = 6u;
    }
    if (precision > KRC_PRINTF_FLOAT_PRECISION_LIMIT) {
        precision = KRC_PRINTF_FLOAT_PRECISION_LIMIT;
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
    int i;

    memset(float_product, 0, sizeof float_product);

    for (i = 0; i < 4; i++) {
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

    memset(float_scaled, 0, sizeof float_scaled);

    const int shift = binary_exponent + (int)precision;
    if (shift >= 0) {
        const int word_shift = shift / 16;
        const int bit_shift = shift % 16;
        for (i = 0; i < 9; i++) {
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
    } else {
        const int right = 0 - shift;
        const int word_shift = right / 16;
        const int bit_shift = right % 16;
        for (i = 0; i < 9; i++) {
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
        /* Round-half-to-even on the dropped bits: bit right-1 is the half bit,
           the bits below it are the sticky bits. */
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
            for (i = 0; i < 10 && carry != 0; i++) {
                const unsigned int old = float_scaled[i];
                float_scaled[i] = (unsigned int)(old + carry);
                carry = float_scaled[i] < old ? 1u : 0u;
            }
        }
    }

    int top = 79;
    while (top > 0 && float_scaled[top] == 0) {
        top--;
    }
    unsigned int digit_count = 0;
    if (top == 0 && float_scaled[0] == 0) {
        float_decimal[0] = '0';
        digit_count = 1;
    } else {
        for (;;) {
            unsigned int remainder = 0;
            for (i = top; i >= 0; i--) {
                const unsigned long current =
                    ((unsigned long)remainder << 16) | float_scaled[i];
                float_scaled[i] = (unsigned int)(current / 10000UL);
                remainder = (unsigned int)(current % 10000UL);
            }
            for (int digit = 0; digit < 4; digit++) {
                float_decimal[digit_count++] =
                    (char)('0' + (remainder % 10u));
                remainder /= 10u;
            }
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
    }
    return emit_float_field(float_decimal, digit_count, negative, flags, width,
                            precision, (flags & KRC_PRINT_ALT) != 0);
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
        index++;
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
        unsigned int width = 0;
        if (format[index] == '*') {
            index++;
            const int argument = va_arg(arguments, int);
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
        unsigned int precision = 0;
        int precision_set = 0;
        if (format[index] == '.') {
            precision_set = 1;
            index++;
            if (format[index] == '*') {
                index++;
                const int argument = va_arg(arguments, int);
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
        int long_count = 0;
        int narrow = 0;
        while (format[index] == 'l') {
            long_count++;
            index++;
        }
        /* int/short/size_t/ptrdiff_t are all 16 bits on KR216, so h, z and t
         * need only be consumed; hh narrows integer and %n values to 8 bits;
         * j is intmax_t (long long); L is long double (the 64-bit double). */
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
        const char conversion = format[index];
        char digits[24];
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
        if (conversion == 'f' || conversion == 'F') {
            written += emit_float(va_arg(arguments, double),
                                  flags | (conversion == 'F' ? KRC_PRINT_UPPER : 0u),
                                  width, precision, precision_set);
            index++;
            continue;
        }
        if (conversion == 'n') {
            store_count(va_arg(arguments, void *), long_count, narrow, written);
            index++;
            continue;
        }
        if (conversion == 'd' || conversion == 'i') {
            int negative = 0;
            unsigned int count = 0;
            if (long_count >= 2) {
                const long long value = va_arg(arguments, long long);
                unsigned long long magnitude = (unsigned long long)value;
                if (value < 0) {
                    negative = 1;
                    __krc_negate64((unsigned int *)&magnitude);
                }
                count = collect_unsigned_long_long(magnitude, 10, precision,
                                                   precision_set, 0, digits);
            } else if (long_count == 1) {
                const long value = va_arg(arguments, long);
                unsigned long magnitude = (unsigned long)value;
                if (value < 0) {
                    negative = 1;
                    magnitude = __krc_negate32(magnitude);
                }
                count = collect_unsigned_long(magnitude, 10, precision,
                                              precision_set, 0, digits);
            } else {
                int value = va_arg(arguments, int);
                if (narrow != 0) {
                    value = (int)(signed char)value;
                }
                unsigned int magnitude = (unsigned int)value;
                if (value < 0) {
                    negative = 1;
                    magnitude = 0u - magnitude;
                }
                count = collect_unsigned(magnitude, 10, precision,
                                         precision_set, 0, digits);
            }
            written += emit_field(digits, count, negative, 0, flags, width,
                                  precision_set ? precision : 0u, precision_set);
            index++;
            continue;
        }
        if (conversion == 'u') {
            unsigned int count = 0;
            if (long_count >= 2) {
                count = collect_unsigned_long_long(
                    va_arg(arguments, unsigned long long), 10, precision,
                    precision_set, 0, digits);
            } else if (long_count == 1) {
                count = collect_unsigned_long(va_arg(arguments, unsigned long),
                                              10, precision, precision_set, 0,
                                              digits);
            } else {
                unsigned int value = va_arg(arguments, unsigned int);
                if (narrow != 0) {
                    value &= 0xFFu;
                }
                count = collect_unsigned(value, 10, precision, precision_set,
                                         0, digits);
            }
            written += emit_field(digits, count, 0, 0,
                                  flags & ~(KRC_PRINT_PLUS | KRC_PRINT_SPACE |
                                            KRC_PRINT_ALT),
                                  width, precision_set ? precision : 0u,
                                  precision_set);
            index++;
            continue;
        }
        if (conversion == 'o') {
            unsigned int count = 0;
            if (long_count >= 2) {
                count = collect_unsigned_long_long(
                    va_arg(arguments, unsigned long long), 8, precision,
                    precision_set, 0, digits);
            } else if (long_count == 1) {
                count = collect_unsigned_long(va_arg(arguments, unsigned long),
                                              8, precision, precision_set, 0,
                                              digits);
            } else {
                unsigned int value = va_arg(arguments, unsigned int);
                if (narrow != 0) {
                    value &= 0xFFu;
                }
                count = collect_unsigned(value, 8, precision, precision_set,
                                         0, digits);
            }
            unsigned int minimum = precision_set ? precision : 0u;
            if ((flags & KRC_PRINT_ALT) != 0) {
                /* %#o forces the first digit to be 0, increasing the precision
                   only when the digits do not already start with one. */
                unsigned int alternate_minimum = count;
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
            written += emit_field(digits, count, 0, 0,
                                  flags & ~(KRC_PRINT_PLUS | KRC_PRINT_SPACE),
                                  width, minimum, precision_set);
            index++;
            continue;
        }
        if (conversion == 'x' || conversion == 'X') {
            const int uppercase = conversion == 'X';
            int prefix_kind = 0;
            unsigned int count = 0;
            if (long_count >= 2) {
                const unsigned long long value =
                    va_arg(arguments, unsigned long long);
                prefix_kind = (flags & KRC_PRINT_ALT) != 0 && value != 0
                                  ? (uppercase ? 2 : 1)
                                  : 0;
                count = collect_unsigned_long_long(value, 16, precision,
                                                   precision_set, uppercase,
                                                   digits);
            } else if (long_count == 1) {
                const unsigned long value = va_arg(arguments, unsigned long);
                prefix_kind = (flags & KRC_PRINT_ALT) != 0 && value != 0
                                  ? (uppercase ? 2 : 1)
                                  : 0;
                count = collect_unsigned_long(value, 16, precision,
                                              precision_set, uppercase, digits);
            } else {
                unsigned int value = va_arg(arguments, unsigned int);
                if (narrow != 0) {
                    value &= 0xFFu;
                }
                prefix_kind = (flags & KRC_PRINT_ALT) != 0 && value != 0
                                  ? (uppercase ? 2 : 1)
                                  : 0;
                count = collect_unsigned(value, 16, precision, precision_set,
                                         uppercase, digits);
            }
            written += emit_field(digits, count, 0, prefix_kind,
                                  flags & ~(KRC_PRINT_PLUS | KRC_PRINT_SPACE),
                                  width, precision_set ? precision : 0u,
                                  precision_set);
            index++;
            continue;
        }
        if (conversion == 'p') {
            const unsigned int value =
                (unsigned int)va_arg(arguments, void *);
            const unsigned int count = collect_unsigned(
                value, 16, precision, precision_set, 0, digits);
            written += emit_field(digits, count, 0, 1,
                                  flags & ~(KRC_PRINT_PLUS | KRC_PRINT_SPACE |
                                            KRC_PRINT_ALT),
                                  width, precision_set ? precision : 0u,
                                  precision_set);
            index++;
            continue;
        }
        if (conversion == 0) {
            for (int literal = spec_start; literal < index; literal++) {
                emit_char(format[literal]);
                written++;
            }
            break;
        }
        for (int literal = spec_start; literal <= index; literal++) {
            emit_char(format[literal]);
            written++;
        }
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

/* KR216 exposes only the display console; there are no open FILE streams, and
 * stdout/stderr both name that console. fprintf/vfprintf therefore direct
 * their output to the display and ignore the FILE pointer, like the existing
 * stdin-only FILE stubs. dprintf/vdprintf remain outside the subset. */
int vfprintf(struct FILE *stream, const char *format, va_list arguments) {
    (void)stream;
    return format_output(format, arguments);
}

int fprintf(struct FILE *stream, const char *format, ...) {
    (void)stream;
    va_list arguments;
    va_start(arguments, format);
    const int written = format_output(format, arguments);
    va_end(arguments);
    return written;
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
