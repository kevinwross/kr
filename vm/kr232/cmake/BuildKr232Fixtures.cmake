# Builds every kr232 test fixture from its source into OUT.
#
# The fixtures are images of programs whose sources sit beside them in
# tests/fixtures, plus the kernel from targets/kr232/kernel. Building them here
# means a clean tree has every image the tests read, instead of carrying the
# binaries in the repository.
#
# Every compiler input is named relative to ROOT and krc runs there, because the
# source path is embedded in the object: an absolute path made the image depend
# on the machine that built it.
#
# The two CLI probes are flat images, not containers, and each names its load
# base because the flat loader sets PC to that base: halt.bin is loaded at the
# user base, kernel-draw.bin at 0x104, which is where its code sat when it was a
# hand-encoded file.
#
# Required: ROOT, KRC, RUNTIME, OUT

foreach(required ROOT KRC RUNTIME OUT)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

file(MAKE_DIRECTORY "${OUT}")
file(RELATIVE_PATH runtime "${ROOT}" "${RUNTIME}")
set(fixtures "tests/fixtures")

function(compile out source)
    execute_process(COMMAND "${KRC}" -c --target kr232 ${ARGN} "${source}" -o "${out}"
                    WORKING_DIRECTORY "${ROOT}"
                    RESULT_VARIABLE state ERROR_VARIABLE error)
    if(NOT state EQUAL 0)
        message(FATAL_ERROR "compiling ${source} failed:\n${error}")
    endif()
endfunction()

# One tool: `krc image` links the objects into the target's container, exactly as
# the kernel target and every other image in the tree do. krld's link syntax is
# the argument set krc image accepts (--base, --flat, --entry), so the calls below
# did not change when the builder became a single mechanism.
function(link image)
    execute_process(COMMAND "${KRC}" image --target=kr232
                            --source-root="${ROOT}" ${ARGN}
                            -o "${OUT}/${image}"
                    WORKING_DIRECTORY "${ROOT}"
                    RESULT_VARIABLE state ERROR_VARIABLE error)
    if(NOT state EQUAL 0)
        message(FATAL_ERROR "linking ${image} failed:\n${error}")
    endif()
    message(STATUS "built ${image}")
endfunction()

# One source, one image, no extra arguments: kernel-mode containers.
set(simple
    "user-exit42.s|user-exit42.kr232|--base=0x08000000"
    "user-echo.s|user-echo.kr232|--base=0x08000000"
    "user-readcount.s|user-readcount.kr232|--base=0x08000000"
    "user-text.s|user-text.kr232|--base=0x08000000"
    "user-syscall-regs.s|user-syscall-regs.kr232|--base=0x08000000"
    "blank-flip.s|blank-flip.kr232|none"
    "kernel-gate.s|kernel-gate.bin|none")

foreach(entry IN LISTS simple)
    string(REPLACE "|" ";" fields "${entry}")
    list(GET fields 0 source)
    list(GET fields 1 image)
    list(GET fields 2 base)
    get_filename_component(stem "${source}" NAME_WE)
    compile("${OUT}/${stem}.o" "${fixtures}/${source}")
    if(base STREQUAL "none")
        link("${image}" --entry=_start "${OUT}/${stem}.o")
    else()
        link("${image}" "${base}" --entry=_start "${OUT}/${stem}.o")
    endif()
endforeach()

# The two flat CLI probes. Their load base is part of the image's contract.
get_filename_component(halt_stem "halt.s" NAME_WE)
compile("${OUT}/${halt_stem}.o" "${fixtures}/halt.s")
link("halt.bin" --flat --base=0x08000000 --entry=_start "${OUT}/${halt_stem}.o")

get_filename_component(draw_stem "kernel-draw.s" NAME_WE)
compile("${OUT}/${draw_stem}.o" "${fixtures}/kernel-draw.s")
link("kernel-draw.bin" --flat --base=0x104 --entry=_start "${OUT}/${draw_stem}.o")

get_filename_component(trap_stem "trap-null.s" NAME_WE)
compile("${OUT}/${trap_stem}.o" "${fixtures}/trap-null.s")
link("trap-null.bin" --flat --base=0x104 --entry=_start "${OUT}/${trap_stem}.o")

get_filename_component(frameless_stem "trap-frameless.s" NAME_WE)
compile("${OUT}/${frameless_stem}.o" "${fixtures}/trap-frameless.s")
# 0x200, not 0x104: this image is longer than trap-null.bin and would otherwise
# write into the trap-vector table at 0x100-0x13F, installing a garbage handler.
link("trap-frameless.bin" --flat --base=0x200 --entry=_start
     "${OUT}/${frameless_stem}.o")

