/*
 * The kr216 C runtime. Standard input and output are the host text display (SYS 5, see
 * <krc/display.h> and docs/display-abi.md): putchar/puts/printf write through PUT_CHAR and
 * PUT_STRING, and getchar/getc read host-edited lines through READ_LINE. The console device
 * (SYS 1/SYS 2, kr216-isa.md section 14) is the debug serial port, not stdio; a program that
 * wants it calls __krc_debug_write or __krc_write directly.
 */

#include <stdarg.h>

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

extern char __heap_start[];
extern char __heap_end[];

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
 * The family allocator (krc32/runtime/libc.c and krc232/runtime/libc_full.c):
 * a block carries a header, freed blocks are pushed on a LIFO free list,
 * malloc scans that list first-fit and otherwise carves from the cursor, and
 * blocks are neither split nor coalesced. KR216's pointers and unsigned int
 * are 16 bits, so the header is four bytes, requests round up to a multiple of
 * 2, and the bounds arithmetic stays inside 16 bits: the cursor is never
 * advanced past __heap_end and a request too large for the 16-bit size field
 * returns null instead of wrapping.
 */
struct heap_header {
    unsigned int size;
    struct heap_header *next;
};

static unsigned char *heap_next;
static struct heap_header *free_head;

void *malloc(unsigned int size) {
    if (size == 0xFFFFu) {
        return 0;
    }
    size = (size + 1) & 0xFFFEu;
    struct heap_header *previous = 0;
    struct heap_header *header = free_head;
    while (header != 0) {
        if (header->size >= size) {
            if (previous != 0) {
                previous->next = header->next;
            } else {
                free_head = header->next;
            }
            return (void *)(header + 1);
        }
        previous = header;
        header = header->next;
    }

    if (heap_next == 0) {
        heap_next = __heap_start;
    }
    const unsigned int limit = (unsigned int)__heap_end;
    const unsigned int next = (unsigned int)heap_next;
    if (next == 0 || next >= limit ||
        limit - next < sizeof(struct heap_header)) {
        return 0;
    }
    const unsigned int available = limit - next - sizeof(struct heap_header);
    if (size > available) {
        return 0;
    }
    header = (struct heap_header *)heap_next;
    header->size = size;
    header->next = 0;
    heap_next = (unsigned char *)(next + sizeof(struct heap_header) + size);
    return (void *)(header + 1);
}

void free(void *pointer) {
    if (pointer == 0) {
        return;
    }
    struct heap_header *header = (struct heap_header *)pointer - 1;
    header->next = free_head;
    free_head = header;
}

void *calloc(unsigned int count, unsigned int size) {
    /* unsigned int is 16 bits here, so the product can wrap. A request whose
       byte count does not fit the 16-bit size is refused, not silently
       shortened to the wrapped count. */
    if (count != 0 && size > 0xFFFFu / count) {
        return 0;
    }
    const unsigned int total = count * size;
    unsigned char *result = (unsigned char *)malloc(total);
    if (result == 0) {
        return 0;
    }
    for (unsigned int index = 0; index < total; index++) {
        result[index] = 0;
    }
    return result;
}

void *realloc(void *pointer, unsigned int size) {
    if (pointer == 0) {
        return malloc(size);
    }
    struct heap_header *header = (struct heap_header *)pointer - 1;
    unsigned char *replacement = (unsigned char *)malloc(size);
    if (replacement == 0) {
        return 0;
    }
    unsigned int copy = header->size;
    if (copy > size) {
        copy = size;
    }
    for (unsigned int index = 0; index < copy; index++) {
        replacement[index] = ((unsigned char *)pointer)[index];
    }
    free(pointer);
    return replacement;
}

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

