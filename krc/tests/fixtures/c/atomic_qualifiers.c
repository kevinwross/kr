/* C11 _Atomic objects: direct loads/stores, compound assignments (fetch and
   compare-exchange paths), prefix/postfix ++ and --, 8/16/32-bit widths, an
   atomic struct member, and access through a pointer to an atomic object.
   Returns 42 when every value is exact. */
_Atomic int global_counter = 0;
_Atomic char global_byte = 0;
_Atomic short global_short = 0;
int * _Atomic global_pointer = 0;
_Atomic int *global_atomic_pointer = 0;

struct Cell {
    _Atomic int value;
};

struct PointerCell {
    _Atomic int *pointer;
};

int main(void) {
    _Atomic int local = 0;
    local = 5;
    local += 3;
    int before = local++;
    int after = ++local;
    if (before != 8 || after != 10 || local != 10) return 1;
    local -= 2;
    if (local != 8) return 2;
    local *= 2;
    if (local != 16) return 3;
    local >>= 1;
    if (local != 8) return 4;

    global_counter = 1;
    global_counter += 2;
    global_counter++;
    if (global_counter != 4) return 5;
    global_byte = 10;
    global_byte += 5;
    global_byte++;
    if (global_byte != 16) return 6;
    global_short = 100;
    global_short += 50;
    global_short++;
    if (global_short != 151) return 7;

    struct Cell cell;
    cell.value = 0;
    cell.value += 2;
    cell.value++;
    if (cell.value != 3) return 8;
    _Atomic int *pointer = &cell.value;
    *pointer = 10;
    *pointer += 5;
    (*pointer)++;
    if (cell.value != 16) return 9;
    if (pointer[0] != 16) return 10;

    struct PointerCell holder;
    int value = 4;
    holder.pointer = &value;
    *holder.pointer = 10;
    *holder.pointer += 5;
    if (value != 15) return 11;
    if (holder.pointer[0] != 15) return 12;

    int target = 7;
    global_pointer = &target;
    if (global_pointer != &target) return 13;
    global_atomic_pointer = &target;
    *global_atomic_pointer = 9;
    if (target != 9) return 14;
    return 42;
}
