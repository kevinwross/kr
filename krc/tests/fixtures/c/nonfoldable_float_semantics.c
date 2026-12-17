// Main half of nonfoldable_float_semantics.c. The expressions in the data TU
// are constant expressions whose value Sema folds; IRGen must emit them as a
// data image even though no `main` lives in that TU. The same constants in
// local initializers must execute without hanging, including non-finite
// literals such as `1e400` / `1e400f`.
//
// Expected transcript: fexpr 1 1 2 5 1
// The data probe returns nonzero status bits when any value is zero/wrong.

int probe_nonfoldable_floats(void);

int main(void) {
    double local_add = 0.5 + 1.25;
    double local_div = 1.0 / 4.0;
    double local_inf = 1e400;
    double local_ninf = -1e400;
    float local_f = 0.5f + 1.25f;
    float local_finf = 1e400f;
    int status = probe_nonfoldable_floats();
    if (local_add != 1.75) status |= 1024;
    if (local_div != 0.25) status |= 2048;
    if (!(local_inf > 0.0)) status |= 4096;
    if (!(local_ninf < 0.0)) status |= 8192;
    if (local_f != 1.75f) status |= 16384;
    if (!(local_finf > 0.0f)) status |= 32768;
    return status;
}
