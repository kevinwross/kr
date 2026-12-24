# Archive/GC-input coverage for KR216. `krld` links every member of an `ar`
# archive, so a no-GC link of an archive carrying an unused member includes it;
# the GC link must drop that member's sections and keep the used member. Both
# images are run, and the maps prove which member survived: the no-GC map names
# the unused symbol (positive control for the archive reader) and the GC map
# does not. MODE=image runs the same cases through `krc image`, which shares the
# linker and must accept archives and --gc-sections identically; the non-archive
# pair proves section GC drops an unreferenced object without an archive.
#
# Required: KRC, KRLD, VM, RUNTIME, MAKE_ARCHIVE, MAIN, USED, UNUSED, WORK,
#           EXPECT_EXIT, EXPECT_USED_SYMBOL, EXPECT_UNUSED_SYMBOL
# Optional: MODE (krld, the default, or image); WHOLE_ARCHIVE (ON passes
#           --whole-archive to both tools; archives are already eager, so the
#           image and symbol behaviour must be unchanged)
cmake_minimum_required(VERSION 3.25)

if(NOT DEFINED MODE OR MODE STREQUAL "")
    set(MODE krld)
endif()
if(NOT MODE STREQUAL "krld" AND NOT MODE STREQUAL "image")
    message(FATAL_ERROR "MODE must be krld or image, not '${MODE}'")
endif()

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
foreach(name crt0.s syscalls.s eh.s libc.c display.c printf_standard.c)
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

function(link_image image map gc archive_input)
    set(args --entry=_start ${runtime_objects} "${WORK}/main.kro")
    if(archive_input)
        list(APPEND args "${WORK}/libgc.a")
    else()
        list(APPEND args "${WORK}/used.kro" "${WORK}/unused.kro")
    endif()
    if(gc)
        list(APPEND args --gc-sections)
    endif()
    if(DEFINED WHOLE_ARCHIVE AND WHOLE_ARCHIVE)
        list(APPEND args --whole-archive)
    endif()
    if(MODE STREQUAL "image")
        execute_process(
            COMMAND "${KRC}" image --target=kr216 ${args} "--map=${map}" -o "${image}"
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "krc image for ${image} failed:\n${out}${err}")
        endif()
        if(NOT EXISTS "${image}")
            message(FATAL_ERROR "krc image reported success but wrote no ${image}")
        endif()
        # `krc image` and `krld` share the linker; the same inputs must produce
        # the same image, otherwise the tooling surfaces have drifted.
        execute_process(
            COMMAND "${KRLD}" ${args} "--map=${map}.krld" -o "${image}.krld"
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "krld for ${image} failed:\n${out}${err}")
        endif()
        file(READ "${image}" image_bytes HEX)
        file(READ "${image}.krld" krld_bytes HEX)
        if(NOT image_bytes STREQUAL krld_bytes)
            message(FATAL_ERROR
                "krc image and krld disagree on ${image}; the shared linker contract is broken")
        endif()
        file(REMOVE "${image}.krld" "${map}.krld")
    else()
        execute_process(
            COMMAND "${KRLD}" ${args} "--map=${map}" -o "${image}"
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "linking ${image} failed:\n${out}${err}")
        endif()
        if(NOT EXISTS "${image}")
            message(FATAL_ERROR "krld reported success but wrote no ${image}")
        endif()
    endif()
endfunction()

function(check_pair label nogc_map_path gc_map_path)
    foreach(image nogc gc)
        execute_process(
            COMMAND "${VM}" vm "${WORK}/${image}.kr216" --display null --max-steps 10000000
            RESULT_VARIABLE result OUTPUT_VARIABLE out ERROR_VARIABLE err)
        if(NOT result EQUAL EXPECT_EXIT)
            message(FATAL_ERROR
                "expected exit ${EXPECT_EXIT} from ${image}, got ${result}\n${out}${err}")
        endif()
    endforeach()
    file(READ "${nogc_map_path}" nogc_map)
    file(READ "${gc_map_path}" gc_map)
    foreach(symbol EXPECT_USED_SYMBOL EXPECT_UNUSED_SYMBOL)
        string(FIND "${nogc_map}" "${${symbol}}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR
                "the ${label} no-GC map does not name '${${symbol}}':\n${nogc_map}")
        endif()
    endforeach()
    string(FIND "${gc_map}" "${EXPECT_USED_SYMBOL}" used)
    if(used EQUAL -1)
        message(FATAL_ERROR
            "the ${label} GC map does not name the used symbol '${EXPECT_USED_SYMBOL}':\n${gc_map}")
    endif()
    string(FIND "${gc_map}" "${EXPECT_UNUSED_SYMBOL}" unused)
    if(NOT unused EQUAL -1)
        message(FATAL_ERROR
            "the ${label} GC map still names the unused symbol '${EXPECT_UNUSED_SYMBOL}':\n${gc_map}")
    endif()
    file(SIZE "${WORK}/nogc.kr216" nogc_size)
    file(SIZE "${WORK}/gc.kr216" gc_size)
    if(NOT gc_size LESS nogc_size)
        message(FATAL_ERROR
            "the ${label} GC image (${gc_size} B) is not smaller than the no-GC one "
            "(${nogc_size} B)")
    endif()
    message(STATUS
        "${label} via ${MODE}: no-GC ${nogc_size} B names ${EXPECT_UNUSED_SYMBOL}; "
        "GC ${gc_size} B drops it and both images exit ${EXPECT_EXIT}")
endfunction()

# Archive input: eager without GC, unused member dropped with GC.
link_image("${WORK}/nogc.kr216" "${WORK}/nogc.map" OFF TRUE)
link_image("${WORK}/gc.kr216" "${WORK}/gc.map" ON TRUE)
check_pair("archive" "${WORK}/nogc.map" "${WORK}/gc.map")

# The same unreferenced object named directly, without an archive: GC drops its
# sections; without GC it stays. This proves --gc-sections itself for both
# front ends, independent of archive expansion.
link_image("${WORK}/nogc.kr216" "${WORK}/nogc.map" OFF FALSE)
link_image("${WORK}/gc.kr216" "${WORK}/gc.map" ON FALSE)
check_pair("objects" "${WORK}/nogc.map" "${WORK}/gc.map")
