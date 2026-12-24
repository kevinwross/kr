if(NOT DEFINED KRC OR NOT DEFINED KRLD OR NOT DEFINED SOURCE OR
   NOT DEFINED RUNTIME OR NOT DEFINED OUTPUT)
    message(FATAL_ERROR "LinkRuntime.cmake requires KRC, KRLD, SOURCE, RUNTIME, OUTPUT")
endif()

set(object "${OUTPUT}.kro")
# Optional: LEVEL is a compiler flag such as `-O1`, applied to the program and,
# unless LIBC_LEVEL overrides it, to the runtime source. LIBC_LEVEL lets the
# program and the runtime be built at different levels.
set(level_args)
if(DEFINED LEVEL AND NOT LEVEL STREQUAL "")
    list(APPEND level_args "${LEVEL}")
endif()
# Optional: LIBC_LEVEL overrides LEVEL for the runtime source, so a program can
# be built at one level against a runtime built at another. When LIBC names a
# prebuilt .kro no runtime compile happens and this has no effect.
set(libc_level_args ${level_args})
if(DEFINED LIBC_LEVEL AND NOT LIBC_LEVEL STREQUAL "")
    set(libc_level_args "${LIBC_LEVEL}")
endif()
# Optional: TARGET selects the target recipe: `kr32` (the default for the
# historical callers) or `kr216`. When TARGET is omitted, a runtime or libc path
# under a kr216 runtime selects kr216; everything else keeps the kr32 recipe.
#
# KR232 is deliberately not a LinkRuntime target. Its normal link has a package
# directory plus a runtime-dependent fallback (packages only, then fileio_full,
# then libc_full with far-call packages); that retry contract belongs to
# BuildAndRunKr232, BuildAndRunStartrekng, and the debugger's build chains.
# Folding it into this single-recipe helper would link all packages and the full
# runtime unconditionally and lose the fileio-first/narrow-first savings.
set(link_target "kr32")
if(DEFINED TARGET AND NOT "${TARGET}" STREQUAL "")
    set(link_target "${TARGET}")
elseif("${RUNTIME}" MATCHES "(^|[/\\\\])kr216([/\\\\]|$)" OR
       "${LIBC}" MATCHES "(^|[/\\\\])kr216([/\\\\]|$)")
    set(link_target "kr216")
endif()
if(NOT link_target STREQUAL "kr32" AND NOT link_target STREQUAL "kr216")
    message(FATAL_ERROR
            "LinkRuntime.cmake supports TARGET kr32 or kr216, not '${link_target}'; "
            "KR232 links use BuildAndRunKr232, BuildAndRunStartrekng, or the debugger build chains")
endif()
set(target_args)
if(link_target STREQUAL "kr216")
    set(target_args --target=kr216)
endif()
# Optional: GC_SECTIONS passes --gc-sections to the link. It defaults ON for
# kr216, whose runtime is per-function sections, and OFF for kr32, whose image
# stays what the historical recipe produced. An explicit ON or OFF overrides the
# target default; `-DGC_SECTIONS=OFF` is the no-GC control.
if(NOT DEFINED GC_SECTIONS)
    if(link_target STREQUAL "kr216")
        set(GC_SECTIONS ON)
    else()
        set(GC_SECTIONS OFF)
    endif()
endif()
set(gc_args)
if(GC_SECTIONS)
    set(gc_args --gc-sections)
endif()
# Optional: REMAP_ARGS is a list of recorded-path options (ADR 0020) --
# `--source-root=...` and repeatable `--root-map=FROM=TO` -- applied to every
# `krc` invocation and to the `krld` link. With it the image records portable
# paths and is byte-identical across hosts that build the same sources under
# different absolute roots. Empty leaves the historical command line unchanged.
set(remap_args)
if(DEFINED REMAP_ARGS AND NOT REMAP_ARGS STREQUAL "")
    set(remap_args ${REMAP_ARGS})
