// Declarations shared by the two translation units. The objects are defined in
// globals.cpp, which has no main and must still run its dynamic initializers.
struct CtorGlobal {
    int value;
    CtorGlobal(int v) : value(v) {}
    CtorGlobal() : value(5) {}
};

struct ConstexprGlobal {
    int value;
    constexpr ConstexprGlobal(int v) : value(v) {}
};

extern CtorGlobal ctor_global;
extern CtorGlobal ctor_default;
extern const ConstexprGlobal constexpr_global;
extern int dynamic_scalar;
