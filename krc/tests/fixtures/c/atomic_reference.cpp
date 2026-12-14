/* Atomic detection through call and reference results: a function or method
   returning _Atomic T* or _Atomic T& names an atomic object even though the
   call expression carries no type of its own. */
_Atomic int global_value = 0;

_Atomic int *global_pointer(void) { return &global_value; }
_Atomic int &global_reference(void) { return global_value; }

struct Holder {
    _Atomic int value;

    _Atomic int &ref(void) { return value; }
    _Atomic int *ptr(void) { return &value; }
};

int main(void) {
    global_reference() = 5;
    if (global_reference() != 5) return 1;
    global_reference()++;
    if (global_reference() != 6) return 2;

    *global_pointer() = 7;
    if (global_reference() != 7) return 3;
    if (global_pointer()[0] != 7) return 4;

    static_cast<_Atomic int &>(global_value) = 12;
    if (global_value != 12) return 11;
    static_cast<_Atomic int &>(global_value)++;
    if (global_value != 13) return 12;

    Holder holder;
    holder.value = 0;
    holder.ref() = 8;
    if (holder.ref() != 8) return 5;
    holder.ref()++;
    if (holder.ref() != 9) return 6;
    *holder.ptr() = 10;
    if (holder.value != 10) return 7;
    if (holder.ptr()[0] != 10) return 8;
    return 42;
}