# A user-mode program that checks every kernel call's STATUS: it needs the
# startup and the variadic stub.
compile("${OUT}/crt0_user.o" "${runtime}/crt0_user.s")
compile("${OUT}/syscall6.o" "${runtime}/syscall6.s")
compile("${OUT}/user-calls.o" "${fixtures}/user-calls.c")
link("user-calls.kr232" --base=0x08000000 --entry=_start
     "${OUT}/user-calls.o" "${OUT}/crt0_user.o" "${OUT}/syscall6.o")

# The blitter device calls (25/26) from user mode: the kernel validates both
# ranges before it programs page 11. This is a graphics move, not the C library's
# memory path.
compile("${OUT}/user-blit.o" "${fixtures}/user-blit.c")
link("user-blit.kr232" --base=0x08000000 --entry=_start
     "${OUT}/user-blit.o" "${OUT}/crt0_user.o" "${OUT}/syscall6.o")

# The family memory hypercall (SYS 6) from user mode: libc_user.c's
# memcpy/memmove/memset over the trampoline in syscall.s, plus the raw request's
# refused cases. The kernel validates the block and both ranges against user RAM
# before it forwards the call to the host.
compile("${OUT}/syscall.o" "${runtime}/syscall.s")
compile("${OUT}/libc_user.o" "${runtime}/libc_user.c")
compile("${OUT}/user-memory.o" "${fixtures}/user-memory.c")
link("user-memory.kr232" --base=0x08000000 --entry=_start
     "${OUT}/user-memory.o" "${OUT}/crt0_user.o" "${OUT}/syscall.o"
     "${OUT}/libc_user.o")

# SYS 64, the family millisecond sleep (ADR 0081), from user mode: libc_user.c's
# sleep traps through syscall.s to the kernel, which forwards the call unchanged
# to the host. The program returns its failed-check count.
compile("${OUT}/user-sleep.o" "${fixtures}/user-sleep.c")
link("user-sleep.kr232" --base=0x08000000 --entry=_start
     "${OUT}/user-sleep.o" "${OUT}/crt0_user.o" "${OUT}/syscall.o"
     "${OUT}/libc_user.o")

# R1: every kernel call that dereferences a user argument block must refuse a
# block outside user RAM or one whose end wraps. The fixture checks those
# refusals and that valid blocks keep working. Raw syscall stubs only: it needs
# neither the C library nor the display.
compile("${OUT}/user-pointer-guard.o" "${fixtures}/user-pointer-guard.c")
link("user-pointer-guard.kr232" --base=0x08000000 --entry=_start
     "${OUT}/user-pointer-guard.o" "${OUT}/crt0_user.o" "${OUT}/syscall6.o")

# The user-mode allocator: libc_user.c's shared family heap over the user
# image's __heap_start..__heap_end (image tail up to the 64 KiB user stack
# reservation below 0x10000000). Prints "user heap ok" and returns 0.
compile("${OUT}/user-heap.o" "${fixtures}/user-heap.c")
link("user-heap.kr232" --base=0x08000000 --entry=_start
     "${OUT}/user-heap.o" "${OUT}/crt0_user.o" "${OUT}/syscall.o"
     "${OUT}/libc_user.o")

# A kernel-mode image has no kernel to SYSCALL. The blitter row programs page 11
# directly (a graphics device test); the memory row reaches SYS 6 through the
# kernel-mode runtime's trampoline, with the machine validating the request.
compile("${OUT}/kernel_crt0.o" "${runtime}/crt0.s")
compile("${OUT}/kernel_libc.o" "${runtime}/libc.c")
compile("${OUT}/kernel_blit.o" "${fixtures}/kernel-blit.c")
link("kernel-blit.kr232" --entry=_start
     "${OUT}/kernel_blit.o" "${OUT}/kernel_crt0.o")
compile("${OUT}/kernel_memory.o" "${fixtures}/kernel-memory.c")
link("kernel-memory.kr232" --entry=_start
     "${OUT}/kernel_memory.o" "${OUT}/kernel_crt0.o" "${OUT}/kernel_libc.o")

# The kernel is a fixture like the rest.
compile("${OUT}/kernel.o" "targets/kr232/kernel/kernel.s")
link("kernel.kr232" --entry=_start "${OUT}/kernel.o")

