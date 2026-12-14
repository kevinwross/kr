#pragma once
#define KRC_KR32_THREAD_HPP 1

// Minimal guest thread/atomic/synchronization surface for krc on KR32. This is
// the krc-compatible copy of vm/kr32/include/kr32/thread.hpp; keep the two
// files identical.
//
// krc flattens namespaces: the functions and types below are reachable
// unqualified and through namespace qualifiers (kr32::, std::), so
// `std::this_thread::yield()` names the same function as `yield()` and
// `std::mutex` is `mutex`. There is therefore no separate `namespace std`
// block: the old copy redeclared thread/mutex/atomic_int/this_thread there, and
// its `std::thread::id` return type did not parse under krc. Nested class names
// are not flattened: the static member resolves as
// `thread::hardware_concurrency()`, not through `std::thread::` (krc's
// qualified-name lookup does not reach a static member through two qualifiers),
// and the nested `id` typedef cannot be spelled in a declaration. The top-level
// sleep_for/sleep_until below serve std::this_thread::sleep_for and sleep_until
// through the flattening, so this_thread declares only yield and get_id;
// get_id returns int, as the kr32 entry point does.
//
// The syscall vectors are the kr32 kernel thread ABI: 40 time, 44 create,
// 45 join, 46 yield, 47 exit, 48 futex wait, 49 futex wake, 50 self. The raw
// kr32 VM host answers 40, 46 and 50 without a kernel, so yield, get_id and a
// zero-duration sleep run in a plain image; create, join, exit, futex wait and
// futex wake need a kernel and fault on the raw VM.
//
// atomic_int is the kr32 struct below. When <atomic> is included first its
// flattened atomic_int (the standard typedef) takes the name instead, so the
// struct is guarded; including thread.hpp first hides only that typedef in
// <atomic> and keeps this kr32 type and its compare_exchange(int*, int).

