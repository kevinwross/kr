// A `goto` that jumps into a scope it does not execute is ill-formed in C++:
// the transfer skips the declaration of `guard`, so the object is in scope at
// the label but was never constructed. The front end rejects it and names the
// label and the skipped object. Returns nothing: it must not compile.

struct Guard {
    ~Guard() {}
};

int main() {
    goto inside;
    {
        Guard guard;
    inside:
        return 1;
    }
}
