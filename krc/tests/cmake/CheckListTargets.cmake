# Checks the complete `krc --list-targets` profile table rather than only that
# the string "kr32" appears somewhere in the output.
#
# Required: EXE

if(NOT DEFINED EXE OR "${EXE}" STREQUAL "")
    message(FATAL_ERROR "EXE is required")
endif()

execute_process(
    COMMAND "${EXE}" --list-targets
    OUTPUT_VARIABLE output
    ERROR_VARIABLE error
    RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "krc --list-targets failed (${result}): ${output}${error}")
endif()
if(NOT error STREQUAL "")
    message(FATAL_ERROR "krc --list-targets wrote to stderr: ${error}")
endif()

foreach(expected IN ITEMS
        "kr32  register  pointer=32  data=ilp32  backend=yes"
        "kr64  register  pointer=64  data=lp64  backend=no"
        "kr216  register  pointer=16  data=ip16-long32  backend=yes"
        "kr232  register  pointer=32  data=ilp32  backend=yes")
    string(FIND "${output}" "${expected}\n" found)
    if(found EQUAL -1)
        message(FATAL_ERROR
            "krc --list-targets is missing the expected profile line '${expected}':\n${output}")
    endif()
endforeach()

# The removed KR16 target must not reappear in the profile table.
string(REGEX MATCH "(^|\n)kr16 " removed "${output}")
if(NOT removed STREQUAL "")
    message(FATAL_ERROR "krc --list-targets still lists the removed kr16 target:\n${output}")
endif()

message(STATUS "krc --list-targets lists kr32, kr64 (profile only), kr216 and kr232")