endif()
# Optional: MAP names the link map; EXPECT_MAP and REJECT_MAP are literal
# substrings the map must and must not contain. A row asserting a section was
# collected names the section there (for example REJECT_MAP=.text.rand under GC,
# EXPECT_MAP=.text.rand without it; a bare function name can match a data
# symbol such as `random_state`). When only EXPECT_MAP or REJECT_MAP is given,
# the map is written beside the image; a stale map is removed first so it cannot
# satisfy the check.
set(map_path "")
if(DEFINED MAP AND NOT MAP STREQUAL "")
    set(map_path "${MAP}")
elseif((DEFINED EXPECT_MAP AND NOT EXPECT_MAP STREQUAL "") OR
       (DEFINED REJECT_MAP AND NOT REJECT_MAP STREQUAL ""))
    set(map_path "${OUTPUT}.map")
endif()
set(map_args)
if(NOT map_path STREQUAL "")
    list(APPEND map_args "--map=${map_path}")
    file(REMOVE "${map_path}")
endif()
file(REMOVE "${object}" "${OUTPUT}")
execute_process(COMMAND "${KRC}" -c ${target_args} ${level_args} ${remap_args} "${SOURCE}" -o "${object}"
                RESULT_VARIABLE compile_result)
if(NOT compile_result EQUAL 0)
    message(FATAL_ERROR "krc -c failed with ${compile_result}")
endif()
set(program_objects "${object}")
# Optional: EXTRA_SOURCES are additional translation units linked with SOURCE.
if(DEFINED EXTRA_SOURCES AND NOT EXTRA_SOURCES STREQUAL "")
    set(extra_index 0)
    foreach(extra_source IN LISTS EXTRA_SOURCES)
        set(extra_object "${OUTPUT}.${extra_index}.kro")
        file(REMOVE "${extra_object}")
        execute_process(COMMAND "${KRC}" -c ${target_args} ${level_args} ${remap_args} "${extra_source}"
                                -o "${extra_object}"
                        RESULT_VARIABLE extra_result)
        if(NOT extra_result EQUAL 0)
            message(FATAL_ERROR "krc -c extra source failed with ${extra_result}")
        endif()
        list(APPEND program_objects "${extra_object}")
        math(EXPR extra_index "${extra_index} + 1")
    endforeach()
endif()
set(extra_objects)
set(link_objects)
if(link_target STREQUAL "kr216")
    # The kr216 runtime is compiled from its sources like the compiler test
    # recipe: RUNTIME names the runtime directory or its crt0.s. LIBC replaces
    # libc.c when given (a source or a prebuilt .kro); the standard formatter
    # comes from printf_standard.c; IO is not implied.
    if(IS_DIRECTORY "${RUNTIME}")
        set(kr216_runtime_dir "${RUNTIME}")
    else()
        get_filename_component(kr216_runtime_dir "${RUNTIME}" DIRECTORY)
    endif()
    foreach(name IN ITEMS crt0.s syscalls.s eh.s display.c printf_standard.c)
        set(runtime_object "${OUTPUT}.runtime.${name}.kro")
        file(REMOVE "${runtime_object}")
        execute_process(COMMAND "${KRC}" -c ${target_args} ${level_args} ${remap_args}
                                "${kr216_runtime_dir}/${name}" -o "${runtime_object}"
                        RESULT_VARIABLE runtime_result)
        if(NOT runtime_result EQUAL 0)
            message(FATAL_ERROR "krc -c runtime ${name} failed with ${runtime_result}")
        endif()
        list(APPEND extra_objects "${runtime_object}")
    endforeach()
    if(DEFINED LIBC AND NOT LIBC STREQUAL "")
        if(LIBC MATCHES "\\.kro$")
            set(libc_object "${LIBC}")
        else()
            set(libc_object "${OUTPUT}.libc.kro")
            file(REMOVE "${libc_object}")
            execute_process(COMMAND "${KRC}" -c ${target_args} ${libc_level_args} ${remap_args}
                                    "${LIBC}" -o "${libc_object}"
                            RESULT_VARIABLE libc_result)
            if(NOT libc_result EQUAL 0)
                message(FATAL_ERROR "krc -c runtime libc failed with ${libc_result}")
            endif()
        endif()
        list(APPEND extra_objects "${libc_object}")
    else()
        set(libc_object "${OUTPUT}.libc.kro")
        file(REMOVE "${libc_object}")
        execute_process(COMMAND "${KRC}" -c ${target_args} ${libc_level_args} ${remap_args}
                                "${kr216_runtime_dir}/libc.c" -o "${libc_object}"
                        RESULT_VARIABLE libc_result)
        if(NOT libc_result EQUAL 0)
            message(FATAL_ERROR "krc -c runtime libc failed with ${libc_result}")
        endif()
        list(APPEND extra_objects "${libc_object}")
    endif()
    if(DEFINED IO AND NOT IO STREQUAL "")
        list(APPEND extra_objects "${IO}")
    endif()
    set(link_objects ${program_objects} ${extra_objects})
