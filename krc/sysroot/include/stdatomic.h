#ifndef KRC_STDATOMIC_H
#define KRC_STDATOMIC_H

#if defined(KRC_ATOMIC_H)
#error "<stdatomic.h> and <atomic> are alternatives; include only one in a translation unit"
#endif

/*
 * C11 atomics for KR32.
 *
 * The compiler's __atomic_* builtins are the implementation: every operation
 * below names one of them, and all memory orders are accepted and implemented
 * as sequentially consistent (the KR32 backend lowers them with LL/SC and
 * FENCE; FENCE is a no-op on the sequentially consistent VM).
 *
 * Only 1-, 2- and 4-byte integer objects and 4-byte pointers are represented.
 * The 64-bit atomic names expand to declarations Sema diagnoses rather than
 * typedefs the header itself would fail on, and atomic aggregates are absent:
 * KR32's atomic primitive is a single word.
 */

#if !defined(__kr32__)
#error "<stdatomic.h> requires a target with atomics; KR32 is the only target that provides them"
#else

#include <stddef.h>
#include <stdint.h>

/* The memory_order enumerators are accepted by every builtin and all behave as
   memory_order_seq_cst; the values match GCC's so a hand-written literal 0..5
   also works. */
typedef enum {
    memory_order_relaxed = 0,
    memory_order_consume = 1,
    memory_order_acquire = 2,
    memory_order_release = 3,
    memory_order_acq_rel = 4,
    memory_order_seq_cst = 5
} memory_order;

typedef _Atomic _Bool atomic_bool;
typedef _Atomic char atomic_char;
typedef _Atomic signed char atomic_schar;
typedef _Atomic unsigned char atomic_uchar;
typedef _Atomic short atomic_short;
typedef _Atomic unsigned short atomic_ushort;
typedef _Atomic int atomic_int;
typedef _Atomic unsigned int atomic_uint;
typedef _Atomic long atomic_long;
typedef _Atomic unsigned long atomic_ulong;
/* wchar_t is int on KR32, so it is a supported 4-byte atomic object. */
typedef _Atomic wchar_t atomic_wchar_t;
typedef _Atomic intptr_t atomic_intptr_t;
typedef _Atomic uintptr_t atomic_uintptr_t;
typedef _Atomic size_t atomic_size_t;
typedef _Atomic ptrdiff_t atomic_ptrdiff_t;

/* Least-width aliases for the supported 8-, 16- and 32-bit objects. The
   least64 and intmax variants are 64-bit on KR32 and are intentionally not
   declared while the atomic primitive is one word. */
typedef _Atomic signed char atomic_int_least8_t;
typedef _Atomic unsigned char atomic_uint_least8_t;
typedef _Atomic short atomic_int_least16_t;
typedef _Atomic unsigned short atomic_uint_least16_t;
typedef _Atomic int atomic_int_least32_t;
typedef _Atomic unsigned int atomic_uint_least32_t;
typedef _Atomic int atomic_int_fast8_t;
typedef _Atomic unsigned int atomic_uint_fast8_t;
typedef _Atomic int atomic_int_fast16_t;
typedef _Atomic unsigned int atomic_uint_fast16_t;
typedef _Atomic int atomic_int_fast32_t;
typedef _Atomic unsigned int atomic_uint_fast32_t;

/* 64-bit atomic types are not representable while the atomic primitive is a
   single word. These are macros rather than typedefs so including the header
   succeeds and a use expands to a declaration Sema diagnoses clearly. */
#define atomic_llong _Atomic long long
#define atomic_ullong _Atomic unsigned long long
#define atomic_int_least64_t _Atomic long long
#define atomic_uint_least64_t _Atomic unsigned long long
#define atomic_int_fast64_t _Atomic long long
#define atomic_uint_fast64_t _Atomic unsigned long long
#define atomic_intmax_t _Atomic intmax_t
#define atomic_uintmax_t _Atomic uintmax_t

#define ATOMIC_VAR_INIT(value) (value)

/* atomic_flag is a one-byte atomic object; test-and-set and clear are the two
   operations C11 defines for it. */
typedef _Atomic unsigned char atomic_flag;
#define ATOMIC_FLAG_INIT 0

#define atomic_init(obj, value) __atomic_store_n((obj), (value), memory_order_seq_cst)
#define kill_dependency(value) (value)

#define atomic_thread_fence(order) __atomic_thread_fence(order)
#define atomic_signal_fence(order) __atomic_signal_fence(order)
#define atomic_is_lock_free(obj) __atomic_is_lock_free(sizeof(*(obj)), (obj))

/* Every macro definition is one physical line: the krc preprocessor groups a
   directive by physical line and does not join a trailing backslash. */
#define atomic_load(obj) __atomic_load_n((obj), memory_order_seq_cst)
#define atomic_load_explicit(obj, order) __atomic_load_n((obj), (order))
#define atomic_store(obj, value) __atomic_store_n((obj), (value), memory_order_seq_cst)
#define atomic_store_explicit(obj, value, order) __atomic_store_n((obj), (value), (order))
#define atomic_exchange(obj, value) __atomic_exchange_n((obj), (value), memory_order_seq_cst)
#define atomic_exchange_explicit(obj, value, order) __atomic_exchange_n((obj), (value), (order))

#define atomic_compare_exchange_strong(obj, expected, desired) __atomic_compare_exchange_n((obj), (expected), (desired), 0, memory_order_seq_cst, memory_order_seq_cst)
#define atomic_compare_exchange_weak(obj, expected, desired) __atomic_compare_exchange_n((obj), (expected), (desired), 1, memory_order_seq_cst, memory_order_seq_cst)
#define atomic_compare_exchange_strong_explicit(obj, expected, desired, success, failure) __atomic_compare_exchange_n((obj), (expected), (desired), 0, (success), (failure))
#define atomic_compare_exchange_weak_explicit(obj, expected, desired, success, failure) __atomic_compare_exchange_n((obj), (expected), (desired), 1, (success), (failure))

#define atomic_fetch_add(obj, arg) __atomic_fetch_add((obj), (arg), memory_order_seq_cst)
#define atomic_fetch_add_explicit(obj, arg, order) __atomic_fetch_add((obj), (arg), (order))
#define atomic_fetch_sub(obj, arg) __atomic_fetch_sub((obj), (arg), memory_order_seq_cst)
#define atomic_fetch_sub_explicit(obj, arg, order) __atomic_fetch_sub((obj), (arg), (order))
#define atomic_fetch_and(obj, arg) __atomic_fetch_and((obj), (arg), memory_order_seq_cst)
#define atomic_fetch_and_explicit(obj, arg, order) __atomic_fetch_and((obj), (arg), (order))
#define atomic_fetch_or(obj, arg) __atomic_fetch_or((obj), (arg), memory_order_seq_cst)
#define atomic_fetch_or_explicit(obj, arg, order) __atomic_fetch_or((obj), (arg), (order))
#define atomic_fetch_xor(obj, arg) __atomic_fetch_xor((obj), (arg), memory_order_seq_cst)
#define atomic_fetch_xor_explicit(obj, arg, order) __atomic_fetch_xor((obj), (arg), (order))

#define atomic_flag_test_and_set(obj) __atomic_test_and_set((obj), memory_order_seq_cst)
#define atomic_flag_test_and_set_explicit(obj, order) __atomic_test_and_set((obj), (order))
#define atomic_flag_clear(obj) __atomic_clear((obj), memory_order_seq_cst)
#define atomic_flag_clear_explicit(obj, order) __atomic_clear((obj), (order))

#endif /* __kr32__ */

#endif /* KRC_STDATOMIC_H */
