; The kr216 crt0 calls __krc_run_atexit when main returns. These debugger
; fixtures link crt0 without libc, so they provide the runtime hook as a
; no-op. The real runtime (krc/targets/kr216/runtime/libc.c) defines the same
; symbol and runs the registered atexit handlers.
.text
.global __krc_run_atexit
__krc_run_atexit:
    ret
