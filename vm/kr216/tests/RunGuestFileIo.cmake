# Builds and runs the kr216 guest file-API row (gaps.md G-021).
#
# The guest calls the <unistd.h> wrappers, so this builds the runtime exactly as
# BuildGuestProgram.cmake does: the C library calls the display wrappers and the SYS
# trampolines, so every runtime source is linked whether or not the fixture displays
# anything. The VM then runs the image under a temporary --fs-root -- the point of the
# row is that the wrappers reach the sandboxed host filesystem, so the host side checks
# the file the guest wrote as well as the guest's own assertions (exit status, display
# text).
#
# Required: KRC, KRLD, EMU, SOURCE_ROOT, SOURCE, WORK, EXPECT_EXIT
# Optional: EXPECT_DISPLAY (a literal substring of the dumped display text),
#           EXPECT_SYMBOLS, REJECT_SYMBOLS (substrings of `krc --dump-symbols`),
#           GC_SECTIONS (link with --gc-sections; ON by default on KR216; pass
#           OFF for the explicit no-GC control)

foreach(required KRC KRLD EMU SOURCE_ROOT SOURCE WORK EXPECT_EXIT)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
foreach(tool KRC KRLD EMU)
    if(NOT EXISTS "${${tool}}")
        message(FATAL_ERROR "${tool} not found: ${${tool}}")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(runtime "${SOURCE_ROOT}/../../krc/targets/kr216/runtime")

function(compile_object source output)
    execute_process(
        COMMAND "${KRC}" -c --target=kr216 "${source}" -o "${output}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output_text ERROR_VARIABLE error_text)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "krc failed for ${source} (${result}):\n${output_text}${error_text}")
    endif()
endfunction()

set(objects)
foreach(name crt0.s syscalls.s eh.s libc.c display.c printf_standard.c)
    compile_object("${runtime}/${name}" "${WORK}/${name}.kro")
    list(APPEND objects "${WORK}/${name}.kro")
endforeach()
compile_object("${SOURCE}" "${WORK}/program.kro")
list(APPEND objects "${WORK}/program.kro")

if(NOT DEFINED GC_SECTIONS)
    set(GC_SECTIONS ON)
endif()
set(link_args)
if(GC_SECTIONS)
    list(APPEND link_args --gc-sections)
endif()

set(image "${WORK}/program.kr216")
execute_process(
    COMMAND "${KRLD}" ${objects} ${link_args} -o "${image}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output_text ERROR_VARIABLE error_text)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "krld failed (${result}):\n${output_text}${error_text}")
endif()

# Optional symbol assertions prove the default link drops unused runtime code
# and GC_SECTIONS=OFF keeps the full runtime, as the other guest rows do.
if((DEFINED EXPECT_SYMBOLS AND NOT EXPECT_SYMBOLS STREQUAL "") OR
   (DEFINED REJECT_SYMBOLS AND NOT REJECT_SYMBOLS STREQUAL ""))
    execute_process(
        COMMAND "${KRC}" --dump-symbols "${image}"
        OUTPUT_VARIABLE symbols ERROR_VARIABLE symbols_error
        RESULT_VARIABLE symbols_result)
    if(NOT symbols_result EQUAL 0)
        message(FATAL_ERROR "krc --dump-symbols failed (${symbols_result}):\n${symbols_error}")
    endif()
    foreach(expected IN LISTS EXPECT_SYMBOLS)
        string(FIND "${symbols}" "${expected}" position)
        if(position EQUAL -1)
            message(FATAL_ERROR
                "expected symbol text '${expected}' missing from ${image}:\n${symbols}")
        endif()
    endforeach()
    foreach(unexpected IN LISTS REJECT_SYMBOLS)
        string(FIND "${symbols}" "${unexpected}" position)
        if(NOT position EQUAL -1)
            message(FATAL_ERROR
                "unexpected symbol text '${unexpected}' present in ${image}:\n${symbols}")
        endif()
    endforeach()
endif()

# The sandbox root is recreated for every run so a file left by an earlier run cannot
# satisfy the host-side check. It stays under WORK, so parallel rows cannot collide.
set(fs_root "${WORK}/fs-root")
file(REMOVE_RECURSE "${fs_root}")
file(MAKE_DIRECTORY "${fs_root}")

execute_process(
    COMMAND "${EMU}" vm --max-steps 1000000 --display null --dump display
            --fs-root "${fs_root}" "${image}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
string(REPLACE "\r\n" "\n" output "${output}")
if(NOT result EQUAL EXPECT_EXIT)
    message(FATAL_ERROR "expected exit ${EXPECT_EXIT}, got ${result}\n${output}${error}")
endif()
if(DEFINED EXPECT_DISPLAY AND NOT EXPECT_DISPLAY STREQUAL "")
    string(FIND "${output}" "${EXPECT_DISPLAY}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "expected display text '${EXPECT_DISPLAY}', got:\n${output}")
    endif()
endif()

# The write wrapper must have reached the host file, and --fs-root must be the root it
# was confined to. A run that ignored the option would leave this path missing.
set(written "${fs_root}/guest-file-io.txt")
if(NOT EXISTS "${written}")
    message(FATAL_ERROR
        "the guest did not write ${written}; run output:\n${output}${error}")
endif()
file(READ "${written}" contents)
if(NOT contents STREQUAL "hello")
    message(FATAL_ERROR "expected ${written} to hold 'hello', got '${contents}'")
endif()
message(STATUS "the guest file API row wrote and read guest-file-io.txt under the sandbox root")
