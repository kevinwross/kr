# Requires that krc's emitted assembly ends with exactly one newline at every
# requested optimisation level, and that the levels agree on that property.
#
# The kr232 cross-block text passes split the assembly with `start <=
# text.size()`, so a text ending in a newline gained one phantom empty final
# line per pass and each rejoin appended a newline for it: -O1 ended with seven
# trailing newlines where -O0 ended with one. The assembler hashes the whole
# assembly text to build its debug-label prefix, so the extra lines were not
# invisible -- they changed the object's build ID. This row calls the defect out
# as a text property instead of leaving it to a byte comparison.
#
# Required: KRC, SOURCE, WORK
# Optional: TARGET (kr32 is the default), LEVELS (a semicolon list; the default
#           covers -O0, -O1, -O2 and -Os)

foreach(required KRC SOURCE WORK)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "pass -D${required}=<value>")
    endif()
endforeach()
if(NOT DEFINED TARGET)
    set(TARGET kr32)
endif()
if(NOT DEFINED LEVELS)
    set(LEVELS "-O0;-O1;-O2;-Os")
endif()

file(MAKE_DIRECTORY "${WORK}")

set(trailing_counts)
foreach(level IN LISTS LEVELS)
    string(REPLACE "-" "" level_name "${level}")
    set(output "${WORK}/tail_${level_name}.s")
    file(REMOVE "${output}")
    execute_process(
        COMMAND "${KRC}" "--target=${TARGET}" ${level} -S "${SOURCE}" -o "${output}"
        RESULT_VARIABLE status
        OUTPUT_VARIABLE discarded
        ERROR_VARIABLE errors)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "krc -S ${level} failed (${status}): ${errors}${discarded}")
    endif()
    if(NOT EXISTS "${output}")
        message(FATAL_ERROR "krc -S ${level} reported success but wrote no ${output}")
    endif()

    # Count the newline bytes at the end of the file. Reading as hex keeps the
    # check byte-exact and independent of text encoding.
    file(READ "${output}" hex HEX)
    string(TOLOWER "${hex}" hex)
    string(LENGTH "${hex}" length)
    set(trailing 0)
    set(position "${length}")
    while(position GREATER 1)
        math(EXPR pair_start "${position} - 2")
        string(SUBSTRING "${hex}" ${pair_start} 2 pair)
        if(NOT pair STREQUAL "0a")
            break()
        endif()
        math(EXPR trailing "${trailing} + 1")
        math(EXPR position "${position} - 2")
    endwhile()
    if(NOT trailing EQUAL 1)
        message(FATAL_ERROR
            "assembly at ${level} ends with ${trailing} newline bytes, expected exactly 1: ${output}")
    endif()
    list(APPEND trailing_counts "${trailing}")
endforeach()

list(REMOVE_DUPLICATES trailing_counts)
list(LENGTH trailing_counts unique_counts)
if(NOT unique_counts EQUAL 1)
    message(FATAL_ERROR
        "optimisation levels disagree on the trailing newline count: ${trailing_counts}")
endif()
message(STATUS "assembly ends with exactly one newline at every level (${LEVELS})")
