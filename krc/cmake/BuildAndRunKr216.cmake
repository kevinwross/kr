# Builds a kr216 program from a C or C++ fixture and the target runtime, then
# runs it under the sibling emulator and checks the guest's exit status.
#
# The pipeline is the one LinkKr216Display.cmake uses for a link-only row: krc -c
# for every runtime source and the program, krld --entry=_start to link, and the
# emulator to run. The runtime set is fixed because the C library calls the display
# wrappers and the C wrappers call the SYS trampolines, so the link needs all five
# files whether or not the fixture itself displays anything.
#
# Required: KRC, KRLD, VM, SOURCE, WORK, EXPECT_EXIT
# Optional: RUNTIME (directory; defaults to the tree's targets/kr216/runtime),
#           INCLUDE (include directory added to the program compile),
#           EXTRA (further sources compiled and linked),
#           EXPECT_TRANSCRIPT (a list of substrings the guest's console/display
#           output must contain; adds --display-dump),
#           MAX_STEPS (default 10000000, the emulator's own default)

foreach(required KRC KRLD VM SOURCE WORK EXPECT_EXIT RUNTIME)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
foreach(tool KRC KRLD VM)
    if(NOT EXISTS "${${tool}}")
        message(FATAL_ERROR "${tool} not found: ${${tool}}")
    endif()
endforeach()
if(NOT IS_DIRECTORY "${RUNTIME}")
    message(FATAL_ERROR "runtime directory not found: ${RUNTIME}")
endif()

file(MAKE_DIRECTORY "${WORK}")

set(include_args)
if(DEFINED INCLUDE AND NOT INCLUDE STREQUAL "")
    set(include_args -I "${INCLUDE}")
endif()

function(kr216_compile source output)
    execute_process(
        COMMAND "${KRC}" -c --target=kr216 ${include_args} "${source}" -o "${output}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output_text ERROR_VARIABLE error_text)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "compiling ${source} failed (${result}):\n${output_text}${error_text}")
    endif()
endfunction()

set(objects)
foreach(name crt0.s syscalls.s eh.s libc.c display.c)
    kr216_compile("${RUNTIME}/${name}" "${WORK}/${name}.kro")
    list(APPEND objects "${WORK}/${name}.kro")
endforeach()
kr216_compile("${SOURCE}" "${WORK}/program.kro")
list(APPEND objects "${WORK}/program.kro")

if(DEFINED EXTRA AND NOT EXTRA STREQUAL "")
    foreach(extra IN LISTS EXTRA)
        get_filename_component(extra_name "${extra}" NAME_WE)
        kr216_compile("${extra}" "${WORK}/${extra_name}.kro")
        list(APPEND objects "${WORK}/${extra_name}.kro")
    endforeach()
endif()

set(image "${WORK}/program.kr216")
execute_process(
    COMMAND "${KRLD}" --entry=_start ${objects} -o "${image}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output_text ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "krld failed (${result}):\n${output_text}${error_text}")
endif()
if(NOT EXISTS "${image}")
    message(FATAL_ERROR "krld reported success but wrote no image at ${image}")
endif()

set(step_limit 10000000)
if(DEFINED MAX_STEPS AND NOT MAX_STEPS STREQUAL "")
    set(step_limit "${MAX_STEPS}")
endif()

# The guest's console bytes reach the host only through --display-dump, so a row
# that asserts a transcript asks for it and one that does not leaves the run's
# output unchanged.
set(run_args)
if(DEFINED EXPECT_TRANSCRIPT AND NOT EXPECT_TRANSCRIPT STREQUAL "")
    list(APPEND run_args --display-dump)
endif()

execute_process(
    COMMAND "${VM}" "${image}" --display=null --max-instructions ${step_limit} ${run_args}
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL EXPECT_EXIT)
    message(FATAL_ERROR
        "expected exit ${EXPECT_EXIT}, got ${result}\n${output}${error}")
endif()
if(DEFINED EXPECT_TRANSCRIPT AND NOT EXPECT_TRANSCRIPT STREQUAL "")
    foreach(expected IN LISTS EXPECT_TRANSCRIPT)
        # A literal substring, not a regex: the asserted text holds `+` and `.`,
        # which a regex would read as operators.
        string(FIND "${output}" "${expected}" found)
        if(found LESS 0)
            message(FATAL_ERROR
                "expected transcript containing '${expected}', got:\n${output}${error}")
        endif()
    endforeach()
endif()
message(STATUS "the program exited ${result} as expected")
