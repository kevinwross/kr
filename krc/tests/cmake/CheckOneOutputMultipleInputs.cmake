# M-35 regression driver: `krc -c`/`-S` with several sources and one `-o` used
# to write every output to the same path and silently keep the last one. GCC
# rejects one -o with multiple inputs; the driver requires the same refusal and
# that no output file is left, while per-source output without -o still works.
#
#   cmake -DKRC=<krc> -DWORK=<scratch dir> -P CheckOneOutputMultipleInputs.cmake
cmake_minimum_required(VERSION 3.25)

foreach(required KRC WORK)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "pass -D${required}=...")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(a_c "${WORK}/alpha.c")
set(b_c "${WORK}/beta.c")
file(WRITE "${a_c}" "int alpha(void) { return 1; }\n")
file(WRITE "${b_c}" "int beta(void) { return 2; }\n")
set(a_s "${WORK}/alpha216.s")
set(b_s "${WORK}/beta216.s")
file(WRITE "${a_s}" ".text\n.global _start\n_start:\n    HALT\n")
file(WRITE "${b_s}" ".text\n.global other\nother:\n    HALT\n")

function(expect_multi_refusal label output)
    file(REMOVE "${output}")
    execute_process(COMMAND ${ARGN}
                    WORKING_DIRECTORY "${WORK}"
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                    TIMEOUT 30)
    set(combined "${out}${err}")
    if(status EQUAL 0)
        message(FATAL_ERROR "${label}: command succeeded; one -o with multiple inputs must be refused: ${combined}")
    endif()
    string(FIND "${combined}" "one -o with multiple inputs" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "${label}: refusal did not mention one -o with multiple inputs: ${combined}")
    endif()
    if(EXISTS "${output}")
        message(FATAL_ERROR "${label}: refused run left output at ${output}")
    endif()
    message(STATUS "${label}: refused: ${combined}")
endfunction()

set(out_c "${WORK}/out_c.kro")
set(out_s "${WORK}/out_s.s")
set(out_asm216 "${WORK}/out_asm216.kro")
set(out_bare216 "${WORK}/out_bare216.kro")
expect_multi_refusal("krc -c two C sources with one -o" "${out_c}"
    "${KRC}" -c --target=kr32 "${a_c}" "${b_c}" -o "${out_c}")
expect_multi_refusal("krc -S two C sources with one -o" "${out_s}"
    "${KRC}" -S --target=kr32 "${a_c}" "${b_c}" -o "${out_s}")
expect_multi_refusal("krc -c two kr216 assembly sources with one -o" "${out_asm216}"
    "${KRC}" -c --target=kr216 "${a_s}" "${b_s}" -o "${out_asm216}")
expect_multi_refusal("bare kr216 two C sources with one -o" "${out_bare216}"
    "${KRC}" --target=kr216 "${a_c}" "${b_c}" -o "${out_bare216}")

# Positive controls: one source with -o and several sources without -o still work.
set(one_s "${WORK}/one.s")
file(REMOVE "${one_s}")
execute_process(COMMAND "${KRC}" -S --target=kr32 "${a_c}" -o "${one_s}"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status
                OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
if(NOT status EQUAL 0 OR NOT EXISTS "${one_s}")
    message(FATAL_ERROR "one source with -S -o failed: ${out}${err}")
endif()

set(per_a "${WORK}/alpha.kr32.kro")
set(per_b "${WORK}/beta.kr32.kro")
file(REMOVE "${per_a}" "${per_b}")
execute_process(COMMAND "${KRC}" -c --target=kr32 "${a_c}" "${b_c}"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status
                OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "two -c sources without -o should write one object each: ${out}${err}")
endif()
if(NOT EXISTS "${per_a}" OR NOT EXISTS "${per_b}")
    message(FATAL_ERROR "two -c sources without -o did not write per-source objects")
endif()

# `-S` and `-c` together with one -o remain refused by the same guard.
set(both "${WORK}/both.out")
file(REMOVE "${both}")
execute_process(COMMAND "${KRC}" -S -c --target=kr32 "${a_c}" -o "${both}"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status
                OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
set(combined "${out}${err}")
if(status EQUAL 0 OR EXISTS "${both}")
    message(FATAL_ERROR "krc -S -c with one -o must be refused without output: ${combined}")
endif()
string(FIND "${combined}" "both write to -o" found)
if(found EQUAL -1)
    message(FATAL_ERROR "krc -S -c refusal lost its diagnostic: ${combined}")
endif()
