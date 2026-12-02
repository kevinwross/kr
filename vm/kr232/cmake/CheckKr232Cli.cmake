# Runs the surface-2 executable with a `|`-separated argument list and checks the
# process result and one substring of its streams.
#
#   cmake -DVM=<exe> "-DARGS=vm|image.kr232|--bogus" -DEXPECT_EXIT=125
#         "-DSTDERR_CONTAINS=kr232: unknown option '--bogus'" -P CheckKr232Cli.cmake
#
# At least one of STDERR_CONTAINS, STDOUT_CONTAINS, STDOUT_EMPTY is required so a
# row can never pass by only checking the status.
foreach(required VM ARGS EXPECT_EXIT)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

string(REPLACE "|" ";" arguments "${ARGS}")
execute_process(COMMAND "${VM}" ${arguments}
                OUTPUT_VARIABLE output ERROR_VARIABLE error
                RESULT_VARIABLE result)
if(NOT result EQUAL EXPECT_EXIT)
    message(FATAL_ERROR
        "expected exit ${EXPECT_EXIT}, got ${result}\nstdout:\n${output}\nstderr:\n${error}")
endif()
if(DEFINED STDERR_CONTAINS AND NOT STDERR_CONTAINS STREQUAL "")
    string(FIND "${error}" "${STDERR_CONTAINS}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR
            "stderr does not contain '${STDERR_CONTAINS}':\n${error}")
    endif()
endif()
if(DEFINED STDOUT_CONTAINS AND NOT STDOUT_CONTAINS STREQUAL "")
    string(FIND "${output}" "${STDOUT_CONTAINS}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR
            "stdout does not contain '${STDOUT_CONTAINS}':\n${output}")
    endif()
endif()
if(DEFINED STDOUT_EMPTY AND STDOUT_EMPTY)
    if(NOT output STREQUAL "")
        message(FATAL_ERROR "expected no stdout, got:\n${output}")
    endif()
endif()
