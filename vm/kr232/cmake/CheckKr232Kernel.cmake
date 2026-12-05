# Runs the checked-in kernel with a user program and checks what came back.
#
# The kernel is guest code built by the single canonical fixture builder; the
# rebuild-and-compare check for it and every other fixture lives in
# CheckKr232FixtureDrift.cmake, so the drift guard is one row rather than a branch
# of this one.
#
# Required: VM, KERNEL, PROGRAM, EXPECT_EXIT
# Optional: FRAME_HASH, BLANK_IMAGE, INPUT, EXPECT_TRANSCRIPT, EXPECT_CONSOLE,
#           MAX_STEPS
#           FRAME_HASH        -- the frame the program must commit
#           BLANK_IMAGE       -- a program that commits without drawing; the
#                                golden may not equal its frame
#           INPUT             -- text queued on the display before the run
#           EXPECT_TRANSCRIPT -- text the display grid must contain
#           EXPECT_CONSOLE    -- text the debug serial stream must contain
#           MAX_STEPS         -- instruction budget, default 200000 (a row whose
#                                guest verification loops need more names it)

if(NOT DEFINED VM OR NOT DEFINED KERNEL OR NOT DEFINED PROGRAM OR NOT DEFINED EXPECT_EXIT)
    message(FATAL_ERROR "VM, KERNEL, PROGRAM and EXPECT_EXIT are required")
endif()
foreach(path IN ITEMS "${VM}" "${KERNEL}" "${PROGRAM}")
    if(NOT EXISTS "${path}")
        message(FATAL_ERROR "not found: ${path}")
    endif()
endforeach()

set(image "${KERNEL}")

set(optional_args)
if(DEFINED FRAME_HASH AND NOT FRAME_HASH STREQUAL "")
    list(APPEND optional_args --dump frame-hash)
endif()
if(DEFINED INPUT AND NOT INPUT STREQUAL "")
    list(APPEND optional_args --display-input "${INPUT}")
endif()

set(step_limit 200000)
if(DEFINED MAX_STEPS AND NOT MAX_STEPS STREQUAL "")
    set(step_limit "${MAX_STEPS}")
endif()

execute_process(COMMAND "${VM}" vm "${image}" --user "${PROGRAM}"
                        --max-steps ${step_limit} --display null --dump display
                        ${optional_args}
                OUTPUT_VARIABLE output ERROR_VARIABLE error
                RESULT_VARIABLE result)
if(NOT result EQUAL EXPECT_EXIT)
    message(FATAL_ERROR "expected exit ${EXPECT_EXIT}, got ${result}\n${output}${error}")
endif()

if(DEFINED EXPECT_TRANSCRIPT AND NOT EXPECT_TRANSCRIPT STREQUAL "")
    # The program's standard output is the display; --kr232.transcript prints its grid.
    if(NOT output MATCHES "transcript:\n([^\n]*\n)*${EXPECT_TRANSCRIPT}")
        message(FATAL_ERROR
            "expected display text '${EXPECT_TRANSCRIPT}' in:\n${output}")
    endif()
endif()

if(DEFINED EXPECT_CONSOLE AND NOT EXPECT_CONSOLE STREQUAL "")
    if(NOT output MATCHES "console:\n${EXPECT_CONSOLE}")
        message(FATAL_ERROR
            "expected debug serial text '${EXPECT_CONSOLE}' in:\n${output}")
    endif()
endif()

if(DEFINED FRAME_HASH AND NOT FRAME_HASH STREQUAL "")
    if(NOT output MATCHES "frame ([0-9a-f]+)")
        message(FATAL_ERROR "the emulator printed no frame hash:\n${output}${error}")
    endif()
    set(measured "${CMAKE_MATCH_1}")
    if(NOT measured STREQUAL FRAME_HASH)
        message(FATAL_ERROR "expected frame ${FRAME_HASH}, got ${measured}")
    endif()
    # A golden that equals the blank committed frame is not a drawing.
    if(DEFINED BLANK_IMAGE AND NOT BLANK_IMAGE STREQUAL "")
        execute_process(COMMAND "${VM}" vm "${BLANK_IMAGE}" --max-steps 1000000
                                --display null --dump frame-hash
                        OUTPUT_VARIABLE blank_output RESULT_VARIABLE blank_code)
        if(NOT blank_code EQUAL 0 OR NOT blank_output MATCHES "frame ([0-9a-f]+)")
            message(FATAL_ERROR "cannot measure the blank frame: ${blank_output}")
        endif()
        if(CMAKE_MATCH_1 STREQUAL FRAME_HASH)
            message(FATAL_ERROR
                "the golden ${FRAME_HASH} is the blank committed frame: nothing was drawn")
        endif()
    endif()
endif()

message(STATUS "the kernel ran the program and returned ${result}")
