# Runs a KR232 runtime regression image with a fresh --fs-root and checks:
#   - the VM exit status (EXPECT_EXIT),
#   - an optional display transcript substring (EXPECT_OUTPUT),
#   - optionally that tmpfile left no kr32_tmp_* file behind (CHECK_NO_TMPFILE).
#
# Required: VM, IMAGE, WORK, EXPECT_EXIT
# Optional: MAX_STEPS (default 8000000), EXPECT_OUTPUT, EXPECT_OUTPUT_ABSENT,
#           EXPECT_STDERR, CHECK_NO_TMPFILE, KEYBOARD_INPUT

foreach(required VM IMAGE WORK EXPECT_EXIT)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
if(NOT EXISTS "${VM}")
    message(FATAL_ERROR "VM not found: ${VM}")
endif()
if(NOT EXISTS "${IMAGE}")
    message(FATAL_ERROR "image not found: ${IMAGE}")
endif()
if(NOT DEFINED MAX_STEPS)
    set(MAX_STEPS 8000000)
endif()

set(fs_root "${WORK}/fs-root")
file(REMOVE_RECURSE "${fs_root}")
file(MAKE_DIRECTORY "${fs_root}")

set(keyboard_args)
if(DEFINED KEYBOARD_INPUT AND NOT KEYBOARD_INPUT STREQUAL "")
    list(APPEND keyboard_args --keyboard-input "${KEYBOARD_INPUT}")
endif()

execute_process(COMMAND "${VM}" vm "${IMAGE}" --display null
                        --max-steps ${MAX_STEPS} --dump display
                        --fs-root "${fs_root}" ${keyboard_args}
                OUTPUT_VARIABLE output ERROR_VARIABLE error
                RESULT_VARIABLE result)
if(NOT result EQUAL EXPECT_EXIT)
    message(FATAL_ERROR
        "expected exit ${EXPECT_EXIT}, got ${result}\nstdout:\n${output}\nstderr:\n${error}")
endif()
if(DEFINED EXPECT_OUTPUT AND NOT EXPECT_OUTPUT STREQUAL "")
    string(FIND "${output}" "${EXPECT_OUTPUT}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR
            "expected output '${EXPECT_OUTPUT}', got:\n${output}${error}")
    endif()
endif()
if(DEFINED EXPECT_OUTPUT_ABSENT AND NOT EXPECT_OUTPUT_ABSENT STREQUAL "")
    string(FIND "${output}" "${EXPECT_OUTPUT_ABSENT}" position)
    if(NOT position EQUAL -1)
        message(FATAL_ERROR
            "output unexpectedly contains '${EXPECT_OUTPUT_ABSENT}':\n${output}")
    endif()
endif()
if(DEFINED EXPECT_STDERR AND NOT EXPECT_STDERR STREQUAL "")
    string(FIND "${error}" "${EXPECT_STDERR}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR
            "stderr does not contain '${EXPECT_STDERR}', got:\n${error}")
    endif()
endif()
if(DEFINED CHECK_NO_TMPFILE AND CHECK_NO_TMPFILE)
    file(GLOB leftovers "${fs_root}/kr32_tmp_*")
    if(NOT leftovers STREQUAL "")
        message(FATAL_ERROR
            "tmpfile left a file behind in ${fs_root}: ${leftovers}")
    endif()
endif()
message(STATUS "ran ${IMAGE}: exit ${result}")
