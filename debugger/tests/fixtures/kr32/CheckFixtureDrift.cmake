cmake_policy(SET CMP0152 NEW)  # collapse `..` in file(REAL_PATH) correctly

# Rebuilds the krdbg kr32 fixture from source and compares the bytes.
#
# The adapter tests read the image by name, so a stale one keeps passing against
# a program nobody has. `regenerate.ps1` is the regeneration path; this is the
# check, and it runs anywhere CMake and the tools do.
#
# Every compile runs from the repository root and names the source relative to
# it. The source path is embedded in the image's debug data, so an absolute or
# component-relative path makes the fixture depend on the machine or the layout
# that recorded it. The path is relative to the repository root, which is the
# debugger's default source root.
#
# Required: KRC, KRLD, FIXTURE_DIR, WORK
# Optional: SYSROOT (defaults to <repository>/krc/sysroot)
#
# The fixture source lives in this repository; the repository root and the
# fixture directory's path inside it are derived from FIXTURE_DIR.

if(NOT DEFINED KRC OR NOT DEFINED KRLD OR NOT DEFINED FIXTURE_DIR OR NOT DEFINED WORK)
    message(FATAL_ERROR "KRC, KRLD, FIXTURE_DIR and WORK are required")
endif()

file(MAKE_DIRECTORY "${WORK}")
# The fixture is at <repository>/debugger/tests/fixtures/kr32.
get_filename_component(REPO "${FIXTURE_DIR}/../../../.." ABSOLUTE)
file(RELATIVE_PATH FIXTURE_PREFIX "${REPO}" "${FIXTURE_DIR}")
if(NOT DEFINED SYSROOT)
    set(SYSROOT "${REPO}/krc/sysroot")
endif()

# compile(<output> <source relative to the repository root> [extra arguments...])
function(compile out source)
    execute_process(COMMAND "${KRC}" --target=kr32 --sysroot "${SYSROOT}" -O0 -c
                            ${ARGN} "${source}" -o "${out}"
                    WORKING_DIRECTORY "${REPO}"
                    RESULT_VARIABLE state ERROR_VARIABLE error)
    if(NOT state EQUAL 0)
        message(FATAL_ERROR "compiling ${source} failed:\n${error}")
    endif()
endfunction()

compile("${WORK}/m3.kro" "${FIXTURE_PREFIX}/m3.c")

# crt0 and getchar are assembled by the linker. They are named relative to the
# repository root for the same reason: a source path the assembler records (a
# `.debug_line` unit, for example) resolves from the checkout root.
execute_process(COMMAND "${KRLD}"
                        "${WORK}/m3.kro"
                        "krc/targets/kr32/runtime/crt0.s"
                        "${FIXTURE_PREFIX}/getchar.s"
                        -o "${WORK}/m3.kr32"
                        --base=0x10000 --entry=_start
                WORKING_DIRECTORY "${REPO}"
                RESULT_VARIABLE state ERROR_VARIABLE error)
if(NOT state EQUAL 0)
    message(FATAL_ERROR "linking m3.kr32 failed:\n${error}")
endif()

file(SHA256 "${FIXTURE_DIR}/m3.kr32" checked_in)
file(SHA256 "${WORK}/m3.kr32" rebuilt)
if(NOT checked_in STREQUAL rebuilt)
    message(FATAL_ERROR
        "m3.kr32 does not match its source:\n"
        "  recorded ${checked_in}\n"
        "  rebuilt  ${rebuilt}\n"
        "run debugger/tests/fixtures/kr32/regenerate.ps1 and commit the image")
endif()

# The recorded source path must resolve from the checkout root: that is the
# debugger's default source root, and the byte comparison above cannot prove it
# because both sides could carry the same wrong path.
execute_process(COMMAND "${KRC}" --dump-symbols "${WORK}/m3.kr32"
                OUTPUT_VARIABLE symbols ERROR_VARIABLE error
                RESULT_VARIABLE state)
if(NOT state EQUAL 0)
    message(FATAL_ERROR "krc --dump-symbols m3.kr32 failed:\n${error}")
endif()
string(REPLACE "\r\n" "\n" symbols "${symbols}")
string(REPLACE "\n" ";" lines "${symbols}")
set(seen_source FALSE)
foreach(line IN LISTS lines)
    if(line MATCHES "^source [0-9]+ (.+)$")
        set(recorded "${CMAKE_MATCH_1}")
        if(NOT EXISTS "${REPO}/${recorded}")
            message(FATAL_ERROR
                "recorded source '${recorded}' does not resolve from ${REPO}")
        endif()
        set(seen_source TRUE)
    endif()
endforeach()
if(NOT seen_source)
    message(FATAL_ERROR "m3.kr32 carries no source record")
endif()

message(STATUS "m3.kr32 matches its source and resolves from ${REPO}")
