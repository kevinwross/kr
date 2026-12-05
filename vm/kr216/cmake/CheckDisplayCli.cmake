# Runs the kr216 emulator's display CLI and checks one of its observable contracts.
#
#   cmake -DEMU=<kr216> [-DIMAGE=<program.kr216>] -DWORK=<dir> -DMODE=<mode>
#         [-DEXPECT_GOLDEN=<committed.ppm>] [-DEXPECT_HASH=<decimal>]
#         [-DFONT_SCALE=<percent>] -P CheckDisplayCli.cmake
#
# Modes:
#   equal-dump  a --screenshot run with no --display (headless by contract) must leave stdout
#               byte-identical to an explicit --display=null --display-dump run, and report a
#               presentation hash.
#   screenshot  --screenshot with no --display must stay headless and write the committed PPM
#               byte for byte.
#   hash        --display=null must report the expected presentation hash on stderr.
#   invalid     --display with an unknown value must fail with the documented diagnostic and
#               exit status 2, not fall back to a default.
#
# FONT_SCALE pins --display-font-scale for the committed-image rows: the golden and its hash are
# the native 8x16 render (100%), while the product default is 130% and covered by its own rows.
#
# Every run that executes the guest passes --max-steps: the surface default is no limit, and a
# window-close or a hang would otherwise replace the assertion with an unbounded run.
#
# The presenter's null backend is used throughout: the image is host-independent (compiled glyph
# data, integer drawing), so a mismatch is a real change to the renderer or the pinned image.

foreach(variable EMU MODE WORK)
    if(NOT DEFINED ${variable} OR "${${variable}}" STREQUAL "")
        message(FATAL_ERROR "CheckDisplayCli: ${variable} is required")
    endif()
endforeach()
if(NOT EXISTS "${EMU}")
    message(FATAL_ERROR "CheckDisplayCli: emulator not found: ${EMU}")
endif()
file(MAKE_DIRECTORY "${WORK}")

# The committed screenshot golden and its hash pin the native 8x16 cell: those rows pass
# FONT_SCALE=100 explicitly. An unset FONT_SCALE keeps the product default (130%).
set(scale_args)
if(DEFINED FONT_SCALE AND NOT "${FONT_SCALE}" STREQUAL "")
    set(scale_args --display-font-scale "${FONT_SCALE}")
endif()

# One emulator invocation. execute_process captures stdout and stderr separately, which is what
# makes the equal-dump comparison meaningful: the presentation diagnostics go to stderr.
function(run_emulator output_var error_var result_var)
    execute_process(
        COMMAND "${EMU}" ${ARGN}
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        RESULT_VARIABLE result)
    string(REPLACE "\r\n" "\n" output "${output}")
    string(REPLACE "\r\n" "\n" error "${error}")
    set(${output_var} "${output}" PARENT_SCOPE)
    set(${error_var} "${error}" PARENT_SCOPE)
    set(${result_var} "${result}" PARENT_SCOPE)
endfunction()

function(require_image)
    if(NOT DEFINED IMAGE OR "${IMAGE}" STREQUAL "" OR NOT EXISTS "${IMAGE}")
        message(FATAL_ERROR "CheckDisplayCli: ${MODE} needs IMAGE; got '${IMAGE}'")
    endif()
endfunction()

if(MODE STREQUAL "equal-dump")
    require_image()
    run_emulator(null_output null_error null_result
                 vm --display null --max-steps 1000000 ${scale_args} --dump display "${IMAGE}")
    if(NOT null_result EQUAL 0)
        message(FATAL_ERROR
            "the --display=null run failed (${null_result}):\n${null_output}${null_error}")
    endif()
    # No --display: --screenshot alone selects the headless backend by contract, so this run
    # opens no window and must print exactly what the explicit null run prints.
    run_emulator(shot_output shot_error shot_result
                 vm --screenshot "${WORK}/equal-dump.ppm" --max-steps 1000000
                 ${scale_args} --dump display "${IMAGE}")
    if(NOT shot_result EQUAL 0)
        message(FATAL_ERROR
            "the --screenshot run (no --display) failed (${shot_result}):\n"
            "${shot_output}${shot_error}")
    endif()
    if(NOT null_output STREQUAL shot_output)
        message(FATAL_ERROR
            "--screenshot without --display changed the run's stdout.\n"
            "--display=null --display-dump:\n${null_output}\n"
            "--screenshot ... --display-dump:\n${shot_output}\n")
    endif()
    if(NOT shot_error MATCHES "presentation hash [1-9][0-9]*")
        message(FATAL_ERROR
            "the --screenshot run reported no presentation hash:\n${shot_error}")
    endif()
    message(STATUS "CheckDisplayCli: --screenshot without --display is headless and matches the null run")
