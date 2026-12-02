# Renders the committed surface checks for the display rows (gaps G-002).
# Extends CheckKr32Cli.cmake with a screenshot file assertion and a stdout regex.

# Runs the surface-2 kr32 executable with a `|`-separated argument list.
#   cmake -DVM=<exe> "-DARGS=..." -DEXPECT_EXIT=0
#         [-DSTDOUT_CONTAINS=text] [-DSTDERR_CONTAINS=text]
#         [-DSTDOUT_REGEX=regex] [-DSCREENSHOT=path] -P CheckKr32Cli.cmake
foreach(required VM ARGS EXPECT_EXIT)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

string(REPLACE "|" ";" arguments "${ARGS}")
execute_process(COMMAND "${VM}" ${arguments}
                OUTPUT_VARIABLE output ERROR_VARIABLE error
                RESULT_VARIABLE result)
string(REPLACE "\r\n" "\n" output "${output}")
string(REPLACE "\r\n" "\n" error "${error}")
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
if(DEFINED STDOUT_REGEX AND NOT STDOUT_REGEX STREQUAL "")
    if(NOT output MATCHES "${STDOUT_REGEX}")
        message(FATAL_ERROR
            "stdout does not match '${STDOUT_REGEX}':\n${output}")
    endif()
endif()

# A screenshot is a binary P6 PPM of the presented surface. An empty or missing
# file, or one that does not start with the P6 magic, is a failed observation.
if(DEFINED SCREENSHOT AND NOT SCREENSHOT STREQUAL "")
    if(NOT EXISTS "${SCREENSHOT}")
        message(FATAL_ERROR "the screenshot was not written: ${SCREENSHOT}")
    endif()
    file(SIZE "${SCREENSHOT}" screenshot_size)
    if(screenshot_size LESS 16)
        message(FATAL_ERROR "the screenshot is empty: ${SCREENSHOT}")
    endif()
    file(READ "${SCREENSHOT}" screenshot_magic LIMIT 2 HEX)
    string(TOLOWER "${screenshot_magic}" screenshot_magic)
    if(NOT screenshot_magic STREQUAL "5036")
        message(FATAL_ERROR "the screenshot is not a P6 PPM: ${SCREENSHOT}")
    endif()
endif()
