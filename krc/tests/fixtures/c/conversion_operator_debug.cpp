/*
 * Conversion-operator display names in the debug bridge (G-257).
 *
 * A conversion operator's source name contains a space (`Meter::operator int`,
 * `Scaled::operator unsigned int`). The debug records are whitespace-separated
 * fields, so the backends quote such a display name as one field and the linker
 * decodes it before writing KDBG; the function must still be found in the
 * debugger's function list, and the scope and parameter records must keep their
 * other fields. Before the fix the KR232 assembler rejected `.debug_function`,
 * while KR32/KR216 silently lost the function record.
 *
 * This covers inline (weak) and out-of-line (external) conversion operators and
 * an internal-linkage conversion operator inside an anonymous namespace, whose
 * scope name is the display name itself. Returns 0 when the conversions run
 * correctly and every check passes.
 */

struct Meter {
    int value;

    Meter(int input) : value(input) {}

    operator int() const { return value; }
    operator bool() const { return value != 0; }
};

struct Scaled {
    int value;

    Scaled(int input) : value(input) {}

    operator unsigned int() const { return (unsigned int)(value * 3); }
};

struct External {
    int value;

    External(int input) : value(input) {}

    operator int() const;
};

External::operator int() const {
    int converted = value + 1;
    return converted;
}

namespace {
struct Hidden {
    int value;

    Hidden(int input) : value(input) {}

    operator int() const {
        int doubled = value * 2;
        return doubled;
    }
};
}  // namespace

int main() {
    Meter yes(7);
    Meter no(0);
    Scaled scaled(5);
    External external(41);
    Hidden hidden(4);

    int meter_value = (int)yes;
    bool meter_true = (bool)yes;
    bool meter_false = (bool)no;
    unsigned int scaled_value = (unsigned int)scaled;
    int external_value = (int)external;
    int hidden_value = (int)hidden;

    if (meter_value != 7) return 1;
    if (!meter_true) return 2;
    if (meter_false) return 3;
    if (scaled_value != 15u) return 4;
    if (external_value != 42) return 5;
    if (hidden_value != 8) return 6;

    /* Implicit uses of the same operators. */
    int implicit_meter = yes;
    if (implicit_meter != 7) return 7;
    if (!yes) return 8;
    if (no) return 9;
    return 0;
}
