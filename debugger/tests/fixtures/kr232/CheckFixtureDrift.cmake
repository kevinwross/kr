cmake_policy(SET CMP0152 NEW)  # collapse `..` in file(REAL_PATH) correctly

# Rebuilds the krdbg kr232 fixtures from source and compares the bytes.
#
# The adapter tests read these images by name, so a stale one keeps passing
# against a program nobody has. `regenerate.ps1` is the regeneration path; this
# is the check, and it runs anywhere CMake and the tools do.
#
# Every compile runs from the repository root and names the source relative to
# it. The source path is embedded in the image's debug data, so an absolute or
# component-relative path makes the fixture depend on the machine or the layout
# that recorded it. The recorded path is relative to the repository root, which
# is the debugger's default source root.
#
# Required: KRC, KRLD, FIXTURE_DIR, WORK
# Optional: SYSROOT (defaults to <repository>/krc/sysroot)
#
# The runtime and kernel sources live in this repository; the repository root
# and the fixture directory's path inside it are derived from FIXTURE_DIR.

if(NOT DEFINED KRC OR NOT DEFINED KRLD OR NOT DEFINED FIXTURE_DIR OR NOT DEFINED WORK)
    message(FATAL_ERROR "KRC, KRLD, FIXTURE_DIR and WORK are required")
endif()

file(MAKE_DIRECTORY "${WORK}")
# The fixtures are at <repository>/debugger/tests/fixtures/kr232.
get_filename_component(REPO "${FIXTURE_DIR}/../../../.." ABSOLUTE)
file(RELATIVE_PATH FIXTURE_PREFIX "${REPO}" "${FIXTURE_DIR}")
if(NOT DEFINED SYSROOT)
    set(SYSROOT "${REPO}/krc/sysroot")
endif()

# compile(<output> <source relative to the repository root> [extra arguments...])
function(compile out source)
    execute_process(COMMAND "${KRC}" -c --target kr232 --sysroot "${SYSROOT}"
                            ${ARGN} "${source}" -o "${out}"
                    WORKING_DIRECTORY "${REPO}"
                    RESULT_VARIABLE state ERROR_VARIABLE error)
    if(NOT state EQUAL 0)
        message(FATAL_ERROR "compiling ${source} failed:\n${error}")
    endif()
endfunction()

# link(<image in WORK> <objects...> [extra arguments...])
function(link image)
    set(objects "")
    foreach(name IN LISTS ARGN)
        if(name MATCHES "^-")
            list(APPEND objects "${name}")
        else()
            list(APPEND objects "${WORK}/${name}")
        endif()
    endforeach()
    execute_process(COMMAND "${KRLD}" --entry=_start ${objects}
                            -o "${WORK}/${image}"
                    WORKING_DIRECTORY "${REPO}"
                    RESULT_VARIABLE state ERROR_VARIABLE error)
    if(NOT state EQUAL 0)
        message(FATAL_ERROR "linking ${image} failed:\n${error}")
    endif()
endfunction()

compile("${WORK}/crt0.o" "krc/targets/kr232/runtime/crt0.s")
compile("${WORK}/min.o" "krc/tests/fixtures/c/kr232_min.c")
compile("${WORK}/nested.o" "krc/tests/fixtures/c/kr232_nested_frames.c")
compile("${WORK}/session.o" "krc/tests/fixtures/c/kr232_session.c")
compile("${WORK}/cons.o" "krc/targets/kr232/runtime/cons.c")
compile("${WORK}/gfx.o" "krc/targets/kr232/runtime/gfx.c")
compile("${WORK}/kernel.o" "vm/kr232/targets/kr232/kernel/kernel.s")
compile("${WORK}/userprint.o" "${FIXTURE_PREFIX}/userprint.s")
# display.kr232 uses fixture-only SYS trampolines: standard output/input go
# through the display, and a console-page marker proves the debug-serial split.
compile("${WORK}/crt0_far.o" "krc/targets/kr232/runtime/crt0.s" --far-calls)
compile("${WORK}/display.o" "${FIXTURE_PREFIX}/src/display.c" --far-calls)

# Symbol fixtures (tests/test_kr232_symbols.cpp). Same recipe as
# regenerate.ps1: compiled from the repository root so the recorded path is
# debugger/tests/fixtures/kr232/src/..., -O0 for the stepping fixtures and -O1
# for the promotion fixture.
compile("${WORK}/symbols_cpp.o" "${FIXTURE_PREFIX}/src/symbols_cpp.cpp" -O0)
compile("${WORK}/symbols_pair_math.o" "${FIXTURE_PREFIX}/src/symbols_pair_math.cpp"
        -O0 -I "${FIXTURE_PREFIX}/src")
