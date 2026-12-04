# Runs krdbg_demo headless and compares its "frame hash" with a committed
# `.hash` file read at test time.
#
# The hash files are golden expectations that `KRDBG_UPDATE_GOLDENS=1` rewrites.
# Reading them here, in the test command, is what makes an edit take effect
# without a configure: a `file(READ)` in CMakeLists.txt would freeze the number
# the configure saw and a regenerated golden would silently keep comparing
# against the old value.
#
# Variables:
#   DEMO      the krdbg_demo executable
#   HASH_FILE the .hash file whose stripped contents are the expected hash
#   ARGUMENTS demo arguments separated by `|` (paths contain no `|`)
#
# A mismatch prints the command, the expected hash, and the demo output.

if(NOT DEFINED DEMO OR NOT DEFINED HASH_FILE)
    message(FATAL_ERROR "DEMO and HASH_FILE are required")
endif()
if(NOT EXISTS "${DEMO}")
    message(FATAL_ERROR "krdbg_demo not found at ${DEMO}")
endif()
if(NOT EXISTS "${HASH_FILE}")
    message(FATAL_ERROR "golden hash file not found: ${HASH_FILE}")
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
        "krdbg_demo failed (${result}) for the golden ${HASH_FILE}:\n${error}${output}")
endif()

file(READ "${HASH_FILE}" expected)
string(STRIP "${expected}" expected)
if(NOT expected MATCHES "^[0-9A-Fa-f]+$")
    message(FATAL_ERROR
        "${HASH_FILE} does not carry a frame hash (contents: '${expected}')")
endif()

string(FIND "${output}" "frame hash ${expected}" found)
if(found EQUAL -1)
    message(FATAL_ERROR
        "frame hash mismatch for ${HASH_FILE}\n"
        "  expected: ${expected}\n"
        "  command:  ${DEMO} ${args}\n"
        "  output:   ${output}\n"
        "Re-record the golden with KRDBG_UPDATE_GOLDENS=1 when the change is intentional.")
endif()
message(STATUS "frame hash ${expected} (${HASH_FILE})")
