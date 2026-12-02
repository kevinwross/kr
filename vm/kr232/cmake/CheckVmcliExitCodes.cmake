# The exit status of each way a kr232 run stops (docs/vm-cli.md, "Exit-code
# policy"), for the stops that need an image. `legacy` stays kr232's existing
# table — budget 0, trap 1, guest status verbatim; `family` maps the host-caused
# stops to 124 (budget), 125 (host error, checked in CheckVmcliExitPolicy.cmake) and
# 126 (trap), and still passes a guest status through unchanged.
#
# The table is `args@exit@stdout-contains`, `|` separating arguments. The four
# fixture paths are substituted for `<HALT>`, `<TRAP>`, `<KERNEL>` and `<PROGRAM>`.

foreach(required VM HALT TRAP KERNEL PROGRAM)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

set(cases
    # Every row is headless and bounded: presentation is on by default, so
    # automation opts out with --display=null, and the rows that used to rely on
    # the implicit 1,000,000-step budget name it.
    # Budget exhausted: legacy 0 (kr232's historical status), family 124.
    "<HALT>|--base|0x08000000|--max-steps|1|--display=null@0@stopped after"
    "<HALT>|--base|0x08000000|--max-steps|1|--exit-policy|family|--display=null@124@stopped after"
    # An unhandled trap: legacy 1, family 126.
    "<TRAP>|--base|0x104|--max-steps|1000000|--display=null@1@"
    "<TRAP>|--base|0x104|--max-steps|1000000|--exit-policy|family|--display=null@126@"
    # A clean halt is the guest's own status under both policies: 0 here.
    "<HALT>|--base|0x08000000|--max-steps|1000000|--display=null@0@halted status 0"
    "<HALT>|--base|0x08000000|--max-steps|1000000|--exit-policy|family|--display=null@0@halted status 0"
    # A guest status passes through verbatim under both policies.
    "<KERNEL>|--kr232.user|<PROGRAM>|--max-steps|200000|--display=null@42@"
    "<KERNEL>|--kr232.user|<PROGRAM>|--max-steps|200000|--exit-policy|family|--display=null@42@"
)

set(index 0)
foreach(entry IN LISTS cases)
    string(REPLACE "@" ";" fields "${entry}")
    list(GET fields 0 args)
    list(GET fields 1 expected_code)
    list(GET fields 2 expected_stdout)
    string(REPLACE "<HALT>" "${HALT}" args "${args}")
    string(REPLACE "<TRAP>" "${TRAP}" args "${args}")
    string(REPLACE "<KERNEL>" "${KERNEL}" args "${args}")
    string(REPLACE "<PROGRAM>" "${PROGRAM}" args "${args}")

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
    math(EXPR index "${index} + 1")
endforeach()

message(STATUS "${index} exit-code cases matched")
