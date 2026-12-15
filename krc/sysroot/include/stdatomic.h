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
 * as sequentially consistent (KR32's LL/SC path and FENCE, or the runtime hash
 * lock for the wide types; FENCE is a no-op on the sequentially consistent VM).
 *
 * 1-, 2- and 4-byte integer objects, 4-byte pointers and 4-byte floats are
 * lock-free. 8-byte integers and doubles remain atomic but are lock-based, so
 * atomic_is_lock_free reports false for them. A trivially copyable struct or
 * union is an atomic byte image: its whole object is loaded, stored or
 * exchanged under the runtime hash lock (__krc_atomic_*_bytes), so it is
 * lock-based whatever its width and atomic_is_lock_free reports false for it.
 * Aggregate compare-exchange compares value bits only: whole padding bytes,
 * bit-field padding and a union's trailing alignment padding are ignored.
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

/* Least-width and fast aliases. KR32 is ILP32: the least64 and intmax types
   are 8 bytes and use the runtime-lock atomic path. */
typedef _Atomic signed char atomic_int_least8_t;
typedef _Atomic unsigned char atomic_uint_least8_t;
typedef _Atomic short atomic_int_least16_t;
typedef _Atomic unsigned short atomic_uint_least16_t;
typedef _Atomic int atomic_int_least32_t;
typedef _Atomic unsigned int atomic_uint_least32_t;
typedef _Atomic long long atomic_int_least64_t;
typedef _Atomic unsigned long long atomic_uint_least64_t;
typedef _Atomic int atomic_int_fast8_t;
typedef _Atomic unsigned int atomic_uint_fast8_t;
typedef _Atomic int atomic_int_fast16_t;
typedef _Atomic unsigned int atomic_uint_fast16_t;
typedef _Atomic int atomic_int_fast32_t;
typedef _Atomic unsigned int atomic_uint_fast32_t;
typedef _Atomic long long atomic_int_fast64_t;
typedef _Atomic unsigned long long atomic_uint_fast64_t;
typedef _Atomic long long atomic_llong;
typedef _Atomic unsigned long long atomic_ullong;
typedef _Atomic intmax_t atomic_intmax_t;
typedef _Atomic uintmax_t atomic_uintmax_t;
/* Extension aliases matching the fixed-width names used by C++ <atomic>. */
typedef _Atomic int64_t atomic_int64_t;
typedef _Atomic uint64_t atomic_uint64_t;

/* C11 7.17.1 lock-free macros. 8-byte integers use the runtime lock, so their
   macro is 0; the 1/2/4-byte objects and pointers use LL/SC directly. */
#define ATOMIC_BOOL_LOCK_FREE 2
#define ATOMIC_CHAR_LOCK_FREE 2
#define ATOMIC_CHAR16_T_LOCK_FREE 0
#define ATOMIC_CHAR32_T_LOCK_FREE 0
#define ATOMIC_WCHAR_T_LOCK_FREE 2
#define ATOMIC_SHORT_LOCK_FREE 2
#define ATOMIC_INT_LOCK_FREE 2
#define ATOMIC_LONG_LOCK_FREE 2
#define ATOMIC_LLONG_LOCK_FREE 0
#define ATOMIC_POINTER_LOCK_FREE 2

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
