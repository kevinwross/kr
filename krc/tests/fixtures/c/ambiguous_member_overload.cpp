// Two same-arity overloads that are equally good for the argument are
// ambiguous ([over.match.best]): the call must be diagnosed instead of silently
// selecting the first declaration. `0` is an int, and int widens to either long
// or unsigned with the same conversion rank.
//
// This fixture is registered as a diagnostic test: the compiler must reject it
// with `call to member function 'Pick::choose' is ambiguous`.

struct Pick {
    int choose(long value) { return 1; }
    int choose(unsigned value) { return 2; }
};

int main() {
    Pick pick;
    return pick.choose(0);
}
