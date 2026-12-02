# Runs the fixed presenter scene through the null backend and compares the PPM it
# writes with the committed golden, byte for byte.
#
#   cmake -DDRIVER=<presenter-golden> -DEXPECT=<committed.ppm> -DWORK=<dir>
#         -P CheckPresenterGolden.cmake
#
# The image is host-independent: the glyph bitmap is compiled data and every
# drawing operation is integer arithmetic, so a mismatch is a real change to the
# presenter, the font asset or the renderer.

foreach(variable DRIVER EXPECT WORK)
    if(NOT DEFINED ${variable})
        message(FATAL_ERROR "CheckPresenterGolden: ${variable} is required")
    endif()
endforeach()
if(NOT EXISTS "${EXPECT}")
    message(FATAL_ERROR "CheckPresenterGolden: no committed golden at ${EXPECT}")
endif()

file(MAKE_DIRECTORY "${WORK}")
set(output "${WORK}/presenter-golden.ppm")
execute_process(
    COMMAND "${DRIVER}" "${output}"
    RESULT_VARIABLE state
    OUTPUT_VARIABLE driver_output
    ERROR_VARIABLE driver_error)
if(NOT state EQUAL 0)
    message(FATAL_ERROR
        "the presenter golden driver failed (${state}):\n${driver_output}${driver_error}")
endif()
if(NOT EXISTS "${output}")
    message(FATAL_ERROR "the presenter golden driver wrote no ${output}")
endif()

file(SHA256 "${output}" actual)
file(SHA256 "${EXPECT}" expected)
if(NOT actual STREQUAL expected)
    file(SIZE "${output}" actual_size)
    file(SIZE "${EXPECT}" expected_size)
    message(FATAL_ERROR
        "the presenter screenshot does not match ${EXPECT}.\n"
        "Actual ${actual_size} bytes, committed ${expected_size} bytes.\n"
        "The scene and the glyph bitmap are fixed: if the change was intended, "
        "regenerate the committed golden with the driver and say why.\n")
endif()
message(STATUS "CheckPresenterGolden: ${output} matches ${EXPECT}")
