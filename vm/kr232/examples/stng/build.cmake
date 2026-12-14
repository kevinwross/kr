# Builds the stng example for the kr232 VM.
#
# Usage, from anywhere:
#   cmake -DKRC=<krc> -DKRLD=<krld> -P examples/stng/build.cmake
#
# Optional:
#   -DWORK=<dir>        output directory (default: examples/stng/build)
#   -DLEVEL=-O2         optimisation level passed to every compile
#   -DRUNTIME_DIR=<dir> guest runtime sources (default: <sibling krcompiler>/targets/kr232/runtime)
#   -DVM=<kr232>  -DINPUT_FILE=<script>
#                       also run the image; without INPUT_FILE the VM is not started
#   -DMAX_STEPS=<n>     instruction budget for that run (default: 200000000)
#
# The image needs `--far-calls` on every unit, as game.cpp's text is beyond the
# 16-bit branch range; without it krld refuses with "needs --far-calls". The
# runtime is compiled here rather than taken from the sysroot because stng uses
# the console, display and file layers, not just the package objects.

if(NOT DEFINED KRC OR NOT DEFINED KRLD)
    message(FATAL_ERROR "build.cmake requires KRC and KRLD (krc and krld executables)")
endif()
foreach(tool KRC KRLD)
    if(NOT EXISTS "${${tool}}")
        message(FATAL_ERROR "${tool} points at ${${tool}}, which does not exist")
    endif()
endforeach()

get_filename_component(source_dir "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
if(NOT DEFINED WORK OR WORK STREQUAL "")
    set(WORK "${source_dir}/build")
endif()
get_filename_component(work "${WORK}" ABSOLUTE)
if(NOT DEFINED RUNTIME_DIR OR RUNTIME_DIR STREQUAL "")
    set(RUNTIME_DIR "${source_dir}/../../../../krc/targets/kr232/runtime")
endif()
get_filename_component(runtime "${RUNTIME_DIR}" ABSOLUTE)
if(NOT IS_DIRECTORY "${runtime}")
    message(FATAL_ERROR "runtime directory ${runtime} does not exist; set RUNTIME_DIR")
endif()

set(level_args)
if(DEFINED LEVEL AND NOT LEVEL STREQUAL "")
    list(APPEND level_args "${LEVEL}")
endif()

# The game units, in link order after main: every one is compiled separately so
# the multi-file cross-TU rules stay exercised.
set(units device galaxy game klingon kr232_display kr232_input
          library_computer main quadrant random ship)
# The runtime pieces stng needs: start-up, file I/O and stdio, the console
# package and the text display. `fileio_full.s` carries the full runtime's
# `__krc_memory_request`; adding `syscall.s` as well would duplicate it, and
# stng's full-runtime path uses none of `syscall.s`'s other symbols.
set(runtime_units crt0 fileio_full libc_full cons display display_call)

file(MAKE_DIRECTORY "${work}/runtime")

set(objects)
set(runtime_objects)
foreach(name IN LISTS runtime_units)
    if(name STREQUAL "crt0" OR name MATCHES "^(syscall|fileio_full|display_call)$")
        set(source "${runtime}/${name}.s")
    else()
        set(source "${runtime}/${name}.c")
    endif()
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "runtime source ${source} does not exist")
    endif()
    set(object "${work}/runtime/${name}.o")
    file(REMOVE "${object}")
    execute_process(
        COMMAND "${KRC}" -c --far-calls --target=kr232 ${level_args}
                "${source}" -o "${object}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "krc failed for runtime/${name} (${result}):\n${output}${errors}")
    endif()
    list(APPEND runtime_objects "${object}")
endforeach()

foreach(name IN LISTS units)
    set(source "${source_dir}/${name}.cpp")
    if(NOT EXISTS "${source}")
        message(FATAL_ERROR "source ${source} does not exist")
    endif()
    set(object "${work}/${name}.o")
    file(REMOVE "${object}")
    execute_process(
        COMMAND "${KRC}" -c --far-calls --target=kr232 ${level_args}
                "${source}" -o "${object}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE errors)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "krc failed for ${name}.cpp (${result}):\n${output}${errors}")
    endif()
    list(APPEND objects "${object}")
endforeach()

# crt0 must come first: it is the image's entry. Base 0x200 leaves the reset
# word and the vector table alone, which is what the kernel image expects.
list(REMOVE_ITEM runtime_objects "${work}/runtime/crt0.o")
set(run_image "${work}/stng.kr232")
execute_process(
    COMMAND "${KRLD}" --entry=_start --base=0x200
            "${work}/runtime/crt0.o" ${runtime_objects} ${objects}
            -o "${run_image}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE output
    ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "krld failed (${result}):\n${output}${errors}")
endif()
message(STATUS "stng: wrote ${run_image}")

if(NOT DEFINED VM OR VM STREQUAL "")
    return()
endif()
if(NOT DEFINED INPUT_FILE OR INPUT_FILE STREQUAL "")
    message(STATUS "stng: no INPUT_FILE, so the image was not run")
    return()
endif()

if(NOT DEFINED MAX_STEPS OR MAX_STEPS STREQUAL "")
    set(MAX_STEPS 200000000)
endif()
execute_process(
    COMMAND "${VM}" vm "${run_image}" --max-steps "${MAX_STEPS}" --console
            --display=null
    INPUT_FILE "${INPUT_FILE}"
    RESULT_VARIABLE run_result
    OUTPUT_VARIABLE run_output
    ERROR_VARIABLE run_errors)
message(STATUS "stng: VM exited ${run_result}")
if(NOT run_result EQUAL 0)
    message(FATAL_ERROR "stng exited ${run_result}\n${run_output}${run_errors}")
endif()
