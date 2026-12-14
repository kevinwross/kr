/* Compile-only coverage for __builtin_kr32_syscall (not executed by a CTest
   row yet): the vector is a constant and the three arguments are i32. */
int host_time(void) {
    return __builtin_kr32_syscall(40, 0, 0, 0);
}

int main(void) {
    return 0;
}
