// Definitions of the overloaded free functions live only in this translation
// unit; the caller sees the prototypes in overloads.h.
#include "overloads.h"

constexpr int choose(int x) { return x + 10; }
constexpr double choose(double x) { return x + 0.5; }

static_assert(choose(2) == 12, "int constexpr overload");
static_assert(choose(2.0) == 2.5, "double constexpr overload");

int plain(int x) { return x + 100; }
double plain(double x) { return x + 0.25; }
