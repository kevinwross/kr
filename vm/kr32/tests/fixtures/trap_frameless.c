// The framed caller for trap_frameless.s. helper is hand-written assembly with
// no R7 prologue, so at the fault the frame chain yields one frame and the
// report must fall back to scanning the stack above SP for the return address
// that points back into this function.
int helper(void);

int main(void) {
    return helper();
}
