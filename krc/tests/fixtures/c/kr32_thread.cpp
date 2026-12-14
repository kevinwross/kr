// <kr32/thread.hpp> as krc compiles it: the flattened kr32::atomic_int,
// mutex/recursive_mutex/condition_variable, every kr32::thread_* entry point,
// the top-level sleep_for/sleep_until, and this_thread's yield and get_id, all
// reachable through the qualified spellings std::... as well.
//
// The raw kr32 VM host answers the time (40), yield (46) and self (50) vectors
// without a kernel; create, join, exit and the futex pair (44, 45, 47, 48, 49)
// need a kernel and fault on the raw VM. main() therefore runs the safe subset
// (atomic_int, uncontended try_lock, reentrant unlock that does not wake a
// futex, yield, get_id, zero-duration sleep) and exercise_kernel_only_paths()
// compiles and links the rest without being called. Returns 42 when main's
// checks hold.

#include <kr32/thread.hpp>

// Compiled and linked, not called under the raw VM: this is the whole header
// surface, including the paths that need a guest kernel.
int exercise_kernel_only_paths() {
    int word = 0;
    std::mutex guard;
    guard.lock();
    guard.try_lock_for(1);
    guard.unlock();

    std::recursive_mutex reentrant;
    reentrant.lock();
    reentrant.try_lock_for(1);
    reentrant.unlock();
    reentrant.unlock();

    std::condition_variable changed;
    changed.wait(guard);
    changed.wait_for(guard, 1);
    changed.wait_until(guard, 1);
    changed.notify_one();
    changed.notify_all();

    kr32::thread worker(0, 0);
    worker.joinable();
    worker.get_id();
    worker.yield();
    worker.join();
    worker.detach();
    kr32::thread from_pointer((void*)0, 0);
    from_pointer.joinable();

    thread_yield();
    thread_self();
    sleep_for(1);
    sleep_until(1);
    futex_wait(&word, 0);
    futex_wake(&word, 1);
    thread_exit(0);
    return 0;
}

int main() {
    // kr32::atomic_int, reachable as std::atomic_int through the flattened
    // namespace. Default construction clears; load/store/fetch_add and the
    // kr32 compare_exchange(int* expected, int desired) update as documented.
    atomic_int defaulted;
    if (defaulted.load() != 0) {
        return 1;
    }
    std::atomic_int counter(5);
    if (counter.load() != 5) {
        return 2;
    }
    counter.store(7);
    if (counter.load() != 7) {
        return 3;
    }
    if (counter.fetch_add(3) != 7) {
        return 4;
    }
    if (counter.load() != 10) {
        return 5;
    }
    int expected = 100;
    if (counter.compare_exchange(&expected, 20)) {
        return 6;
    }
    if (expected != 10) {
        return 7;
    }
    expected = 10;
    if (!counter.compare_exchange(&expected, 20)) {
        return 8;
    }
    if (counter.load() != 20) {
        return 9;
    }

    // An uncontended mutex: the first try_lock takes it, the second fails.
    // unlock() would wake a futex (vector 49) and is left to the kernel-only
    // path above.
    std::mutex guard;
    if (!guard.try_lock()) {
        return 10;
    }
    if (guard.try_lock()) {
        return 11;
    }

    // Recursive ownership: the same thread takes it twice; one unlock drops the
    // count without waking a futex, and the next try_lock re-enters.
    std::recursive_mutex reentrant;
    if (!reentrant.try_lock()) {
        return 12;
    }
    if (!reentrant.try_lock()) {
        return 13;
    }
    reentrant.unlock();
    if (!reentrant.try_lock()) {
        return 14;
    }

    // this_thread through kr32:: and std::, plus the top-level sleep_for and
    // sleep_until that serve std::this_thread::sleep_for and sleep_until.
    const int self = kr32::this_thread::get_id();
    if (self != thread_self()) {
        return 15;
    }
    if (std::this_thread::get_id() != self) {
        return 16;
    }
    kr32::this_thread::yield();
    std::this_thread::yield();
    std::this_thread::sleep_for(0);
    std::this_thread::sleep_until(0);
    kr32::sleep_for(-1);
    kr32::sleep_until(-1);

    // A default thread is not joinable; hardware_concurrency is 1; get_id is 0.
    std::thread handle;
    if (handle.joinable()) {
        return 17;
    }
    // (std::thread::hardware_concurrency() does not resolve through krc's
    // flattened qualified-name lookup; thread:: and the instance form do.)
    if (thread::hardware_concurrency() != 1) {
        return 18;
    }
    if (handle.get_id() != 0) {
        return 19;
    }
    handle.yield();

    // A CAS spinlock and a refcount over atomic_int.
    atomic_int locked;
    int free_expected = 0;
    while (!locked.compare_exchange(&free_expected, 1)) {
        free_expected = 0;
    }
    if (locked.load() != 1) {
        return 20;
    }
    locked.store(0);
    if (locked.load() != 0) {
        return 21;
    }
    atomic_int references;
    if (references.fetch_add(1) != 0) {
        return 22;
    }
    if (references.fetch_add(1) != 1) {
        return 23;
    }
    // kr32::atomic_int exposes fetch_add but not fetch_sub; a negative delta
    // decrements the count.
    if (references.fetch_add(-1) != 2) {
        return 24;
    }
    if (references.fetch_add(-1) != 1) {
        return 25;
    }
    if (references.load() != 0) {
        return 26;
    }

    return 42;
}
