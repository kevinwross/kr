#include "order.h"

Probe m1(4);
Probe m2(5);

int main() { return ctor_count == 5 ? 0 : 1; }