else()
    if(DEFINED LIBC AND NOT LIBC STREQUAL "")
        if(LIBC MATCHES "\\.kro$")
            set(libc_object "${LIBC}")
        else()
            set(libc_object "${OUTPUT}.libc.kro")
            file(REMOVE "${libc_object}")
            execute_process(COMMAND "${KRC}" -c ${target_args} ${libc_level_args} ${remap_args} "${LIBC}"
                                    -o "${libc_object}"
                            RESULT_VARIABLE libc_result)
            if(NOT libc_result EQUAL 0)
                message(FATAL_ERROR "krc -c runtime libc failed with ${libc_result}")
            endif()
        endif()
        list(APPEND extra_objects "${libc_object}")
        if(NOT DEFINED IO OR IO STREQUAL "")
            get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
            set(IO "${root}/targets/kr32/runtime/fileio.s")
        endif()
    endif()
    if(DEFINED IO AND NOT IO STREQUAL "")
        list(APPEND extra_objects "${IO}")
    endif()
    # The exception runtime is self-contained assembly (ADR 0026): linking it into
    # an image that never throws costs a few hundred bytes and keeps the link
    # recipe uniform.
    get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
    if(EXISTS "${root}/targets/kr32/runtime/eh.s")
        list(APPEND extra_objects "${root}/targets/kr32/runtime/eh.s")
    endif()
    # The common display device (docs/display-abi.md): a guest that calls display_*
    # links the staged display object and its SYS 60 trampoline, the same way it links
    # the C runtime. Older staged runtimes carry neither file, so the check keeps an
    # install from a previous release linkable.
    get_filename_component(runtime_dir "${RUNTIME}" DIRECTORY)
    foreach(display_file IN ITEMS display.kro display_call.s)
        if(EXISTS "${runtime_dir}/${display_file}")
            list(APPEND extra_objects "${runtime_dir}/${display_file}")
        endif()
    endforeach()
    set(link_objects ${program_objects} ${extra_objects} "${RUNTIME}")
endif()
get_filename_component(root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
execute_process(COMMAND "${KRLD}" ${link_objects}
                        "--source-root=${root}" ${remap_args} ${gc_args} ${map_args}
                        -o "${OUTPUT}"
                RESULT_VARIABLE link_result)
if(NOT link_result EQUAL 0)
    message(FATAL_ERROR "krld failed with ${link_result}")
endif()
if(NOT EXISTS "${OUTPUT}")
    message(FATAL_ERROR "krld did not create ${OUTPUT}")
endif()
file(SIZE "${OUTPUT}" output_size)
if(output_size LESS 64)
    message(FATAL_ERROR "linked image is too small")
endif()
if(NOT map_path STREQUAL "")
    if(NOT EXISTS "${map_path}")
        message(FATAL_ERROR "expected a link map at ${map_path}")
    endif()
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
