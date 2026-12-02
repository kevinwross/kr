# Runs one headless display command and checks what the presenter produced.
#
# A display row is the whole path a screenshot takes: the guest run, the
# presenter's deterministic image, and the PPM file. This script checks the three
# observable results:
#   1. the command exits 0 and prints the display summary for the requested
#      source and native size;
#   2. the summary's presentation hash equals a checked-in golden, which pins the
#      rendered cells and glyphs (a text row) or the committed pixels (a frame
#      row);
#   3. the PPM the same run wrote hashes (sha256) to a checked-in golden, so the
#      bytes a consumer opens are the ones the golden describes.
#
# A null-backend screenshot is host-independent (docs/presenter.md in the
# compiler checkout): compiled glyph data, integer drawing and a fixed byte
# order. The two hosts' rows therefore compare against the same goldens.
#
# Required:
#   VM               -- the emulator executable
#   IMAGE            -- the guest image
#   WORK             -- a per-row work directory; the screenshot lands there
#   EXPECT_SOURCE    -- "framebuffer" or "text"
#   EXPECT_SIZE      -- the native image size, for example 800x600
#   EXPECT_HASH_FILE -- the checked-in presentation-hash golden, one 16-hex line
#   EXPECT_SHA_FILE  -- the checked-in sha256 of the PPM, one line
# Optional:
#   ARGS             -- '|'-separated extra argv before the display options

foreach(required VM IMAGE WORK EXPECT_SOURCE EXPECT_SIZE EXPECT_HASH_FILE
                 EXPECT_SHA_FILE)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
foreach(path IN ITEMS "${VM}" "${IMAGE}" "${EXPECT_HASH_FILE}" "${EXPECT_SHA_FILE}")
    if(NOT EXISTS "${path}")
        message(FATAL_ERROR "not found: ${path}")
    endif()
endforeach()

file(READ "${EXPECT_HASH_FILE}" expected_hash)
string(STRIP "${expected_hash}" expected_hash)
file(READ "${EXPECT_SHA_FILE}" expected_sha)
string(STRIP "${expected_sha}" expected_sha)

set(extra_args)
if(DEFINED ARGS AND NOT ARGS STREQUAL "")
    string(REPLACE "|" ";" extra_args "${ARGS}")
endif()

file(MAKE_DIRECTORY "${WORK}")
set(screenshot "${WORK}/display.ppm")
file(REMOVE "${screenshot}")

# The attached `--display=null` spelling is what the help documents, and it also
# exercises the front end's `--name=value` expansion before the family parser.
execute_process(
    COMMAND "${VM}" vm "${IMAGE}" ${extra_args}
            --display=null --screenshot "${screenshot}"
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
    RESULT_VARIABLE code)
if(NOT code EQUAL 0)
    message(FATAL_ERROR
        "the display run exited ${code}\nstdout:\n${output}\nstderr:\n${error}")
endif()
if(NOT output MATCHES "display: ([a-z]+) ([0-9]+x[0-9]+) hash ([0-9a-f]+)")
    message(FATAL_ERROR "no display summary in the output:\n${output}\n${error}")
endif()
set(measured_source "${CMAKE_MATCH_1}")
set(measured_size "${CMAKE_MATCH_2}")
set(measured_hash "${CMAKE_MATCH_3}")
if(NOT measured_source STREQUAL EXPECT_SOURCE)
    message(FATAL_ERROR "the display rendered '${measured_source}', expected '${EXPECT_SOURCE}'")
endif()
if(NOT measured_size STREQUAL EXPECT_SIZE)
    message(FATAL_ERROR "the display image is ${measured_size}, expected ${EXPECT_SIZE}")
endif()
if(NOT measured_hash STREQUAL expected_hash)
    message(FATAL_ERROR
        "presentation hash ${measured_hash} does not match golden ${expected_hash}")
endif()

if(NOT EXISTS "${screenshot}")
    message(FATAL_ERROR "the run wrote no screenshot at ${screenshot}")
endif()
file(SHA256 "${screenshot}" measured_sha)
if(NOT measured_sha STREQUAL expected_sha)
    message(FATAL_ERROR
        "screenshot sha256 ${measured_sha} does not match golden ${expected_sha}")
endif()

message(STATUS
    "display ${measured_source} ${measured_size} hash ${measured_hash}; "
    "screenshot sha256 matches the golden")
