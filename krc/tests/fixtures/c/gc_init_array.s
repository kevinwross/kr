; Constructor and destructor array entries for gc_init_array.c. Neither
; function is called from code; the arrays are the only references to them.
        .init_array
        .extern gc_ctor
        .word gc_ctor
        .fini_array
        .extern gc_fini
        .word gc_fini
        .text
