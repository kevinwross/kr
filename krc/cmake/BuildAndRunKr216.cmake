# Builds a kr216 program from a C or C++ fixture and the target runtime, then
# runs it under the sibling emulator and checks the guest's exit status.
#
# The pipeline is the one LinkKr216Display.cmake uses for a link-only row: krc -c
# for every runtime source and the program, krld --entry=_start to link, and the
# emulator to run. The runtime set is fixed because the C library calls the display
# wrappers and the C wrappers call the SYS trampolines, so the link needs crt0,
# syscalls, eh, libc, display and the selected printf source whether or not the
# fixture itself displays anything.
#
# Required: KRC, KRLD, VM, SOURCE, WORK, EXPECT_EXIT
# Optional: RUNTIME (directory; defaults to the tree's targets/kr216/runtime),
#           INCLUDE (include directory added to the program compile),
#           PRINTF_VARIANT (standard, the default full formatter; or minimal,
#           the %d/%i/%u/%x/%X/%s/%c/%% subset),
#           EXTRA (further sources compiled and linked),
#           GC_SECTIONS (link with --gc-sections; ON by default on KR216; pass
#           OFF for the explicit no-GC control),
#           MAP (link map path), EXPECT_MAP / REJECT_MAP (literals the map must
#           contain / must not contain; a map is written when either is set),
#           INPUT_FILE (display input file; passed as --display-inputfile),
#           EXPECT_TRANSCRIPT (a list of substrings the guest's console/display
#           output must contain; adds --dump display),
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
set(printf_variant "standard")
if(DEFINED PRINTF_VARIANT AND NOT PRINTF_VARIANT STREQUAL "")
    set(printf_variant "${PRINTF_VARIANT}")
endif()
if(printf_variant STREQUAL "standard")
    set(printf_source "printf_standard.c")
elseif(printf_variant STREQUAL "minimal")
    set(printf_source "printf_minimal.c")
else()
    message(FATAL_ERROR
        "PRINTF_VARIANT must be 'standard' or 'minimal', got '${printf_variant}'")
endif()
kr216_compile("${RUNTIME}/${printf_source}" "${WORK}/${printf_source}.kro")
list(APPEND objects "${WORK}/${printf_source}.kro")
kr216_compile("${SOURCE}" "${WORK}/program.kro")
list(APPEND objects "${WORK}/program.kro")

if(DEFINED EXTRA AND NOT EXTRA STREQUAL "")
    foreach(extra IN LISTS EXTRA)
        get_filename_component(extra_name "${extra}" NAME_WE)
        kr216_compile("${extra}" "${WORK}/${extra_name}.kro")
        list(APPEND objects "${WORK}/${extra_name}.kro")
    endforeach()
endif()

# KR216 links its runtime as per-function sections, so GC is the normal recipe:
# only what the program reaches is loaded. `GC_SECTIONS=OFF` is the explicit
# opt-out, used by the no-GC control rows.
if(NOT DEFINED GC_SECTIONS)
    set(GC_SECTIONS ON)
endif()
set(link_args)
if(GC_SECTIONS)
    list(APPEND link_args --gc-sections)
endif()
set(map_path "")
if(DEFINED MAP AND NOT MAP STREQUAL "")
    set(map_path "${MAP}")
endif()
if((DEFINED EXPECT_MAP AND NOT EXPECT_MAP STREQUAL "") OR
   (DEFINED REJECT_MAP AND NOT REJECT_MAP STREQUAL ""))
    if(map_path STREQUAL "")
        set(map_path "${WORK}/program.map")
    endif()
endif()
if(NOT map_path STREQUAL "")
    list(APPEND link_args "--map=${map_path}")
endif()

set(image "${WORK}/program.kr216")
execute_process(
    COMMAND "${KRLD}" --entry=_start ${objects} ${link_args} -o "${image}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output_text ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "krld failed (${result}):\n${output_text}${error_text}")
endif()
if(NOT EXISTS "${image}")
    message(FATAL_ERROR "krld reported success but wrote no image at ${image}")
endif()
if(NOT map_path STREQUAL "")
    file(READ "${map_path}" map_text)
    foreach(expected IN LISTS EXPECT_MAP)
        string(FIND "${map_text}" "${expected}" found)
        if(found LESS 0)
            message(FATAL_ERROR
                "expected the link map to name '${expected}':\n${map_text}")
        endif()
    endforeach()
    foreach(rejected IN LISTS REJECT_MAP)
        string(FIND "${map_text}" "${rejected}" found)
        if(found GREATER_EQUAL 0)
            message(FATAL_ERROR
                "expected the link map not to name '${rejected}':\n${map_text}")
        endif()
    endforeach()
endif()

set(step_limit 10000000)
if(DEFINED MAX_STEPS AND NOT MAX_STEPS STREQUAL "")
    set(step_limit "${MAX_STEPS}")
endif()

# The guest's console bytes reach the host only through --dump display, so a row
# that asserts a transcript asks for it and one that does not leaves the run's
# output unchanged.
set(run_args)
if(DEFINED INPUT_FILE AND NOT INPUT_FILE STREQUAL "")
    list(APPEND run_args --display-inputfile "${INPUT_FILE}")
endif()
if(DEFINED EXPECT_TRANSCRIPT AND NOT EXPECT_TRANSCRIPT STREQUAL "")
    list(APPEND run_args --dump display)
endif()

execute_process(
    COMMAND "${VM}" vm "${image}" --display null --max-steps ${step_limit} ${run_args}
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
