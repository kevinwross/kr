/* Raw KR32 LL/SC/FENCE: a failed store-conditional after a store to the
   reserved word, then a ten-iteration load-linked/store-conditional increment
   loop. Returns 42 when both hold. */
static int shared = 0;

int main(void) {
    int guarded = 5;
    int seen = __builtin_ll(&guarded);
    /* An ordinary store to the reserved word clears the reservation, so this
       conditional store must fail and leave the value alone. */
    guarded = 6;
    if (__builtin_sc(&guarded, seen + 10)) return 20;
    if (guarded != 6) return 21;

    int index = 0;
    while (index < 10) {
        int done = 0;
        while (!done) {
            int old = __builtin_ll(&shared);
            int next = old + 1;
            if (__builtin_sc(&shared, next)) {
                done = 1;
                __builtin_fence();
            }
        }
        index = index + 1;
    }
    return shared == 10 ? 42 : 22;
}
