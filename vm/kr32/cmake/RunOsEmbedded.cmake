if(NOT DEFINED KR32 OR NOT DEFINED BINARY_DIR)
    message(FATAL_ERROR "KR32 and BINARY_DIR are required")
endif()

# Run away from the development kr32os/build directory and clear the override
# variables so this only succeeds through the embedded image pair.
set(_work "${BINARY_DIR}/embedded-os")
file(MAKE_DIRECTORY "${_work}")
file(REMOVE_RECURSE "${_work}/kr32os")
file(REMOVE "${_work}/bios.bin" "${_work}/kernel.bin")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            --unset=KR32OS_BIN --unset=KR32OS_BIOS
            "${KR32}" os --display null --max-steps 12000000 --serial-input "exit 0\n"
    WORKING_DIRECTORY "${_work}"
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error
    RESULT_VARIABLE _result)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR "embedded kr32 os failed (${_result}): ${_output}${_error}")
endif()
if(NOT _output MATCHES "os: embedded kernel")
    message(FATAL_ERROR "embedded OS source was not reported: ${_output}")
endif()
if(NOT _output MATCHES "HALTED exit=0")
    message(FATAL_ERROR "embedded KR32OS did not exit cleanly: ${_output}")
endif()
# The stop report prints registers in hexadecimal (PC/SP/FLAGS always did), and it
# must start a line of its own even when the guest's last serial byte did not end
# a line ("Scrolling" without its newline used to glue onto the report).
if(NOT _output MATCHES "R0=0x[0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F]")
    message(FATAL_ERROR "registers are not reported in hex: ${_output}")
endif()
string(FIND "${_output}" "\nHALTED exit=0" _halted_line_start)
if(_halted_line_start EQUAL -1)
    message(FATAL_ERROR "the HALTED report did not start a line: ${_output}")
endif()

# A tight budget is the LIMIT path: exit 124, hexadecimal registers, and the
# report on a fresh line after the guest's unterminated output.
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            --unset=KR32OS_BIN --unset=KR32OS_BIOS
            "${KR32}" os --display null --max-steps 5000
    WORKING_DIRECTORY "${_work}"
    OUTPUT_VARIABLE _limit_output
    ERROR_VARIABLE _limit_error
    RESULT_VARIABLE _limit_result)
if(NOT _limit_result EQUAL 124)
    message(FATAL_ERROR "budget stop returned ${_limit_result}, expected 124: ${_limit_output}${_limit_error}")
endif()
if(NOT _limit_output MATCHES "LIMIT after 5000 steps")
    message(FATAL_ERROR "the budget stop did not report LIMIT: ${_limit_output}")
endif()
if(NOT _limit_output MATCHES "R0=0x[0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F][0-9A-F]")
    message(FATAL_ERROR "the limit report's registers are not hex: ${_limit_output}")
endif()
string(FIND "${_limit_output}" "\nLIMIT after" _limit_line_start)
if(_limit_line_start EQUAL -1)
    message(FATAL_ERROR "the LIMIT report did not start a line: ${_limit_output}")
endif()
