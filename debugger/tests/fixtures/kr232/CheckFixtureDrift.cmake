cmake_policy(SET CMP0152 NEW)  # collapse `..` in file(REAL_PATH) correctly

# Rebuilds the krdbg kr232 fixtures from source and compares the bytes.
#
# The adapter tests read these images by name, so a stale one keeps passing
# against a program nobody has. `regenerate.ps1` is the regeneration path; this
# is the check, and it runs anywhere CMake and the tools do.
#
# Every compile runs from the root that owns its source and names the source
# relative to it. The source path is embedded in the image's debug data, so an
# absolute path makes the fixture depend on the machine that recorded it: the
# check could only pass on that machine, which is how the ARM64 host failed a
# tree the x64 host called clean.
#
# Required: KRC, KRLD, SOURCES (krcompiler root), KR232 (kr232 root),
#           FIXTURE_DIR, WORK
#
# The symbol fixtures' sources live in this repository, not in KRCompiler; the
# repository root is derived from FIXTURE_DIR (<repo>/tests/fixtures/kr232).

if(NOT DEFINED KRC OR NOT DEFINED KRLD OR NOT DEFINED SOURCES OR NOT DEFINED KR232 OR
   NOT DEFINED FIXTURE_DIR OR NOT DEFINED WORK)
    message(FATAL_ERROR "KRC, KRLD, SOURCES, KR232, FIXTURE_DIR and WORK are required")
endif()

file(MAKE_DIRECTORY "${WORK}")
get_filename_component(REPO "${FIXTURE_DIR}/../../.." ABSOLUTE)

# compile(<output> <root> <source relative to root> [extra arguments...])
function(compile out root source)
    execute_process(COMMAND "${KRC}" -c --target kr232 ${ARGN} "${source}" -o "${out}"
                    WORKING_DIRECTORY "${root}"
                    RESULT_VARIABLE state ERROR_VARIABLE error)
    if(NOT state EQUAL 0)
        message(FATAL_ERROR "compiling ${source} failed:\n${error}")
    endif()
endfunction()

compile("${WORK}/crt0.o" "${SOURCES}" "targets/kr232/runtime/crt0.s")
compile("${WORK}/min.o" "${SOURCES}" "tests/fixtures/c/kr232_min.c")
compile("${WORK}/nested.o" "${SOURCES}" "tests/fixtures/c/kr232_nested_frames.c")
compile("${WORK}/session.o" "${SOURCES}" "tests/fixtures/c/kr232_session.c"
        -I "sysroot/kr232/include")
compile("${WORK}/cons.o" "${SOURCES}" "targets/kr232/runtime/cons.c"
        -I "sysroot/kr232/include")
compile("${WORK}/gfx.o" "${SOURCES}" "targets/kr232/runtime/gfx.c"
        -I "sysroot/kr232/include")
compile("${WORK}/kernel.o" "${KR232}" "targets/kr232/kernel/kernel.s")
compile("${WORK}/userprint.o" "${FIXTURE_DIR}" "userprint.s")
# display.kr232 uses fixture-only SYS trampolines: standard output/input go
# through the display, and a console-page marker proves the debug-serial split.
compile("${WORK}/crt0_far.o" "${SOURCES}" "targets/kr232/runtime/crt0.s" --far-calls)
compile("${WORK}/display.o" "${REPO}" "tests/fixtures/kr232/src/display.c"
        --far-calls)

# Symbol fixtures (tests/test_kr232_symbols.cpp). Same recipe as
# regenerate.ps1: compiled from REPO so the recorded path is
# tests/fixtures/kr232/src/..., -O0 for the stepping fixtures and -O1 for the
# promotion fixture.
compile("${WORK}/symbols_cpp.o" "${REPO}"
        "tests/fixtures/kr232/src/symbols_cpp.cpp" -O0)
compile("${WORK}/symbols_pair_math.o" "${REPO}"
        "tests/fixtures/kr232/src/symbols_pair_math.cpp" -O0
        -I "tests/fixtures/kr232/src")
compile("${WORK}/symbols_pair_main.o" "${REPO}"
        "tests/fixtures/kr232/src/symbols_pair_main.cpp" -O0
        -I "tests/fixtures/kr232/src")
compile("${WORK}/include_heavy.o" "${REPO}"
        "tests/fixtures/kr232/src/include_heavy.cpp" -O0
        -I "tests/fixtures/kr232/src/include")
compile("${WORK}/promoted.o" "${REPO}"
        "tests/fixtures/kr232/src/promoted.cpp" -O1)
