// The throwing side of the cross-translation-unit row. CrossError must carry
// the same typeinfo as the definition in kr232_cross_tu_main.cpp for the catch
// there to match.
struct CrossError {
    int code;
};

void throw_across_units(int code) {
    CrossError error;
    error.code = code;
    throw error;
}