namespace kr32 {

inline int thread_create(int entry, int arg, int stack_size = 0) {
    return __builtin_kr32_syscall(44, entry, arg, stack_size);
}
inline int thread_join(int handle) {
    return __builtin_kr32_syscall(45, handle, 0, 0);
}
inline void thread_yield() {
    (void)__builtin_kr32_syscall(46, 0, 0, 0);
}
inline void thread_exit(int code) {
    (void)__builtin_kr32_syscall(47, code, 0, 0);
}
inline int thread_self() {
    return __builtin_kr32_syscall(50, 0, 0, 0);
}
inline void sleep_for(int milliseconds) {
    if (milliseconds <= 0) {
        return;
    }
    const int start = (int)__builtin_kr32_syscall(40, 0, 0, 0);
    const int seconds = (milliseconds + 999) / 1000;
    while ((int)__builtin_kr32_syscall(40, 0, 0, 0) - start < seconds) {
        thread_yield();
    }
}
inline void sleep_until(int seconds) {
    if (seconds <= 0) {
        return;
    }
    while ((int)__builtin_kr32_syscall(40, 0, 0, 0) < seconds) {
        thread_yield();
    }
}
inline int futex_wait(int* address, int expected) {
    return __builtin_kr32_syscall(48, (int)address, expected, 0);
}
inline int futex_wake(int* address, int count) {
    return __builtin_kr32_syscall(49, (int)address, count, 0);
}

#ifndef KRC_ATOMIC_H
struct atomic_int {
    int value;
    atomic_int() { value = 0; }
    explicit atomic_int(int initial) { value = initial; }
    int load() { return __atomic_load_n(&value, 0); }
    void store(int next) { __atomic_store_n(&value, next, 0); }
    int fetch_add(int delta) { return __atomic_fetch_add(&value, delta, 0); }
    bool compare_exchange(int* expected, int desired) {
        return __atomic_compare_exchange_n(&value, expected, desired, 0, 0, 0);
    }
};
#endif

struct mutex {
    int state;
    mutex() { state = 0; }
    void lock() {
        int expected = 0;
        while (!__atomic_compare_exchange_n(&state, &expected, 1, 0, 0, 0)) {
            expected = 0;
            futex_wait(&state, 1);
        }
    }
    bool try_lock() {
        int expected = 0;
        return __atomic_compare_exchange_n(&state, &expected, 1, 0, 0, 0);
    }
    bool try_lock_for(int milliseconds) {
        if (try_lock()) {
            return true;
        }
        if (milliseconds <= 0) {
            return false;
        }
        const int start = (int)__builtin_kr32_syscall(40, 0, 0, 0);
        const int seconds = (milliseconds + 999) / 1000;
        while ((int)__builtin_kr32_syscall(40, 0, 0, 0) - start < seconds) {
            thread_yield();
            if (try_lock()) {
                return true;
            }
        }
        return false;
    }
    void unlock() {
        __atomic_store_n(&state, 0, 0);
        futex_wake(&state, 1);
    }
};

struct recursive_mutex {
    int state;
    int owner;
    int count;
    recursive_mutex() {
        state = 0;
        owner = 0;
        count = 0;
    }
    void lock() {
        const int self = thread_self();
        if (owner == self) {
            count = count + 1;
            return;
        }
        int expected = 0;
        while (!__atomic_compare_exchange_n(&state, &expected, 1, 0, 0, 0)) {
            expected = 0;
            futex_wait(&state, 1);
        }
        owner = self;
        count = 1;
    }
    bool try_lock() {
        const int self = thread_self();
        if (owner == self) {
            count = count + 1;
            return true;
        }
        int expected = 0;
        if (!__atomic_compare_exchange_n(&state, &expected, 1, 0, 0, 0)) {
            return false;
        }
        owner = self;
        count = 1;
        return true;
    }
    bool try_lock_for(int milliseconds) {
        if (try_lock()) {
            return true;
        }
        if (milliseconds <= 0) {
            return false;
        }
        const int start = (int)__builtin_kr32_syscall(40, 0, 0, 0);
        const int seconds = (milliseconds + 999) / 1000;
        while ((int)__builtin_kr32_syscall(40, 0, 0, 0) - start < seconds) {
            thread_yield();
            if (try_lock()) {
                return true;
            }
        }
        return false;
    }
    void unlock() {
        if (owner != thread_self()) {
            return;
        }
        count = count - 1;
        if (count == 0) {
            owner = 0;
            __atomic_store_n(&state, 0, 0);
            futex_wake(&state, 1);
        }
    }
};

struct condition_variable {
    int sequence;
    condition_variable() { sequence = 0; }
    void wait(kr32::mutex& guard) {
        const int observed = sequence;
        guard.unlock();
        futex_wait(&sequence, observed);
        guard.lock();
    }
    void wait_for(kr32::mutex& guard, int milliseconds) {
        const int observed = sequence;
        guard.unlock();
        if (milliseconds > 0) {
            const int start = (int)__builtin_kr32_syscall(40, 0, 0, 0);
            const int seconds = (milliseconds + 999) / 1000;
            while (sequence == observed &&
                   (int)__builtin_kr32_syscall(40, 0, 0, 0) - start < seconds) {
                thread_yield();
            }
        }
        guard.lock();
    }
    void wait_until(kr32::mutex& guard, int seconds) {
        const int observed = sequence;
        guard.unlock();
        if (seconds > 0) {
            while (sequence == observed &&
                   (int)__builtin_kr32_syscall(40, 0, 0, 0) < seconds) {
                thread_yield();
            }
        }
        guard.lock();
    }
    void notify_one() {
        __atomic_fetch_add(&sequence, 1, 0);
        futex_wake(&sequence, 1);
    }
    void notify_all() {
        __atomic_fetch_add(&sequence, 1, 0);
        futex_wake(&sequence, 2147483647);
    }
};

struct thread {
    typedef unsigned int id;
    int handle;
    thread() { handle = 0; }
    thread(int entry, int arg) { handle = thread_create(entry, arg, 0); }
    thread(void* entry, int arg) {
        handle = thread_create((int)entry, arg, 0);
    }
    bool joinable() { return handle != 0; }
    static int hardware_concurrency() { return 1; }
    unsigned int get_id() { return (unsigned int)handle; }
    void join() {
        if (handle != 0) {
            thread_join(handle);
            handle = 0;
        }
    }
    void detach() { handle = 0; }
    void yield() { thread_yield(); }
};

namespace this_thread {
inline void yield() { thread_yield(); }
inline int get_id() { return thread_self(); }
} // namespace this_thread

} // namespace kr32
