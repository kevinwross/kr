# `krc image` and `krld` must expose the same link surface where they share the
# linker: a `--layout` file places sections at the same addresses, `--print-size`
# prints the same section report, and the resulting container bytes match.
#
# Required: KRC, KRLD, SOURCE, WORK
# Optional: ADDRESS (the placed `.text` address; default 0x12000)
cmake_minimum_required(VERSION 3.25)

foreach(required KRC KRLD SOURCE WORK)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
foreach(file KRC KRLD SOURCE)
    if(NOT EXISTS "${${file}}")
        message(FATAL_ERROR "${file} does not exist: ${${file}}")
    endif()
endforeach()
if(NOT DEFINED ADDRESS OR ADDRESS STREQUAL "")
    set(ADDRESS 0x12000)
endif()
if(NOT ADDRESS MATCHES "^0x[0-9A-Fa-f]+$")
    message(FATAL_ERROR "ADDRESS must be 0x-prefixed hex, got '${ADDRESS}'")
endif()

file(MAKE_DIRECTORY "${WORK}")
file(WRITE "${WORK}/placement.layout"
    "# Applied to both front ends: .text moves away from the default 0x10000.\n"
    ".text ${ADDRESS}\n")

execute_process(
    COMMAND "${KRLD}" --target=kr32 --entry=entry
            "--layout=${WORK}/placement.layout" --print-size
            -o "${WORK}/krld.kr32" "${SOURCE}"
    RESULT_VARIABLE krld_result OUTPUT_VARIABLE krld_output
    ERROR_VARIABLE krld_error)
if(NOT krld_result EQUAL 0)
    message(FATAL_ERROR "krld failed:\n${krld_output}${krld_error}")
endif()
execute_process(
    COMMAND "${KRC}" image --target=kr32 --entry=entry
            "--layout=${WORK}/placement.layout" --print-size
            -o "${WORK}/image.kr32" "${SOURCE}"
    RESULT_VARIABLE image_result OUTPUT_VARIABLE image_output
    ERROR_VARIABLE image_error)
if(NOT image_result EQUAL 0)
    message(FATAL_ERROR "krc image failed:\n${image_output}${image_error}")
endif()

file(SHA256 "${WORK}/krld.kr32" krld_hash)
file(SHA256 "${WORK}/image.kr32" image_hash)
if(NOT krld_hash STREQUAL image_hash)
    message(FATAL_ERROR
        "--layout images differ between krld (${krld_hash}) and krc image (${image_hash})")
endif()

function(section_size_lines text out)
    string(REPLACE "\n" ";" rows "${text}")
    set(lines)
    foreach(row IN LISTS rows)
        if(row MATCHES "size=[0-9]+ align=[0-9]+")
            list(APPEND lines "${row}")
        endif()
    endforeach()
    string(REPLACE ";" "\n" joined "${lines}")
    set(${out} "${joined}" PARENT_SCOPE)
endfunction()

section_size_lines("${krld_output}" krld_sizes)
section_size_lines("${image_output}" image_sizes)
if(krld_sizes STREQUAL "" OR NOT krld_sizes STREQUAL image_sizes)
    message(FATAL_ERROR
        "--print-size output differs:\nkrld:\n${krld_sizes}\nkrc image:\n${image_sizes}")
endif()
string(FIND "${image_sizes}" ".text ${ADDRESS} size=" placed)
if(placed EQUAL -1)
    message(FATAL_ERROR
        "--layout did not move .text to ${ADDRESS}:\n${image_sizes}")
endif()
message(STATUS
    "--layout and --print-size agree: \n${image_sizes}\nimages match (${image_hash})")
