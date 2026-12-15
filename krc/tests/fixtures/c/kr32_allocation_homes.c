/* KR32 allocation homes: the shapes the caller-saved and callee-saved homes
 * must keep correct. A parameter is reassigned and the original parameter value
 * is read again; a value crosses a branch and a loop with no call; a value
 * crosses a call; and a parameter is updated in a loop. Exit status 42 means
 * every result matched. */
int bump(int x) {
    return x + 1;
}

int parameter_home(int a) {
    int b = a;
    a = 9;
    b = b + a;
    return b;
}

int branch_parameter(int a) {
    int b = a;
    if (a) {
        a = 1;
    }
    return b + a;
}

int loop_parameter(int a) {
    int total = 0;
    while (a > 0) {
        total += a;
        a = a - 1;
    }
    return total;
}

int cross_branch(int a, int b, int c, int d) {
    return (a + b) + (c ? d : -d);
}

int cross_loop(int n) {
    int total = 0;
    int index = 0;
    while (index < n) {
        total += index * 3;
        index = index + 1;
    }
    return total;
}

int across_call(int a, int b) {
    int x = a + b;
    int y = bump(a);
    return x + y;
}

int call_loop(int n) {
    int total = 0;
    for (int index = 0; index < n; ++index) {
        total += bump(index);
    }
    return total;
}

int main(void) {
    if (parameter_home(5) != 14) {
        return 1;
    }
    if (branch_parameter(5) != 6) {
        return 2;
    }
    if (branch_parameter(0) != 0) {
        return 3;
    }
    if (loop_parameter(5) != 15) {
        return 4;
    }
    if (cross_branch(3, 4, 1, 10) != 17) {
        return 5;
    }
    if (cross_branch(3, 4, 0, 10) != -3) {
        return 6;
    }
    if (cross_loop(10) != 135) {
        return 7;
    }
    if (across_call(5, 7) != 18) {
        return 8;
    }
    if (call_loop(5) != 15) {
        return 9;
    }
    return 42;
}
