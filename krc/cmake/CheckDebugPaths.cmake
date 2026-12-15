if(NOT DEFINED KRC OR NOT DEFINED KRLD OR NOT DEFINED SOURCE OR
   NOT DEFINED LIBC OR NOT DEFINED IO OR NOT DEFINED CRT0 OR
   NOT DEFINED ROOT OR NOT DEFINED OUTPUT)
    message(FATAL_ERROR
            "CheckDebugPaths.cmake requires KRC, KRLD, SOURCE, LIBC, IO, CRT0, ROOT, OUTPUT")
endif()

set(object "${OUTPUT}.o.kro")
file(REMOVE "${object}" "${OUTPUT}")

# Optional: REMAP_ARGS is a list of recorded-path options (ADR 0020) applied to
# the fixture compile and the link, so this row can also pin the sysroot mapping
# (`--root-map=FROM=TO`) the build uses. Empty leaves the command line unchanged.
set(remap_args)
if(DEFINED REMAP_ARGS AND NOT REMAP_ARGS STREQUAL "")
    set(remap_args ${REMAP_ARGS})
endif()

execute_process(COMMAND "${KRC}" -c ${remap_args} "${SOURCE}" -o "${object}"
                RESULT_VARIABLE compile_result)
if(NOT compile_result EQUAL 0)
    message(FATAL_ERROR "krc failed to compile the debug-path fixture")
endif()

get_filename_component(source_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(exception_runtime "${source_root}/targets/kr32/runtime/eh.s")
# KR32 stdio getchar reads the common display line editor; link its object and
# SYS 60 trampoline from the runtime directory beside libkrcrt.
get_filename_component(runtime_dir "${LIBC}" DIRECTORY)
set(display_objects)
foreach(display_file IN ITEMS display.kro display_call.s)
    if(EXISTS "${runtime_dir}/${display_file}")
        list(APPEND display_objects "${runtime_dir}/${display_file}")
    endif()
endforeach()
execute_process(COMMAND "${KRLD}" "${object}" "${LIBC}" "${IO}"
                        ${display_objects} "${exception_runtime}" "${CRT0}"
                        "--source-root=${ROOT}" ${remap_args} -o "${OUTPUT}"
                RESULT_VARIABLE link_result)
if(NOT link_result EQUAL 0)
    message(FATAL_ERROR "krld failed to link the debug-path fixture")
endif()

execute_process(COMMAND "${KRC}" --dump-symbols "${OUTPUT}"
                RESULT_VARIABLE dump_result
                OUTPUT_VARIABLE dump
                ERROR_VARIABLE dump_error)
if(NOT dump_result EQUAL 0)
    message(FATAL_ERROR "krc --dump-symbols failed: ${dump_error}")
endif()

string(FIND "${dump}" "${ROOT}" root_position)
if(NOT root_position EQUAL -1)
    message(FATAL_ERROR "KDBG retained the source root: ${dump}")
endif()

string(FIND "${dump}" "tests/fixtures/c/hello.c" relative_position)
if(relative_position EQUAL -1)
    message(FATAL_ERROR "KDBG did not record the relative source path: ${dump}")
endif()
