# Runs one `krvm surface 1` command line and checks its exit status and output.
#
# A ctest row names one behaviour (the help text, the version tuple, the `--`
# separator); this script is the shared runner, so the row is the contract and not
# the comparison.
#
# Required:
#   VM     -- the emulator executable
#   ARGS   -- '|'-separated argv after the executable. The separator is '|' because
#             a CMake list passed through -D would split into separate arguments.
# Optional:
#   EXPECT_EXIT     -- exact process status (default 0)
#   STDOUT_CONTAINS -- '|'-separated literal substrings the output must contain
#   STDOUT_ABSENT   -- '|'-separated literal substrings the output must not contain
#   STDERR_CONTAINS -- the same for stderr
#   STDERR_ABSENT   -- the same for stderr
#   STDERR_EXACT    -- exact stderr text (a trailing newline is assumed)
#   STDOUT_EMPTY=1  -- stdout must be empty
#   STDERR_EMPTY=1  -- stderr must be empty

foreach(required VM ARGS)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

set(expected_exit 0)
if(DEFINED EXPECT_EXIT)
    set(expected_exit "${EXPECT_EXIT}")
endif()

string(REPLACE "|" ";" arguments "${ARGS}")
execute_process(COMMAND "${VM}" ${arguments}
                OUTPUT_VARIABLE output
                ERROR_VARIABLE error
                RESULT_VARIABLE code)

if(NOT code EQUAL expected_exit)
    message(FATAL_ERROR
        "expected exit ${expected_exit}, got ${code}\n"
        "argv: ${ARGS}\nstdout:\n${output}\nstderr:\n${error}")
endif()

if(DEFINED STDOUT_EMPTY AND STDOUT_EMPTY)
    if(NOT output STREQUAL "")
        message(FATAL_ERROR "stdout should be empty, got:\n${output}")
    endif()
endif()
if(DEFINED STDERR_EMPTY AND STDERR_EMPTY)
    if(NOT error STREQUAL "")
        message(FATAL_ERROR "stderr should be empty, got:\n${error}")
    endif()
endif()

if(DEFINED STDERR_EXACT)
    set(expected "${STDERR_EXACT}\n")
    if(STDERR_EXACT STREQUAL "")
        set(expected "")
    endif()
    if(NOT error STREQUAL expected)
        message(FATAL_ERROR
            "stderr mismatch\nexpected:\n${expected}\nactual:\n${error}")
    endif()
endif()

foreach(variable IN ITEMS STDOUT_CONTAINS STDOUT_ABSENT STDERR_CONTAINS STDERR_ABSENT)
    if(NOT DEFINED ${variable} OR "${${variable}}" STREQUAL "")
        continue()
    endif()
    string(REPLACE "|" ";" needles "${${variable}}")
    if(variable MATCHES "ABSENT$")
        set(expected_presence -1)
        set(where "not expected")
    else()
        set(expected_presence 1)
        set(where "missing")
    endif()
    if(variable MATCHES "^STDOUT")
        set(haystack "${output}")
    else()
        set(haystack "${error}")
    endif()
    foreach(needle IN LISTS needles)
        string(FIND "${haystack}" "${needle}" position)
        if(expected_presence GREATER 0 AND position EQUAL -1)
            message(FATAL_ERROR "${where} on stdout/stderr: '${needle}'\nstdout:\n${output}\nstderr:\n${error}")
        elseif(expected_presence LESS 0 AND NOT position EQUAL -1)
            message(FATAL_ERROR "unexpected '${needle}' in stdout/stderr\nstdout:\n${output}\nstderr:\n${error}")
        endif()
    endforeach()
endforeach()

message(STATUS "argv '${ARGS}' exited ${code} as expected")
