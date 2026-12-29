#ifndef KRC_STDLIB_H
#define KRC_STDLIB_H

#include <stddef.h>

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1

void exit(int status);
void abort(void);
void _Exit(int status);

/* krc extension: release the calling guest for `milliseconds` on the host and
 * return once that much time has passed. This is milliseconds, not the POSIX
 * seconds of `sleep(unsigned int)` in <unistd.h>; that header and function are
 * not provided. The value is a 32-bit unsigned long on every target, and the
 * linked runtime supplies the implementation (KR32 fileio.s, KR216 syscalls.s,
 * KR232 libc.c/libc_full.c/libc_user.c plus the kernel's SYS 64 forwarding). */
void sleep(unsigned long milliseconds);

void *malloc(size_t size);
void *calloc(size_t count, size_t size);
void *realloc(void *pointer, size_t size);
void free(void *pointer);

int atoi(const char *text);
long atol(const char *text);
long strtol(const char *text, char **end, int base);
unsigned long strtoul(const char *text, char **end, int base);

int abs(int value);
long labs(long value);

/* This profile returns aggregates in registers, which IP16 cannot do, so the
 * struct-returning division helpers are absent there. */
#ifndef __kr16__
typedef struct div_t {
    int quot;
    int rem;
} div_t;

typedef struct ldiv_t {
    long quot;
    long rem;
} ldiv_t;

#if KRC_HAS_LONG_LONG
typedef struct lldiv_t {
    long long quot;
    long long rem;
} lldiv_t;
#endif

div_t div(int numerator, int denominator);
ldiv_t ldiv(long numerator, long denominator);
#if KRC_HAS_LONG_LONG
lldiv_t lldiv(long long numerator, long long denominator);
#endif
#endif

/* The IP16 profile has no 64-bit integer or floating-point type, so those
 * declarations are absent there and using the type is diagnosed. A profile with
 * floating point but no 64-bit integer -- kr232 -- keeps double and loses the
 * long-long entries. */
#ifndef __kr16__
double atof(const char *text);
double strtod(const char *text, char **end);
long double strtold(const char *text, char **end);
#endif
#if KRC_HAS_LONG_LONG
long long atoll(const char *text);
long long strtoll(const char *text, char **end, int base);
unsigned long long strtoull(const char *text, char **end, int base);
long long llabs(long long value);
#endif

void qsort(void *base, size_t count, size_t size,
           int (*compare)(const void *, const void *));
void *bsearch(const void *key, const void *base, size_t count, size_t size,
              int (*compare)(const void *, const void *));

char *getenv(const char *name);
int setenv(const char *name, const char *value, int overwrite);
int unsetenv(const char *name);
int atexit(void (*function)(void));
int at_quick_exit(void (*function)(void));
void quick_exit(int status);

void srand(unsigned int seed);
int rand(void);
int sys_random(void);

/* krc extension: a snapshot of the runtime heap for diagnostics. `heap_start` and
 * `heap_limit` are the linker's `__heap_start`/`__heap_end` bounds; `total_bytes`
 * is their difference (0 when an overfull image put the limit below the start).
 * `top_bytes` is the unallocated region from the bump cursor to `heap_limit` (the
 * bytes a future fresh block carves from; it has no header and is not on the free
 * list, so it is counted separately). The first block is aligned up to the
 * target's request alignment (2 on KR216, 8 on KR32/KR232); KR232's linker aligns
 * `__heap_start` to 4, so up to four bytes after `heap_start` are padding and the
 * empty-heap `top_bytes` can be up to four less than `total_bytes`.
 * `free_blocks`, `free_bytes`, `smallest_free`, `largest_free` and
 * `average_free` describe the unordered free list only: the sum of free payload
 * sizes, the payload-size extremes and their integer mean, all 0 when the list
 * is empty. `malloc` takes the lowest-address fitting block from that list.
 * `_heapwalk` walks the free list without validating it and returns 0, or -1
 * for a null pointer. */
struct heap_info {
    unsigned int heap_start;
    unsigned int heap_limit;
    unsigned int total_bytes;
    unsigned int top_bytes;
    unsigned int free_blocks;
    unsigned int free_bytes;
    unsigned int smallest_free;
    unsigned int largest_free;
    unsigned int average_free;
};

int _heapwalk(struct heap_info *info);

#endif