compile("${WORK}/symbols_pair_main.o" "${FIXTURE_PREFIX}/src/symbols_pair_main.cpp"
        -O0 -I "${FIXTURE_PREFIX}/src")
compile("${WORK}/include_heavy.o" "${FIXTURE_PREFIX}/src/include_heavy.cpp"
        -O0 -I "${FIXTURE_PREFIX}/src/include")
compile("${WORK}/promoted.o" "${FIXTURE_PREFIX}/src/promoted.cpp" -O1)
compile("${WORK}/symbols_asm.o" "${FIXTURE_PREFIX}/src/symbols_asm.s")
# aggregate.kr232: an array of structs and a scalar global, linked against crt0
# only; the fixture has no libc calls.
compile("${WORK}/aggregate.o" "${FIXTURE_PREFIX}/aggregate.c")

link("loaded.kr232" crt0.o min.o)
link("nested_frames.kr232" crt0.o nested.o)
link("session.kr232" crt0.o session.o cons.o gfx.o)
link("aggregate.kr232" crt0.o aggregate.o)
link("symbols_cpp.kr232" crt0.o symbols_cpp.o)
link("symbols_pair.kr232" crt0.o symbols_pair_math.o symbols_pair_main.o)
link("symbols_include.kr232" crt0.o include_heavy.o)
link("promoted_o1.kr232" crt0.o promoted.o)
# The kernel is a flat kernel-mode image; the user program sits at user RAM.
link("kernel.kr232" kernel.o)
link("userprint.kr232" userprint.o --base=0x08000000)
# symbols_asm.kr232 defines its own _start and therefore links without crt0.
link("symbols_asm.kr232" symbols_asm.o)
# display.kr232: standard output/input on the shared display, with a console-page
# marker for the debug-serial split. Fixture-only SYS trampolines keep it small.
compile("${WORK}/display_io.o" "${FIXTURE_PREFIX}/display_io.s" --far-calls)
link("display.kr232" crt0_far.o display_io.o display.o)

set(images
    "aggregate.kr232" "display.kr232" "kernel.kr232" "loaded.kr232"
    "nested_frames.kr232" "promoted_o1.kr232" "session.kr232"
    "symbols_asm.kr232" "symbols_cpp.kr232" "symbols_include.kr232"
    "symbols_pair.kr232" "userprint.kr232")

set(failures "")
foreach(image IN LISTS images)
    file(SHA256 "${FIXTURE_DIR}/${image}" checked_in)
    file(SHA256 "${WORK}/${image}" rebuilt)
    if(NOT checked_in STREQUAL rebuilt)
        string(APPEND failures
            "  ${image} does not match its source\n"
            "    recorded ${checked_in}\n"
            "    rebuilt  ${rebuilt}\n")
    endif()
endforeach()
if(NOT failures STREQUAL "")
    message(FATAL_ERROR
        "kr232 fixtures do not match their sources; run debugger/tests/fixtures/kr232/regenerate.ps1 and commit the images:\n${failures}")
endif()

# Every recorded source path must resolve from the checkout root: that is the
# debugger's default source root, and the byte comparison above cannot prove it
# because both sides could carry the same wrong path.
set(seen_source FALSE)
foreach(image IN LISTS images)
    execute_process(COMMAND "${KRC}" --dump-symbols "${WORK}/${image}"
                    OUTPUT_VARIABLE symbols ERROR_VARIABLE error
                    RESULT_VARIABLE state)
    if(NOT state EQUAL 0)
        message(FATAL_ERROR "krc --dump-symbols ${image} failed:\n${error}")
    endif()
    string(REPLACE "\r\n" "\n" symbols "${symbols}")
    string(REPLACE "\n" ";" lines "${symbols}")
    foreach(line IN LISTS lines)
        if(line MATCHES "^source [0-9]+ (.+)$")
            set(recorded "${CMAKE_MATCH_1}")
            if(NOT EXISTS "${REPO}/${recorded}")
                message(FATAL_ERROR
                    "${image} records source '${recorded}', which does not resolve from ${REPO}")
            endif()
            set(seen_source TRUE)
        endif()
    endforeach()
endforeach()
if(NOT seen_source)
    message(FATAL_ERROR "the rebuilt kr232 fixtures carry no source record")
endif()

message(STATUS "all kr232 fixtures match their sources and resolve from ${REPO}")
