# Q5 (M-36) regression driver: one exit convention for krc, krc image and krld:
#   0 success/help/version, 1 processing/IO/malformed-input failure,
#   2 command-line usage error (unknown option, missing operand, required
#     argument, conflicting flags).
# Bare drivers print usage to stderr and exit 2.
#
#   cmake -DKRC=<krc> -DKRLD=<krld> -DWORK=<scratch dir> -P CheckExitCodeConvention.cmake
cmake_minimum_required(VERSION 3.25)

foreach(required KRC KRLD WORK)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "pass -D${required}=...")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(good_c "${WORK}/good.c")
set(broken_c "${WORK}/broken.c")
set(good_s "${WORK}/good32.s")
file(WRITE "${good_c}" "int main(void) { return 0; }\n")
file(WRITE "${broken_c}" "int main(void) { return missing_symbol; }\n")
file(WRITE "${good_s}" ".text\n.global _start\n_start:\n    MOV R2, #7\n")
set(missing "${WORK}/does-not-exist")

function(expect_code label expected exe)
    execute_process(COMMAND "${exe}" ${ARGN}
                    WORKING_DIRECTORY "${WORK}"
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                    TIMEOUT 30)
    if(NOT status EQUAL expected)
        message(FATAL_ERROR "${label}: expected exit ${expected}, got ${status}\nstdout: ${out}\nstderr: ${err}")
    endif()
    set(LAST_OUT "${out}" PARENT_SCOPE)
    set(LAST_ERR "${err}" PARENT_SCOPE)
    message(STATUS "${label}: exit ${status}")
endfunction()

# ---- krc compile surface ----------------------------------------------------
expect_code("krc bare invocation" 2 "${KRC}")
if(NOT LAST_OUT STREQUAL "")
    message(FATAL_ERROR "krc bare invocation wrote usage to stdout: ${LAST_OUT}")
endif()
string(FIND "${LAST_ERR}" "Usage: krc" found)
if(found EQUAL -1)
    message(FATAL_ERROR "krc bare invocation did not print usage to stderr: ${LAST_ERR}")
endif()
expect_code("krc --help" 0 "${KRC}" --help)
if(LAST_OUT STREQUAL "")
    message(FATAL_ERROR "krc --help wrote nothing to stdout")
endif()
string(FIND "${LAST_OUT}" "Exit status: 0 success; 1 processing or I/O failure" found)
if(found EQUAL -1)
    message(FATAL_ERROR "krc --help does not document the exit-status convention")
endif()
expect_code("krc --version" 0 "${KRC}" --version)
expect_code("krc unknown option" 2 "${KRC}" --no-such-option)
expect_code("krc missing -o operand" 2 "${KRC}" -o)
expect_code("krc conflicting -S -c" 2 "${KRC}" -S -c "${good_c}" -o "${WORK}/both.s")
expect_code("krc no output requested" 2 "${KRC}" --target=kr32 "${good_c}")
expect_code("krc --dump-symbols without a file" 2 "${KRC}" --dump-symbols)
expect_code("krc missing source is processing" 1 "${KRC}" -S --target=kr32 "${missing}.c" -o "${WORK}/m.s")
expect_code("krc compile error is processing" 1 "${KRC}" -S --target=kr32 "${broken_c}" -o "${WORK}/b.s")
expect_code("krc --dump-symbols missing image is processing" 1 "${KRC}" --dump-symbols "${missing}.kr32")
expect_code("krc single source -S -o succeeds" 0 "${KRC}" -S --target=kr32 "${good_c}" -o "${WORK}/g.s")

# ---- krc image surface ------------------------------------------------------
# `krc image --help` exits 0 (`--version` is not a `krc image` option; it is an
# unknown option and therefore a usage error).
expect_code("krc image --help" 0 "${KRC}" image --help)
string(FIND "${LAST_OUT}" "Exit status: 0 success; 1 processing or I/O failure" found)
if(found EQUAL -1)
    message(FATAL_ERROR "krc image --help does not document the exit-status convention")
endif()
expect_code("krc image unknown --version" 2 "${KRC}" image --version)
# Usage errors are 2.
expect_code("krc image bare invocation" 2 "${KRC}" image)
expect_code("krc image unknown option" 2 "${KRC}" image --no-such-option)
expect_code("krc image missing -o operand" 2 "${KRC}" image -o)
expect_code("krc image missing --map operand" 2 "${KRC}" image --map)
expect_code("krc image missing --sym operand" 2 "${KRC}" image --sym)
expect_code("krc image unknown target" 2 "${KRC}" image --target=nope "${good_s}" -o "${WORK}/x.kr32")
expect_code("krc image invalid --base" 2 "${KRC}" image --target=kr32 --base=notanumber "${good_s}" -o "${WORK}/x.kr32")
expect_code("krc image suffix contradicts target" 2 "${KRC}" image --target=kr32 "${good_s}" -o "${WORK}/x.kr232")
# Processing/IO errors are 1.
expect_code("krc image missing input is processing" 1 "${KRC}" image --target=kr32 --entry=_start "${missing}.s" -o "${WORK}/x.kr32")
expect_code("krc image link failure is processing" 1 "${KRC}" image --target=kr32 --entry=no_such_entry "${good_s}" -o "${WORK}/x.kr32")
expect_code("krc image bad layout is processing" 1 "${KRC}" image --target=kr32 --layout="${missing}.layout" "${good_s}" -o "${WORK}/x.kr32")
expect_code("krc image succeeds" 0 "${KRC}" image --target=kr32 --entry=_start "${good_s}" -o "${WORK}/ok.kr32")

# ---- krld surface -----------------------------------------------------------
expect_code("krld bare invocation" 2 "${KRLD}")
if(NOT LAST_OUT STREQUAL "")
    message(FATAL_ERROR "krld bare invocation wrote usage to stdout: ${LAST_OUT}")
endif()
string(FIND "${LAST_ERR}" "Usage: krld" found)
if(found EQUAL -1)
    message(FATAL_ERROR "krld bare invocation did not print usage to stderr: ${LAST_ERR}")
endif()
expect_code("krld --help" 0 "${KRLD}" --help)
string(FIND "${LAST_OUT}" "Exit status: 0 success; 1 processing or I/O failure" found)
if(found EQUAL -1)
    message(FATAL_ERROR "krld --help does not document the exit-status convention")
endif()
expect_code("krld --version" 0 "${KRLD}" --version)
expect_code("krld unknown option" 2 "${KRLD}" --no-such-option)
expect_code("krld missing -o operand" 2 "${KRLD}" -o)
expect_code("krld missing --map operand" 2 "${KRLD}" --map)
expect_code("krld missing --sym operand" 2 "${KRLD}" --sym)
expect_code("krld unknown target" 2 "${KRLD}" --target=nope "${good_s}" -o "${WORK}/x.kr32")
expect_code("krld invalid --base" 2 "${KRLD}" --base=notanumber "${good_s}" -o "${WORK}/x.kr32")
expect_code("krld missing input is processing" 1 "${KRLD}" "${missing}.kro" -o "${WORK}/x.kr32")
expect_code("krld link failure is processing" 1 "${KRLD}" --target=kr32 --entry=no_such_entry "${good_s}" -o "${WORK}/x.kr32")
expect_code("krld succeeds" 0 "${KRLD}" --target=kr32 --entry=_start "${good_s}" -o "${WORK}/ok.kr32")