compile("${WORK}/symbols_asm.o" "${REPO}"
        "tests/fixtures/kr232/src/symbols_asm.s")

set(failures "")

# The fixtures that link with crt0 and no base.
foreach(fixture IN ITEMS "loaded.kr232;min.o" "nested_frames.kr232;nested.o"
                         "session.kr232;session.o;cons.o;gfx.o"
                         "symbols_cpp.kr232;symbols_cpp.o"
                         "symbols_pair.kr232;symbols_pair_math.o;symbols_pair_main.o"
                         "symbols_include.kr232;include_heavy.o"
                         "promoted_o1.kr232;promoted.o")
    string(REPLACE ";" "|" fields "${fixture}")
    string(REPLACE "|" ";" fields "${fields}")
    list(GET fields 0 image)
    set(objects "")
    list(LENGTH fields count)
    math(EXPR last "${count} - 1")
    foreach(index RANGE 1 ${last})
        list(GET fields ${index} name)
        list(APPEND objects "${WORK}/${name}")
    endforeach()
    execute_process(COMMAND "${KRLD}" --entry=_start
                            "${WORK}/crt0.o" ${objects} -o "${WORK}/${image}"
                    RESULT_VARIABLE state ERROR_VARIABLE error)
    if(NOT state EQUAL 0)
        message(FATAL_ERROR "linking ${image} failed:\n${error}")
    endif()
    file(SHA256 "${FIXTURE_DIR}/${image}" checked_in)
    file(SHA256 "${WORK}/${image}" rebuilt)
    if(NOT checked_in STREQUAL rebuilt)
        string(APPEND failures "  ${image} does not match its source\n")
    endif()
endforeach()

# The kernel is a flat kernel-mode image; the user program sits at user RAM.
execute_process(COMMAND "${KRLD}" --entry=_start
                        "${WORK}/kernel.o" -o "${WORK}/kernel.kr232"
                RESULT_VARIABLE kernel_state ERROR_VARIABLE kernel_error)
if(NOT kernel_state EQUAL 0)
    message(FATAL_ERROR "linking kernel.kr232 failed:\n${kernel_error}")
endif()
execute_process(COMMAND "${KRLD}" --base=0x08000000
                        --entry=_start "${WORK}/userprint.o" -o "${WORK}/userprint.kr232"
                RESULT_VARIABLE print_state ERROR_VARIABLE print_error)
if(NOT print_state EQUAL 0)
    message(FATAL_ERROR "linking userprint.kr232 failed:\n${print_error}")
endif()
# symbols_asm.kr232 defines its own _start and therefore links without crt0.
execute_process(COMMAND "${KRLD}" --entry=_start
                        "${WORK}/symbols_asm.o" -o "${WORK}/symbols_asm.kr232"
                RESULT_VARIABLE asm_state ERROR_VARIABLE asm_error)
if(NOT asm_state EQUAL 0)
    message(FATAL_ERROR "linking symbols_asm.kr232 failed:\n${asm_error}")
endif()
foreach(image IN ITEMS "kernel.kr232" "userprint.kr232" "symbols_asm.kr232")
    file(SHA256 "${FIXTURE_DIR}/${image}" checked_in)
    file(SHA256 "${WORK}/${image}" rebuilt)
    if(NOT checked_in STREQUAL rebuilt)
        string(APPEND failures "  ${image} does not match its source\n")
    endif()
endforeach()

# display.kr232: standard output/input on the shared display, with a console-page
# marker for the debug-serial split. Fixture-only SYS trampolines keep it small.
compile("${WORK}/display_io.o" "${FIXTURE_DIR}" "display_io.s" --far-calls)
execute_process(COMMAND "${KRLD}" --entry=_start
                        "${WORK}/crt0_far.o" "${WORK}/display_io.o"
                        "${WORK}/display.o"
                        -o "${WORK}/display.kr232"
                RESULT_VARIABLE display_state ERROR_VARIABLE display_error)
if(NOT display_state EQUAL 0)
    message(FATAL_ERROR "linking display.kr232 failed:\n${display_error}")
endif()
file(SHA256 "${FIXTURE_DIR}/display.kr232" display_checked_in)
file(SHA256 "${WORK}/display.kr232" display_rebuilt)
if(NOT display_checked_in STREQUAL display_rebuilt)
    string(APPEND failures "  display.kr232 does not match its source\n")
endif()
if(NOT failures STREQUAL "")
    message(FATAL_ERROR "fixtures do not match their sources:\n${failures}")
endif()
message(STATUS "all kr232 fixtures match their sources")
