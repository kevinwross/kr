# Archive-input coverage for --gc-sections on KR216. `krld` links every member
# of an `ar` archive, so a no-GC link of an archive carrying an unused member
# includes it; the GC link must drop that member's sections and keep the used
# member. Both images are run, and the maps prove which member survived: the
# no-GC map names the unused symbol (positive control for the archive reader)
# and the GC map does not.
#
# Required: KRC, KRLD, VM, RUNTIME, MAKE_ARCHIVE, MAIN, USED, UNUSED, WORK,
#           EXPECT_EXIT, EXPECT_USED_SYMBOL, EXPECT_UNUSED_SYMBOL
cmake_minimum_required(VERSION 3.25)

foreach(required KRC KRLD VM RUNTIME MAKE_ARCHIVE MAIN USED UNUSED WORK
                 EXPECT_EXIT EXPECT_USED_SYMBOL EXPECT_UNUSED_SYMBOL)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
foreach(tool KRC KRLD VM MAKE_ARCHIVE)
    if(NOT EXISTS "${${tool}}")
        message(FATAL_ERROR "${tool} not found: ${${tool}}")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")

function(kr216_compile source output)
    execute_process(
        COMMAND "${KRC}" -c --target=kr216 "${source}" -o "${output}"
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "compiling ${source} failed:\n${out}${err}")
    endif()
endfunction()

set(runtime_objects)
foreach(name crt0.s syscalls.s eh.s libc.c display.c)
    kr216_compile("${RUNTIME}/${name}" "${WORK}/${name}.kro")
    list(APPEND runtime_objects "${WORK}/${name}.kro")
endforeach()
kr216_compile("${MAIN}" "${WORK}/main.kro")
kr216_compile("${USED}" "${WORK}/used.kro")
kr216_compile("${UNUSED}" "${WORK}/unused.kro")

execute_process(
    COMMAND "${MAKE_ARCHIVE}" "${WORK}/libgc.a" "${WORK}/used.kro" "${WORK}/unused.kro"
    RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "building the archive failed:\n${out}${err}")
endif()

function(link_image image map)
    set(args --entry=_start ${runtime_objects} "${WORK}/main.kro" "${WORK}/libgc.a")
    if(ARGC GREATER 2)
        list(APPEND args --gc-sections)
    endif()
    list(APPEND args "--map=${map}" -o "${image}")
    execute_process(
        COMMAND "${KRLD}" ${args}
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "linking ${image} failed:\n${out}${err}")
    endif()
    if(NOT EXISTS "${image}")
        message(FATAL_ERROR "krld reported success but wrote no ${image}")
    endif()
endfunction()

link_image("${WORK}/nogc.kr216" "${WORK}/nogc.map")
link_image("${WORK}/gc.kr216" "${WORK}/gc.map" --gc-sections)

foreach(image nogc gc)
    execute_process(
        COMMAND "${VM}" vm "${WORK}/${image}.kr216" --display null --max-steps 10000000
        RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT result EQUAL EXPECT_EXIT)
        message(FATAL_ERROR "expected exit ${EXPECT_EXIT} from ${image}, got ${result}\n${out}${err}")
    endif()
endforeach()

file(READ "${WORK}/nogc.map" nogc_map)
file(READ "${WORK}/gc.map" gc_map)
foreach(symbol EXPECT_USED_SYMBOL EXPECT_UNUSED_SYMBOL)
    string(FIND "${nogc_map}" "${${symbol}}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR
            "the no-GC map does not name '${${symbol}}', so the archive input is "
            "not being linked eagerly:\n${nogc_map}")
    endif()
endforeach()
string(FIND "${gc_map}" "${EXPECT_USED_SYMBOL}" used)
if(used EQUAL -1)
    message(FATAL_ERROR
        "the GC map does not name the used archive symbol '${EXPECT_USED_SYMBOL}':\n${gc_map}")
endif()
string(FIND "${gc_map}" "${EXPECT_UNUSED_SYMBOL}" unused)
if(NOT unused EQUAL -1)
    message(FATAL_ERROR
        "the GC map still names the unused archive symbol '${EXPECT_UNUSED_SYMBOL}':\n${gc_map}")
endif()

file(SIZE "${WORK}/nogc.kr216" nogc_size)
file(SIZE "${WORK}/gc.kr216" gc_size)
if(NOT gc_size LESS nogc_size)
    message(FATAL_ERROR
        "the GC archive image (${gc_size} B) is not smaller than the no-GC one "
        "(${nogc_size} B)")
endif()

message(STATUS
    "archive input: no-GC ${nogc_size} B names ${EXPECT_UNUSED_SYMBOL}; GC ${gc_size} B "
    "drops it and both images exit ${EXPECT_EXIT}")
