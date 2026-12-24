#include "globals.h"

CtorGlobal ctor_global(42);
CtorGlobal ctor_default;
constexpr ConstexprGlobal constexpr_global(9);

int compute_value() { return 17; }
int dynamic_scalar = compute_value();