# A guest that uses the full C library's standard I/O: printf writes the display
# through SYS write and getchar reads SYS standard input, which the host serves from
# the display's line editor and key queue. The library object is far larger than a
# narrow call can reach, so every call is emitted in the wide form.
compile("${OUT}/display_stdio_crt0.o" "${runtime}/crt0.s" --far-calls)
compile("${OUT}/display_stdio_libc.o" "${runtime}/libc_full.c" --far-calls)
compile("${OUT}/display_stdio_fileio.o" "${runtime}/fileio_full.s" --far-calls)
compile("${OUT}/display_stdio.o" "${fixtures}/display-stdio.c" --far-calls)
link("display-stdio.kr232" --entry=_start
     "${OUT}/display_stdio_crt0.o" "${OUT}/display_stdio.o"
     "${OUT}/display_stdio_libc.o" "${OUT}/display_stdio_fileio.o")

# RT-02 runtime regression: 32-bit strtol/strtoul ERANGE and the sscanf
# conversions (%i bases, 0x, widths, %o, %f, %[...]). Full runtime, far calls.
compile("${OUT}/rt_convert_crt0.o" "${runtime}/crt0.s" --far-calls)
compile("${OUT}/rt_convert_libc.o" "${runtime}/libc_full.c" --far-calls)
compile("${OUT}/rt_convert_fileio.o" "${runtime}/fileio_full.s" --far-calls)
compile("${OUT}/rt_convert.o" "${fixtures}/runtime-convert-scan.c" --far-calls)
link("runtime-convert-scan.kr232" --entry=_start
     "${OUT}/rt_convert_crt0.o" "${OUT}/rt_convert.o"
     "${OUT}/rt_convert_libc.o" "${OUT}/rt_convert_fileio.o")

# RT-02: ungetc/fread/fseek, tmpfile cleanup and floor/ceil/sqrt on the full
# runtime. Reuses the display-stdio full-runtime objects compiled above.
compile("${OUT}/rt_stdio_math.o" "${fixtures}/runtime-stdio-math.c" --far-calls)
link("runtime-stdio-math.kr232" --entry=_start
     "${OUT}/display_stdio_crt0.o" "${OUT}/rt_stdio_math.o"
     "${OUT}/display_stdio_libc.o" "${OUT}/display_stdio_fileio.o")

# RT-02: printf fixed-point/length/vfprintf-vdprintf regression on the full
# runtime.
compile("${OUT}/rt_printf.o" "${fixtures}/runtime-printf.c" --far-calls)
link("runtime-printf.kr232" --entry=_start
     "${OUT}/display_stdio_crt0.o" "${OUT}/rt_printf.o"
     "${OUT}/display_stdio_libc.o" "${OUT}/display_stdio_fileio.o")

# RT-03 Low sweep on the full runtime: sysroot macros/va_copy/HUGE_VAL,
# assert expression text, strtod/atoi/getdelim/vfscanf/mktime/perror, and the
# heap double-free guard.
foreach(_low IN ITEMS sysroot-lows assert-text low-sweep heap-double-free)
    compile("${OUT}/rt_low_${_low}.o" "${fixtures}/runtime-${_low}.c" --far-calls)
    link("runtime-${_low}.kr232" --entry=_start
         "${OUT}/display_stdio_crt0.o" "${OUT}/rt_low_${_low}.o"
         "${OUT}/display_stdio_libc.o" "${OUT}/display_stdio_fileio.o")
endforeach()

# RT-03: the direct keyboard-page input_pending() must agree with SYS 24's
# queued-event count. Kernel-mode image: crt0 + the program + input.c only.
compile("${OUT}/rt_input_pending.o" "${fixtures}/runtime-input-pending.c")
compile("${OUT}/rt_input.o" "${ROOT}/../../krc/targets/kr232/runtime/input.c")
link("runtime-input-pending.kr232" --entry=_start
     "${OUT}/display_stdio_crt0.o" "${OUT}/rt_input_pending.o"
     "${OUT}/rt_input.o")

# RT-02: the exit family -- quick_exit, _Exit and abort must not run atexit
# handlers. One source, three EXIT_CASE builds.
foreach(_exit_case IN ITEMS 1 2 3)
    compile("${OUT}/rt_exit_${_exit_case}.o" "${fixtures}/runtime-exit-family.c"
            --far-calls -DEXIT_CASE=${_exit_case})
    link("runtime-exit-${_exit_case}.kr232" --entry=_start
         "${OUT}/display_stdio_crt0.o" "${OUT}/rt_exit_${_exit_case}.o"
         "${OUT}/display_stdio_libc.o" "${OUT}/display_stdio_fileio.o")
endforeach()
