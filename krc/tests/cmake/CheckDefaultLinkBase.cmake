# Q2/H-08 regression driver: the kr216 default load address is 0x200 in every
# spelling. krld and krc image must agree when neither `--base` nor `--layout` is
# given; the dead local `link_options` block that named 0x100 for kr216 in krc was
# deleted, so this pins the effective default to the one the facade uses.
#
#   cmake -DKRLD=<krld> -DKRC=<krc> -DWORK=<scratch dir> -P CheckDefaultLinkBase.cmake
cmake_minimum_required(VERSION 3.25)

foreach(required KRLD KRC WORK)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "pass -D${required}=...")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(asm216 "${WORK}/probe216.s")
file(WRITE "${asm216}" ".text\n.global _start\n_start:\n    HALT\n")
set(asm232 "${WORK}/probe232.s")
file(WRITE "${asm232}" ".globl main\n.text\nmain:\n  push r2\n  sys\n")

function(expect_default_base label exe expected)
    execute_process(COMMAND "${exe}" ${ARGN}
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                    TIMEOUT 30)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "${label}: command failed: ${out}${err}")
    endif()
    string(FIND "${out}" "${expected}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "${label}: expected '${expected}' in section sizes: ${out}${err}")
    endif()
    message(STATUS "${label}: ${expected}")
endfunction()

expect_default_base("krld kr216 default base" "${KRLD}" ".text 0x200 size="
    --target=kr216 --entry=_start --print-size "${asm216}"
    -o "${WORK}/krld216.kr216")
expect_default_base("krc image kr216 default base" "${KRC}" ".text 0x200 size="
    image --target=kr216 --entry=_start --print-size "${asm216}"
    -o "${WORK}/krc216.kr216")
expect_default_base("krld kr232 default base" "${KRLD}" ".text 0x200 size="
    --target=kr232 --entry=main --print-size "${asm232}"
    -o "${WORK}/krld232.kr232")
expect_default_base("krc image kr232 default base" "${KRC}" ".text 0x200 size="
    image --target=kr232 --entry=main --print-size "${asm232}"
    -o "${WORK}/krc232.kr232")