static int print_unsigned(unsigned int value, unsigned int base) {
    char buffer[16];
    int length = 0;
    do {
        const unsigned int digit = value % base;
        buffer[length++] = (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
        value /= base;
    } while (value != 0);
    for (int index = length - 1; index >= 0; index--) {
        putchar(buffer[index]);
    }
    return length;
}

static int print_unsigned_long(unsigned long value, unsigned int base) {
    char buffer[24];
    int length = 0;
    do {
        const unsigned int digit = (unsigned int)(value % base);
        buffer[length++] = (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
        value /= base;
    } while (value != 0);
    for (int index = length - 1; index >= 0; index--) {
        putchar(buffer[index]);
    }
    return length;
}

static int print_unsigned_long_long(unsigned long long value, unsigned int base) {
    unsigned int words[4];
    unsigned int *source = (unsigned int *)&value;
    int i = 0;
    while (i < 4) {
        words[i] = source[i];
        i++;
    }
    if (base == 16) {
        int written = 0;
        int started = 0;
        int word = 3;
        while (word >= 0) {
            int shift = 12;
            while (shift >= 0) {
                const unsigned int digit = (words[word] >> shift) & 0xF;
                if (digit != 0 || started != 0 || (word == 0 && shift == 0)) {
                    putchar((char)(digit < 10 ? '0' + digit : 'a' + digit - 10));
                    written++;
                    started = 1;
                }
                shift -= 4;
            }
            word--;
        }
        return written;
    }
    unsigned int digits[8];
    i = 0;
    while (i < 8) {
        digits[i] = 0;
        i++;
    }
    i = 0;
    while (i < 8) {
        digits[i] = (words[i / 2] >> ((i % 2) * 8)) & 0xFF;
        i++;
    }
    char buffer[24];
    int length = 0;
    int non_zero = 0;
    i = 7;
    while (i >= 0) {
        if (digits[i] != 0) non_zero = 1;
        i--;
    }
    if (non_zero == 0) {
        putchar('0');
        return 1;
    }
    while (non_zero != 0) {
        unsigned int remainder = 0;
        int byte = 7;
        while (byte >= 0) {
            const unsigned int current = remainder * 256 + digits[byte];
            digits[byte] = current / 10;
            remainder = current % 10;
            byte--;
        }
        buffer[length++] = (char)('0' + remainder);
        non_zero = 0;
        byte = 7;
        while (byte >= 0) {
            if (digits[byte] != 0) non_zero = 1;
            byte--;
        }
    }
    for (i = length - 1; i >= 0; i--) {
        putchar(buffer[i]);
    }
    return length;
}

int printf(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    int written = 0;
    int index = 0;
    while (format[index] != 0) {
        if (format[index] != '%') {
            putchar(format[index++]);
            written++;
            continue;
        }
        index++;
        if (format[index] == '%') {
            putchar('%');
            index++;
            written++;
            continue;
        }
        int long_count = 0;
        while (format[index] == 'l') {
            long_count++;
            index++;
        }
        if (format[index] == 'c') {
            putchar(va_arg(arguments, int));
            index++;
            written++;
            continue;
        }
        if (format[index] == 's') {
            const char *text = va_arg(arguments, const char *);
            const unsigned int length = strlen(text);
            display_puts(text);
            written += (int)length;
            index++;
            continue;
        }
        if (format[index] == 'd' || format[index] == 'i') {
            if (long_count >= 2) {
                long long value = va_arg(arguments, long long);
                unsigned long long magnitude = (unsigned long long)value;
                if (value < 0) {
                    __krc_negate64((unsigned int *)&magnitude);
                    putchar('-');
                    written++;
                }
                written += print_unsigned_long_long(magnitude, 10);
            } else if (long_count == 1) {
                long value = va_arg(arguments, long);
                unsigned long magnitude = (unsigned long)value;
                if (value < 0) {
                    magnitude = __krc_negate32(magnitude);
                    putchar('-');
                    written++;
                }
                written += print_unsigned_long(magnitude, 10);
            } else {
                int value = va_arg(arguments, int);
                if (value < 0) {
                    putchar('-');
                    written++;
                    value = -value;
                }
                written += print_unsigned((unsigned int)value, 10);
            }
            index++;
            continue;
        }
        if (format[index] == 'u') {
            if (long_count >= 2) {
                written += print_unsigned_long_long(va_arg(arguments, unsigned long long), 10);
            } else if (long_count == 1) {
                written += print_unsigned_long(va_arg(arguments, unsigned long), 10);
            } else {
                written += print_unsigned(va_arg(arguments, unsigned int), 10);
            }
            index++;
            continue;
        }
        if (format[index] == 'x') {
            if (long_count >= 2) {
                written += print_unsigned_long_long(va_arg(arguments, unsigned long long), 16);
            } else if (long_count == 1) {
                written += print_unsigned_long(va_arg(arguments, unsigned long), 16);
            } else {
                written += print_unsigned(va_arg(arguments, unsigned int), 16);
            }
            index++;
            continue;
        }
        putchar('%');
        putchar(format[index]);
        written += 2;
        index++;
    }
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
