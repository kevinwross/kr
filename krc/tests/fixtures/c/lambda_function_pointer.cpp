// A no-capture lambda converted to a function pointer is an ordinary function
// whose address must be materialised; calling through the pointer reaches the
// emitted body.
//
// The lambda becomes its own IR function. On KR232 the backend handled integer
// and global constants but not a function value, so the pointer was stored as
// the literal zero and the indirect call jumped to address 0.
//
// Expected exit status: 42. A compiler that materialises a zero address traps
// instead; one that returns the wrong value returns 1.
//
// A KR32 image returns 42 as well; this fixture is shared so the two targets
// exercise one program.

int main() {
    auto f = [] { return 1; };
    int (*p)() = f;
    return p() == 1 ? 42 : 1;
}
