# The strict-integer accept/reject table for kr216's numeric options
# (docs/vm-cli.md, "Strict numeric validation"). Every value is parsed by
# `krcm::vmcli`, not by a tail-ignoring `strtoul`: decimal and `0x` hexadecimal are
# accepted up to the option's maximum, and the empty value, a sign, whitespace,
# `0x` without digits, trailing junk and an out-of-range value are rejected with
# the contract's sentence and no image is ever read.
#
# An accepted value still meets the unreadable-image message, which proves the
# parser handed it on; the process status is the legacy host-error status 2. The
# VM's own 16-bit address check follows the family 32-bit one, so a wide address
# is a usage error with the same sentence and a maximum of 65535.
#
# The table is `args@exit@stderr`, `|` separating arguments (see
# CheckVmcliDiagnostics.cmake for the encoding).

if(NOT DEFINED VM)
    message(FATAL_ERROR "VM is required")
endif()

set(cases
    # Accepted: decimal, hexadecimal, zero and each option's maximum.
    "vm|image.kr216|--max-steps|0@2@kr216: cannot open image.kr216"
    "vm|image.kr216|--max-steps|0x10@2@kr216: cannot open image.kr216"
    "vm|image.kr216|--max-steps|18446744073709551615@2@kr216: cannot open image.kr216"
    "vm|image.kr216|--watch|0xFFFF@2@kr216: cannot open image.kr216"
    "vm|image.kr216|--break|0x100@2@kr216: cannot open image.kr216"
    "vm|image.kr216|--watch-page|4095@2@kr216: cannot open image.kr216"
    "vm|image.kr216|--break-max|4294967295@2@kr216: cannot open image.kr216"

    # Rejected: every shape the contract lists, with the first bad character.
    "vm|image.kr216|--max-steps|+1@2@kr216: invalid value for '--max-steps': '+1' (a sign is not allowed)"
    "vm|image.kr216|--max-steps|-1@2@kr216: invalid value for '--max-steps': '-1' (a sign is not allowed)"
    "vm|image.kr216|--max-steps| 1@2@kr216: invalid value for '--max-steps': ' 1' (whitespace is not allowed)"
    "vm|image.kr216|--max-steps|1 @2@kr216: invalid value for '--max-steps': '1 ' (whitespace is not allowed)"
    "vm|image.kr216|--max-steps|0x@2@kr216: invalid value for '--max-steps': '0x' (0x needs at least one hexadecimal digit)"
    "vm|image.kr216|--max-steps|0xG@2@kr216: invalid value for '--max-steps': '0xG' (unexpected character 'G')"
    "vm|image.kr216|--max-steps|12z@2@kr216: invalid value for '--max-steps': '12z' (unexpected character 'z')"
    "vm|image.kr216|--max-steps|18446744073709551616@2@kr216: invalid value for '--max-steps': '18446744073709551616' (out of range: at most 18446744073709551615)"
    "vm|image.kr216|--break-max|4294967296@2@kr216: invalid value for '--break-max': '4294967296' (out of range: at most 4294967295)"
    "vm|image.kr216|--watch-page|-5@2@kr216: invalid value for '--watch-page': '-5' (a sign is not allowed)"
    "vm|image.kr216|--exit-policy|strict@2@kr216: invalid value for '--exit-policy': 'strict' (expected one of legacy|family)"
    # The VM's 16-bit address width, checked after the family parser.
    "vm|image.kr216|--watch|0x10000@2@kr216: invalid value for '--watch': '0x10000' (out of range: at most 65535)"
    "vm|image.kr216|--break|65536@2@kr216: invalid value for '--break': '65536' (out of range: at most 65535)"
    "vm|image.kr216|--watch-page|0x10000@2@kr216: invalid value for '--watch-page': '0x10000' (out of range: at most 65535)"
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