elseif(MODE STREQUAL "screenshot")
    require_image()
    if(NOT DEFINED EXPECT_GOLDEN OR NOT EXISTS "${EXPECT_GOLDEN}")
        message(FATAL_ERROR "CheckDisplayCli: screenshot needs a committed EXPECT_GOLDEN")
    endif()
    set(output "${WORK}/screenshot.ppm")
    # No --display: the no-option form must stay headless and write the last image.
    run_emulator(output_text error_text result
                 vm --screenshot "${output}" --max-steps 1000000 ${scale_args} "${IMAGE}")
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "the screenshot run failed (${result}):\n${output_text}${error_text}")
    endif()
    if(NOT EXISTS "${output}")
        message(FATAL_ERROR "the screenshot run wrote no ${output}")
    endif()
    file(SHA256 "${output}" actual)
    file(SHA256 "${EXPECT_GOLDEN}" expected)
    if(NOT actual STREQUAL expected)
        file(SIZE "${output}" actual_size)
        file(SIZE "${EXPECT_GOLDEN}" expected_size)
        message(FATAL_ERROR
            "the display screenshot does not match ${EXPECT_GOLDEN}.\n"
            "Actual ${actual_size} bytes, committed ${expected_size} bytes.\n"
            "The scene and the font are fixed: if the change was intended, regenerate the\n"
            "committed golden with the emulator and say why.\n")
    endif()
    if(DEFINED EXPECT_HASH AND NOT EXPECT_HASH STREQUAL "")
        string(FIND "${error_text}" "presentation hash ${EXPECT_HASH}" position)
        if(position EQUAL -1)
            message(FATAL_ERROR
                "expected presentation hash ${EXPECT_HASH} on stderr, got:\n${error_text}")
        endif()
    endif()
    message(STATUS "CheckDisplayCli: ${output} matches ${EXPECT_GOLDEN}")
elseif(MODE STREQUAL "hash")
    require_image()
    if(NOT DEFINED EXPECT_HASH OR EXPECT_HASH STREQUAL "")
        message(FATAL_ERROR "CheckDisplayCli: hash needs an EXPECT_HASH")
    endif()
    run_emulator(output_text error_text result
                 vm --display null --max-steps 1000000 ${scale_args} "${IMAGE}")
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "the hash run failed (${result}):\n${output_text}${error_text}")
    endif()
    string(FIND "${error_text}" "presentation hash ${EXPECT_HASH}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR
            "expected presentation hash ${EXPECT_HASH} on stderr, got:\n${error_text}")
    endif()
    message(STATUS "CheckDisplayCli: presentation hash ${EXPECT_HASH}")
elseif(MODE STREQUAL "invalid")
    run_emulator(output_text error_text result vm image.kr216 --display bogus)
    if(NOT result EQUAL 125)
        message(FATAL_ERROR
            "invalid --display value exited ${result}, expected 125:\n${output_text}${error_text}")
    endif()
    set(expected
        "kr216: invalid value for '--display': 'bogus' (expected one of: auto, window, headless, null)")
    string(FIND "${error_text}" "${expected}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "expected the documented diagnostic, got:\n${error_text}")
    endif()
    message(STATUS "CheckDisplayCli: invalid --display value fails with status 125")
else()
    message(FATAL_ERROR "CheckDisplayCli: unknown MODE '${MODE}'")
endif()
