# The negative half of the KR232 weak-stub split (ADR 0065 §Runtime, kr232-plan
# §15): a program that throws but is linked without eh.s must fail at link time
# with `undefined symbol '__cxa_throw'`. The weak `_Unwind_Resume` stub in
# fileio_full keeps a program that never throws linkable, but __cxa_throw exists
# only in eh.s, so a throwing program cannot silently stop at run time.
#
# Required: KRC, KRLD, CRT0, SOURCE, LIBC, IO, INCLUDE, WORK
cmake_minimum_required(VERSION 3.25)

foreach(required KRC KRLD CRT0 SOURCE LIBC IO INCLUDE WORK)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "pass -D${required}=<value>")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(include_args -I "${INCLUDE}")

# libc_full is larger than a rel16 call reaches, so everything is assembled in
# the wide form. eh.s is never compiled or linked here: that is the point.
foreach(unit CRT0 SOURCE LIBC IO)
    get_filename_component(unit_name "${${unit}}" NAME_WE)
    set(object "${WORK}/${unit_name}.o")
    file(REMOVE "${object}")
    execute_process(COMMAND "${KRC}" -c --target kr232 --far-calls
                            ${include_args} "${${unit}}" -o "${object}"
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "compiling ${unit} failed: ${out}${err}")
    endif()
    list(APPEND objects "${object}")
endforeach()

set(image "${WORK}/without_eh.kr232")
file(REMOVE "${image}")
execute_process(COMMAND "${KRLD}" --entry=_start ${objects} -o "${image}"
                RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(status EQUAL 0)
    message(FATAL_ERROR
        "linking a throwing program without eh.s succeeded; it must name the "
        "missing __cxa_throw")
endif()
set(combined "${out}${err}")
string(FIND "${combined}" "undefined symbol '__cxa_throw'" found)
if(found EQUAL -1)
    message(FATAL_ERROR
        "the link failure did not name undefined symbol '__cxa_throw': "
        "${combined}")
endif()
message(STATUS "the throwing program without eh.s refused at link: ${combined}")
