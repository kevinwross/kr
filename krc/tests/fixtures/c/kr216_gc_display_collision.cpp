/*
 * Two non-clone member definitions share the display name `Calc::step`: the
 * overloads have different mangled symbols and different definition locations.
 * Only step(int) is called, so GC keeps that text section and drops step(long).
 *
 * The producer must give V/W/K a resolution identity that distinguishes them
 * (the external symbol, per ADR 0030); using the display name for both leaves
 * the collected overload's `dropped_local` addressable under `Calc::step`. The
 * no-GC control keeps both overloads.
 */
class Calc {
public:
    int step(int value) {
        int called_local = value + 1;
        return called_local;
    }

    int step(long value) {
        int dropped_local = 2;
        return dropped_local + (value < 0 ? 1 : 0);
    }
};

int main(void) {
    Calc calc;
    return calc.step(40) == 41 ? 42 : 1;
}
