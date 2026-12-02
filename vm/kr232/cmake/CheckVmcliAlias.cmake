# One deprecated kr232 spelling against its canonical surface-1 name: the same
# image, the same stdout and the same exit status, and exactly the one warning the
# contract fixes on stderr (docs/vm-cli.md, "Deprecation policy"). The canonical
# spelling must write nothing to stderr.
#
# Required: VM, IMAGE, LEGACY, CANONICAL
#   LEGACY, CANONICAL -- '|'-separated arguments after `vm IMAGE`
# Optional:
#   PROGRAM       -- path substituted for `<PROGRAM>` in both lists
#   INPUT_TEXT    -- written to WORK and substituted for `<INPUT>` in both lists
#   WORK          -- directory the input file is written to
#   EXPECT_EXIT   -- exact status the two runs must share (and return)
#   STDOUT_CONTAINS -- '|'-separated literal substrings the shared stdout carries
#   WARNING_FROM, WARNING_TO -- the deprecated and canonical spellings; the script
#                    builds the fixed sentence from them so a semicolon never has
#                    to survive a -D argument

foreach(required VM IMAGE LEGACY CANONICAL)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

set(replacements)
if(DEFINED PROGRAM AND NOT PROGRAM STREQUAL "")
    list(APPEND replacements "<PROGRAM>" "${PROGRAM}")
endif()
if(DEFINED INPUT_TEXT AND NOT INPUT_TEXT STREQUAL "")
    if(NOT DEFINED WORK OR WORK STREQUAL "")
        message(FATAL_ERROR "WORK is required with INPUT_TEXT")
    endif()
    file(MAKE_DIRECTORY "${WORK}")
    set(input_path "${WORK}/vmcli-alias-input.txt")
    file(WRITE "${input_path}" "${INPUT_TEXT}")
    list(APPEND replacements "<INPUT>" "${input_path}")
endif()

function(build_arguments encoded out)
    set(text "${encoded}")
    while(replacements)
        list(POP_FRONT replacements pair)
        list(POP_FRONT replacements value)
        string(REPLACE "${pair}" "${value}" text "${text}")
    endwhile()
    string(REPLACE "|" ";" arguments "${text}")
    set(${out} "${arguments}" PARENT_SCOPE)
endfunction()

build_arguments("${LEGACY}" legacy_arguments)
build_arguments("${CANONICAL}" canonical_arguments)

execute_process(COMMAND "${VM}" vm "${IMAGE}" ${legacy_arguments}
                OUTPUT_VARIABLE legacy_output
                ERROR_VARIABLE legacy_error
                RESULT_VARIABLE legacy_status)
execute_process(COMMAND "${VM}" vm "${IMAGE}" ${canonical_arguments}
                OUTPUT_VARIABLE canonical_output
                ERROR_VARIABLE canonical_error
                RESULT_VARIABLE canonical_status)

if(NOT legacy_status STREQUAL canonical_status)
    message(FATAL_ERROR
        "the alias and its canonical name exited differently: "
        "${legacy_status} vs ${canonical_status}\n"
        "legacy stderr:\n${legacy_error}\ncanonical stderr:\n${canonical_error}")
endif()
if(DEFINED EXPECT_EXIT AND NOT legacy_status EQUAL EXPECT_EXIT)
    message(FATAL_ERROR "expected exit ${EXPECT_EXIT}, got ${legacy_status}\n"
        "stdout:\n${legacy_output}\nstderr:\n${legacy_error}")
endif()
# The image, the console stream and the exit status are the observable behaviour;
# stdout equality is what makes the alias an alias rather than a second spelling of
# something else.
if(NOT legacy_output STREQUAL canonical_output)
    message(FATAL_ERROR
        "stdout differs between the alias and its canonical name\n"
        "legacy:\n${legacy_output}\ncanonical:\n${canonical_output}\n"
        "legacy stderr:\n${legacy_error}")
endif()

if(DEFINED WARNING_FROM AND NOT WARNING_FROM STREQUAL "")
    set(WARNING
        "kr232: '${WARNING_FROM}' is deprecated; use '${WARNING_TO}' (removed at next major release)")
    set(expected_warning "${WARNING}\n")
    if(NOT legacy_error STREQUAL expected_warning)
        message(FATAL_ERROR
            "legacy stderr is not exactly the one deprecation sentence\n"
            "expected:\n${expected_warning}\nactual:\n${legacy_error}")
    endif()
    if(NOT canonical_error STREQUAL "")
        message(FATAL_ERROR
            "the canonical spelling wrote to stderr:\n${canonical_error}")
    endif()
endif()

if(DEFINED STDOUT_CONTAINS AND NOT STDOUT_CONTAINS STREQUAL "")
    string(REPLACE "|" ";" needles "${STDOUT_CONTAINS}")
    foreach(needle IN LISTS needles)
        string(FIND "${legacy_output}" "${needle}" position)
        if(position EQUAL -1)
            message(FATAL_ERROR
                "the shared stdout is missing '${needle}':\n${legacy_output}")
        endif()
    endforeach()
endif()

message(STATUS "alias '${LEGACY}' is equivalent to '${CANONICAL}' (exit ${legacy_status})")
