# The opt-in family exit policy for the stops that need no image: a host error and
# a usage error (docs/vm-cli.md, "Exit-code policy"). `legacy` is the default and
# stays byte-for-byte what kr232 printed before surface 1 — host and usage 2 here;
# `family` answers 125 for both. The budget and trap statuses need an image and are
# in CheckVmcliExitCodes.cmake.
#
# The table is `args@exit@stderr`, `|` separating arguments.

if(NOT DEFINED VM)
    message(FATAL_ERROR "VM is required")
endif()

set(cases
    # Presentation is on by default, so every row is headless with --display=null;
    # each one stops before a presenter is created, which this also proves.
    # An unreadable image is a host error: legacy 2, family 125.
    "vm|missing.kr232|--display=null@2@kr232: cannot read 'missing.kr232'"
    "vm|missing.kr232|--display=null|--exit-policy|family@125@kr232: cannot read 'missing.kr232'"
    # An unreadable --display-inputfile is a host error too, not a usage error.
    "vm|image.kr232|--display=null|--display-inputfile|missing.txt@2@kr232: cannot read 'missing.txt'"
    "vm|image.kr232|--display=null|--display-inputfile|missing.txt|--exit-policy|family@125@kr232: cannot read 'missing.txt'"
    # An unreadable symbol file is only fatal under the family policy; legacy keeps
    # running without labels, which is what its users read.
    "vm|missing.kr232|--display=null|--symbols|missing.sym@2@kr232: cannot read symbols 'missing.sym'\nkr232: cannot read 'missing.kr232'"
    "vm|missing.kr232|--display=null|--symbols|missing.sym|--exit-policy|family@125@kr232: cannot read symbols 'missing.sym'"
    # Usage: an unknown option and a missing image. The policy is read from the
    # options accepted before the fault, so it must be given before the bad one.
    "vm|image.kr232|--display=null|--bogus@2@kr232: unknown option '--bogus'"
    "vm|image.kr232|--display=null|--exit-policy|family|--bogus@125@kr232: unknown option '--bogus'"
    "vm|--display=null@2@kr232: vm needs an image path"
    "vm|--display=null|--exit-policy|family@125@kr232: vm needs an image path"
    # After a bad option the policy was not parsed, so the stop stays legacy.
    "vm|image.kr232|--display=null|--bogus|--exit-policy|family@2@kr232: unknown option '--bogus'"
)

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

message(STATUS "${index} exit-policy cases matched")
