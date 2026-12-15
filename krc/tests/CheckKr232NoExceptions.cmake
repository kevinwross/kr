# The KR232 -fno-exceptions claim (ADR 0065 §Capability, kr232-plan §15): a
# clean C++ program built with the flag has no `.cpp_except` section and links
# without the unwinder. The program is compiled a second time with exceptions
# enabled and the section is required to appear there, so the absence check is
# known to run over assembly that would carry the section.
#
# The runtime objects are assembled with --far-calls because libc_full is
# larger than a rel16 call reaches; eh.s is deliberately absent, so a program
# that needed the unwinder would fail to link instead of quietly running.
#
# Required: KRC, KRLD, VM, CRT0, SOURCE, LIBC, IO, INCLUDE, WORK
# Optional: EXPECT_EXIT (default 42)
cmake_minimum_required(VERSION 3.25)

foreach(required KRC KRLD VM CRT0 SOURCE LIBC IO INCLUDE WORK)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "pass -D${required}=<value>")
    endif()
endforeach()
if(NOT DEFINED EXPECT_EXIT)
    set(EXPECT_EXIT 42)
endif()

file(MAKE_DIRECTORY "${WORK}")
set(include_args -I "${INCLUDE}")

# 1. Assembly with the flag: no `.cpp_except` section.
set(assembly "${WORK}/no_exceptions.kr232.s")
file(REMOVE "${assembly}")
execute_process(COMMAND "${KRC}" -S --target kr232 -fno-exceptions
                        "${SOURCE}" -o "${assembly}"
                RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "krc -S -fno-exceptions failed: ${out}${err}")
endif()
if(NOT EXISTS "${assembly}")
    message(FATAL_ERROR "krc -S reported success but wrote no ${assembly}")
endif()
file(READ "${assembly}" text)
string(FIND "${text}" ".cpp_except" section)
if(NOT section EQUAL -1)
    message(FATAL_ERROR
        "-fno-exceptions assembly still names .cpp_except:\n${text}")
endif()

# The same program with exceptions enabled must carry the section, otherwise
# the check above would pass over assembly that never had one.
set(enabled "${WORK}/exceptions_enabled.kr232.s")
file(REMOVE "${enabled}")
execute_process(COMMAND "${KRC}" -S --target kr232
                        "${SOURCE}" -o "${enabled}"
                RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "krc -S with exceptions failed: ${out}${err}")
endif()
file(READ "${enabled}" text)
string(FIND "${text}" ".cpp_except" section)
if(section EQUAL -1)
    message(FATAL_ERROR
        "the exceptions-enabled assembly has no .cpp_except, so the absence "
        "check above is vacuous:\n${text}")
endif()

# 2. Object, link against libc_full and fileio_full only, then run: a program
# that never throws links without eh.s and keeps the program's status.
foreach(unit CRT0 SOURCE LIBC IO)
    get_filename_component(unit_name "${${unit}}" NAME_WE)
    set(object "${WORK}/${unit_name}.o")
    file(REMOVE "${object}")
    # Only the program is built with the flag; the runtime and crt0 are not C++
    # translation units and keep their ordinary invocation.
    set(flag_args)
    if(unit STREQUAL "SOURCE")
        set(flag_args -fno-exceptions)
    endif()
    execute_process(COMMAND "${KRC}" -c --target kr232 --far-calls ${flag_args}
                            ${include_args} "${${unit}}" -o "${object}"
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "compiling ${unit} failed: ${out}${err}")
    endif()
    list(APPEND objects "${object}")
endforeach()

set(image "${WORK}/no_exceptions.kr232")
file(REMOVE "${image}")
execute_process(COMMAND "${KRLD}" --entry=_start ${objects} -o "${image}"
                RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL 0)
    message(FATAL_ERROR
        "linking -fno-exceptions program without eh.s failed: ${out}${err}")
endif()
if(NOT EXISTS "${image}")
    message(FATAL_ERROR "krld reported success but wrote no ${image}")
endif()

# Run headless like the other executed rows: a host compositor would otherwise let
# SDL2 open a window and leak through its Wayland backend under the sanitizer.
execute_process(COMMAND "${VM}" vm "${image}" --display null --max-steps 200000
                RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT status EQUAL EXPECT_EXIT)
    message(FATAL_ERROR
        "expected exit ${EXPECT_EXIT}, got ${status}\n${out}${err}")
endif()
message(STATUS "the -fno-exceptions program has no .cpp_except and exited ${status}")
