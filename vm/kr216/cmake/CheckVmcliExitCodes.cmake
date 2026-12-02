# The exit status of each way a kr216 run stops (docs/vm-cli.md, "Exit-code
# policy"), for the stops that need an image. `legacy` stays kr216's existing
# table — budget 3, trap 4, guest status verbatim; `family` maps the host-caused
# stops to 124 (budget), 125 (host error, checked in CheckVmcliExitPolicy.cmake)
# and 126 (trap), and still passes a guest status through unchanged, with a clean
# halt at 0 under both policies.
#
# The table is `args@exit@stdout-contains@stderr-contains`, `|` separating
# arguments. The three fixture paths are substituted for `<HELLO>`, `<TRAP>` and
# `<ABI>`; the guest rows build those images, so this row depends on them.

foreach(required VM HELLO TRAP ABI)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

set(cases
    # Every row runs headless (the surface default presents a window). The budget rows pass the
    # bound they test; every other guest run passes an explicit generous budget so a regression
    # that stops halting fails at a bound rather than running forever.
    # Budget exhausted: legacy 3, family 124.
    "<HELLO>|--display=null|--max-steps|1@3@@instruction budget exhausted"
    "<HELLO>|--display=null|--max-steps|1|--exit-policy|family@124@@instruction budget exhausted"
    # An unhandled trap: legacy 4, family 126.
    "<TRAP>|--display=null|--max-steps|1000000@4@@trap 4 (address error)"
    "<TRAP>|--display=null|--max-steps|1000000|--exit-policy|family@126@@trap 4 (address error)"
    # A clean halt (the guest's own exit 0) is 0 under both policies.
    "<HELLO>|--display=null|--max-steps|1000000|--kr216.display-dump@0@Hello, KR216!@"
    "<HELLO>|--display=null|--max-steps|1000000|--kr216.display-dump|--exit-policy|family@0@Hello, KR216!@"
    # A guest status passes through verbatim under both policies.
    "<ABI>|--display=null|--max-steps|1000000|--kr216.display-dump@42@abi ok@"
    "<ABI>|--display=null|--max-steps|1000000|--kr216.display-dump|--exit-policy|family@42@abi ok@"
)

set(index 0)
foreach(entry IN LISTS cases)
    string(REPLACE "@" ";" fields "${entry}")
    list(GET fields 0 args)
    list(GET fields 1 expected_code)
    list(GET fields 2 expected_stdout)
    list(GET fields 3 expected_stderr)
    string(REPLACE "<HELLO>" "${HELLO}" args "${args}")
    string(REPLACE "<TRAP>" "${TRAP}" args "${args}")
    string(REPLACE "<ABI>" "${ABI}" args "${args}")

    string(REPLACE "|" ";" argv "${args}")
    execute_process(COMMAND "${VM}" vm ${argv}
                    OUTPUT_VARIABLE output
                    ERROR_VARIABLE error
                    RESULT_VARIABLE code)
    if(NOT code EQUAL expected_code)
        message(FATAL_ERROR
            "case ${index}: expected exit ${expected_code}, got ${code}\n"
            "argv: ${args}\nstdout:\n${output}\nstderr:\n${error}")
    endif()
    if(NOT expected_stdout STREQUAL "")
        string(FIND "${output}" "${expected_stdout}" position)
        if(position EQUAL -1)
            message(FATAL_ERROR
                "case ${index}: stdout is missing '${expected_stdout}':\n${output}")
        endif()
    endif()
    if(NOT expected_stderr STREQUAL "")
        string(FIND "${error}" "${expected_stderr}" position)
        if(position EQUAL -1)
            message(FATAL_ERROR
                "case ${index}: stderr is missing '${expected_stderr}':\n${error}")
        endif()
    endif()
    math(EXPR index "${index} + 1")
endforeach()

message(STATUS "${index} exit-code cases matched")
