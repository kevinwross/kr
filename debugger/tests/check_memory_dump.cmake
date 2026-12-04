# Runs krdbg_demo headless with `--dump memory` and compares the printed MEMORY
# block with a committed expected text file.
#
# The dump is the State panel's own text (surface.cpp shares one implementation),
# so this is the headless assertion that the adapters' spans and the current
# stack use reached the summary. The expected file holds the heading and every
# row exactly as printed, including the "?" unknown markers.
#
# Variables:
#   DEMO      the krdbg_demo executable
#   EXPECTED  the expected MEMORY block file
#   ARGUMENTS demo arguments separated by `|` (paths contain no `|`)

if(NOT DEFINED DEMO OR NOT DEFINED EXPECTED)
    message(FATAL_ERROR "DEMO and EXPECTED are required")
endif()
if(NOT EXISTS "${DEMO}")
    message(FATAL_ERROR "krdbg_demo not found at ${DEMO}")
endif()
if(NOT EXISTS "${EXPECTED}")
    message(FATAL_ERROR "expected memory block not found: ${EXPECTED}")
endif()

set(args "")
if(DEFINED ARGUMENTS AND NOT ARGUMENTS STREQUAL "")
    string(REPLACE "|" ";" args "${ARGUMENTS}")
endif()

execute_process(COMMAND "${DEMO}" ${args}
                OUTPUT_VARIABLE output
                ERROR_VARIABLE error
                RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR
        "krdbg_demo failed (${result}) for ${EXPECTED}:\n${error}${output}")
endif()

file(READ "${EXPECTED}" expected)
# The demo writes "\n"; a Windows console pipe may carry "\r\n". Normalise both
# sides so one expected file serves every host.
string(REPLACE "\r\n" "\n" output "${output}")
string(REPLACE "\r\n" "\n" expected "${expected}")
string(STRIP "${output}" output)
string(STRIP "${expected}" expected)

string(FIND "${output}" "${expected}" found)
if(found EQUAL -1)
    message(FATAL_ERROR
        "memory dump mismatch for ${EXPECTED}\n"
        "  command:  ${DEMO} ${args}\n"
        "  expected:\n${expected}\n"
        "  output:\n${output}\n"
        "Re-record the expected block when the display change is intentional.")
endif()
message(STATUS "memory dump matches ${EXPECTED}")
