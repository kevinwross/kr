# The strict-integer accept/reject table for kr232's numeric options
# (docs/vm-cli.md, "Strict numeric validation"). Every value is parsed by
# `krcm::vmcli`, not by a tail-ignoring `strtoul`: decimal and `0x` hexadecimal are
# accepted up to the option's maximum, and the empty value, a sign, whitespace,
# `0x` without digits, trailing junk and an out-of-range value are rejected with
# the contract's sentence and no image is ever read.
#
# An accepted value still meets the unreadable-image message, which proves the
# parser handed it on; the process status is the legacy host-error status 2.
#
# The table is `args@exit@stderr`, `|` separating arguments (see
# CheckVmcliDiagnostics.cmake for the encoding).

if(NOT DEFINED VM)
    message(FATAL_ERROR "VM is required")
endif()

set(cases
    # Accepted: decimal, hexadecimal, zero and each option's maximum.
    "vm|image.kr232|--display=null|--max-steps|0@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--max-steps|0x10@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--max-steps|18446744073709551615@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--base|0@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--base|0xFFFFFFFF@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--break|0x104@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--watch|268435456@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--watch-page|4096@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--break-max|4294967295@2@kr232: cannot read 'image.kr232'"

    # Rejected: every shape the contract lists, with the first bad character.
    "vm|image.kr232|--display=null|--max-steps|+1@2@kr232: invalid value for '--max-steps': '+1' (a sign is not allowed)"
    "vm|image.kr232|--display=null|--max-steps|-1@2@kr232: invalid value for '--max-steps': '-1' (a sign is not allowed)"
    "vm|image.kr232|--display=null|--max-steps| 1@2@kr232: invalid value for '--max-steps': ' 1' (whitespace is not allowed)"
    "vm|image.kr232|--display=null|--max-steps|1 @2@kr232: invalid value for '--max-steps': '1 ' (whitespace is not allowed)"
    "vm|image.kr232|--display=null|--max-steps|0x@2@kr232: invalid value for '--max-steps': '0x' (0x needs at least one hexadecimal digit)"
    "vm|image.kr232|--display=null|--max-steps|0xG@2@kr232: invalid value for '--max-steps': '0xG' (unexpected character 'G')"
    "vm|image.kr232|--display=null|--max-steps|12z@2@kr232: invalid value for '--max-steps': '12z' (unexpected character 'z')"
    "vm|image.kr232|--display=null|--base|0x100000000@2@kr232: invalid value for '--base': '0x100000000' (out of range: at most 4294967295)"
    "vm|image.kr232|--display=null|--max-steps|18446744073709551616@2@kr232: invalid value for '--max-steps': '18446744073709551616' (out of range: at most 18446744073709551615)"
    "vm|image.kr232|--display=null|--break-max|4294967296@2@kr232: invalid value for '--break-max': '4294967296' (out of range: at most 4294967295)"
    "vm|image.kr232|--display=null|--watch-page|-5@2@kr232: invalid value for '--watch-page': '-5' (a sign is not allowed)"
    "vm|image.kr232|--display=null|--exit-policy|strict@2@kr232: invalid value for '--exit-policy': 'strict' (expected one of legacy|family)"
)

# An empty value is covered by the unit rows: a CMake list drops a trailing empty
# element, so it cannot be spelled through this table.

set(index 0)
foreach(entry IN LISTS cases)
    string(REPLACE "@" ";" fields "${entry}")
    list(GET fields 0 args)
    list(GET fields 1 expected_code)
    list(GET fields 2 expected_stderr)

    string(REPLACE "|" ";" argv "${args}")
    execute_process(COMMAND "${VM}" ${argv}
                    OUTPUT_VARIABLE output
                    ERROR_VARIABLE error
                    RESULT_VARIABLE code)
    if(NOT code EQUAL expected_code)
        message(FATAL_ERROR
            "case ${index}: expected exit ${expected_code}, got ${code}\n"
            "argv: ${args}\nstdout:\n${output}\nstderr:\n${error}")
    endif()
    set(expected "${expected_stderr}\n")
    if(NOT error STREQUAL expected)
        message(FATAL_ERROR
            "case ${index}: stderr mismatch for '${args}'\n"
            "expected:\n${expected}\nactual:\n${error}")
    endif()
    if(NOT output STREQUAL "")
        message(FATAL_ERROR "case ${index}: stdout should be empty, got:\n${output}")
    endif()
    math(EXPR index "${index} + 1")
endforeach()

message(STATUS "${index} strict-integer cases matched")
