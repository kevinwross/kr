# Builds a kr232 program from a C fixture and the runtime, then runs it.
#
# The pipeline is the one the milestone's checks name: `krc -c` for the runtime
# and for the program, `krld --entry=_start` to link them, and the emulator to run
# the result. Doing all three in one script keeps the test's evidence in one place
# rather than splitting it across tests whose order CTest does not guarantee.
#
# Required: KRC, KRLD, VM, CRT0, SOURCE, WORK, EXPECT_EXIT
#
# Optional: INCLUDE (include directory, e.g. the staged sysroot's kr232/include),
# LIBC (a C library source compiled in), EXTRA (further sources compiled in),
# EXTRA_FAR (further sources compiled WITH --far-calls, even when the rest of
# the link is near; eh.s is the historical case), PACKAGES (a directory of .kro package objects),
# FAR_PACKAGES (ON links the far-call package copies under
# PACKAGES/debug-runtime/far instead of the narrow packages; a full-runtime
# far-call image needs those, as the debugger/project fallback does, and a prefix
# without them fails with a message naming that directory),
# FAR_CALLS (emit wide calls), GC_SECTIONS (link with --gc-sections; ON by
# default on KR232; pass OFF for the explicit no-GC control), LINK_ONLY
# (stop after the link), MAP / EXPECT_MAP / REJECT_MAP (link map path and
# literals it must contain / must not contain), EXPECT_STATUS,
# EXPECT_TRANSCRIPT, EXPECT_FRAME, INPUT, MAX_STEPS, BLANK_IMAGE.

set(include_args)
if(DEFINED INCLUDE AND NOT INCLUDE STREQUAL "")
    set(include_args -I "${INCLUDE}")
endif()

# An object whose calls leave it cannot have them widened afterwards, so the
# compiler emits the wide form for every call when asked.
set(far_args)
if(DEFINED FAR_CALLS AND FAR_CALLS)
    set(far_args --far-calls)
endif()

# The work directory belongs to the caller and may now be a row's own: create it
# rather than assuming the shared test output directory already exists.
file(MAKE_DIRECTORY "${WORK}")

foreach(required KRC KRLD VM CRT0 SOURCE WORK)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

# The narrow packages and their far-call copies are one package directory. A
# full-runtime far-call image uses the far copies, exactly as the debugger and
# project fallback do; a prefix staged before those copies existed fails here
# with the directory named rather than overflowing a call in the link.
set(package_directory "${PACKAGES}")
if(DEFINED FAR_PACKAGES AND FAR_PACKAGES)
    if(NOT DEFINED PACKAGES OR PACKAGES STREQUAL "")
        message(FATAL_ERROR "FAR_PACKAGES=ON requires PACKAGES to name the kr232 package directory")
    endif()
    set(package_directory "${PACKAGES}/debug-runtime/far")
    if(NOT IS_DIRECTORY "${package_directory}")
        message(FATAL_ERROR
            "the toolchain prefix is missing the staged KR232 far-call packages at "
            "${package_directory}; refresh the toolchain prefix for the full-runtime fallback")
    endif()
endif()

execute_process(COMMAND "${KRC}" -c --target kr232 ${far_args} "${CRT0}"
                        -o "${WORK}/kr232_crt0.o"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "assembling crt0 failed: ${output}${error}")
endif()

execute_process(COMMAND "${KRC}" -c --target kr232 ${far_args} ${include_args} "${SOURCE}"
                        -o "${WORK}/kr232_program.o"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "compiling ${SOURCE} failed: ${output}${error}")
endif()

set(link_inputs "${WORK}/kr232_crt0.o" "${WORK}/kr232_program.o")
if(DEFINED PACKAGES AND NOT PACKAGES STREQUAL "")
    # The installed packages, as the prefix ships them: a program that includes
    # <kr232/cons.h> links these objects, exactly as the debugger's build chain
    # does. FAR_PACKAGES selects the wide copies for a full-runtime image.
    file(GLOB _package_objects "${package_directory}/*.kro")
    if(_package_objects STREQUAL "")
        if(DEFINED FAR_PACKAGES AND FAR_PACKAGES)
            message(FATAL_ERROR
                "the toolchain prefix has no far-call package objects in "
                "${package_directory}; refresh the toolchain prefix for the full-runtime fallback")
        endif()
        message(FATAL_ERROR "no package objects in ${package_directory}")
    endif()
    list(APPEND link_inputs ${_package_objects})
endif()
if(DEFINED LIBC AND NOT LIBC STREQUAL "")
    execute_process(COMMAND "${KRC}" -c --target kr232 ${far_args} ${include_args} "${LIBC}"
                            -o "${WORK}/kr232_libc.o"
                    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "compiling ${LIBC} failed: ${output}${error}")
    endif()
    list(APPEND link_inputs "${WORK}/kr232_libc.o")
endif()

if(DEFINED EXTRA AND NOT EXTRA STREQUAL "")
    # Further sources the program needs: the host layer of a C runtime, or an
    # object a fixture is built from.
    foreach(extra IN LISTS EXTRA)
        get_filename_component(extra_name "${extra}" NAME_WE)
        execute_process(COMMAND "${KRC}" -c --target kr232 ${far_args} ${include_args}
                                "${extra}" -o "${WORK}/${extra_name}.o"
                        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "compiling ${extra} failed: ${output}${error}")
        endif()
        list(APPEND link_inputs "${WORK}/${extra_name}.o")
    endforeach()
endif()

if(DEFINED EXTRA_FAR AND NOT EXTRA_FAR STREQUAL "")
    # Further sources compiled with the row's far-call setting. This is the
    # historical eh.s slot: far-call relaxation now uses R7 while eh.s keeps its
    # walk state in R8/R9, so a wide-assembled eh.s is safe.
    foreach(extra IN LISTS EXTRA_FAR)
        get_filename_component(extra_name "${extra}" NAME_WE)
        execute_process(COMMAND "${KRC}" -c --target kr232 ${far_args} ${include_args}
                                "${extra}" -o "${WORK}/${extra_name}.o"
                        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "compiling ${extra} (far-call setting) failed: "
                                "${output}${error}")
        endif()
        list(APPEND link_inputs "${WORK}/${extra_name}.o")
    endforeach()
endif()

# KR232's runtime is split into package objects plus the full-runtime sources, so
# GC is the normal recipe: absent objects and unreachable sections do not load.
# `GC_SECTIONS=OFF` is the explicit opt-out, used by the no-GC control rows.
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
        set(map_path "${WORK}/kr232_program.map")
    endif()
endif()
if(NOT map_path STREQUAL "")
    list(APPEND link_args "--map=${map_path}")
endif()
execute_process(COMMAND "${KRLD}" --entry=_start ${link_inputs} ${link_args}
                        -o "${WORK}/kr232_program.kr232"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "linking failed: ${output}${error}")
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

# Optional: LINK_ONLY stops after a successful link. The exception rows pair a
# link test with an executed one that runs the image this call wrote, the same
# split the KR32 krc_link_*/krc_run_* rows use.
if(DEFINED LINK_ONLY AND LINK_ONLY)
    message(STATUS "linked ${WORK}/kr232_program.kr232")
    return()
endif()

# The terminal transcript is the console's observable output: `--dump display`
# prints the grid, and EXPECT_TRANSCRIPT is a substring the grid must contain.
set(run_args)
if(DEFINED EXPECT_TRANSCRIPT AND NOT EXPECT_TRANSCRIPT STREQUAL "")
    list(APPEND run_args --dump display)
endif()
if(DEFINED EXPECT_FRAME AND NOT EXPECT_FRAME STREQUAL "")
    list(APPEND run_args --dump frame-hash)
endif()

# Optional: INPUT is text queued on the guest console before the run.
set(input_args)
if(DEFINED INPUT AND NOT INPUT STREQUAL "")
    list(APPEND input_args --display-input "${INPUT}")
endif()

# Optional: MAX_STEPS overrides the 200,000-instruction budget, for a program
# whose startup or scripted session needs longer.
set(step_limit 200000)
if(DEFINED MAX_STEPS AND NOT MAX_STEPS STREQUAL "")
    set(step_limit "${MAX_STEPS}")
endif()

execute_process(COMMAND "${VM}" vm "${WORK}/kr232_program.kr232" --display null --max-steps ${step_limit}
                        ${input_args} ${run_args}
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(DEFINED EXPECT_EXIT AND NOT EXPECT_EXIT STREQUAL "" AND NOT result EQUAL EXPECT_EXIT)
    message(FATAL_ERROR "expected exit ${EXPECT_EXIT}, got ${result}\n${output}${error}")

# The machine's own status is the full 32-bit value; a POSIX process status keeps
# only its low eight bits, so a program exiting with 300 reads back as 44 there.
if(DEFINED EXPECT_STATUS AND NOT EXPECT_STATUS STREQUAL "")
    if(NOT output MATCHES "halted status ([0-9]+)")
        message(FATAL_ERROR "no halted status in the output:\n${output}${error}")
    endif()
    if(NOT CMAKE_MATCH_1 STREQUAL EXPECT_STATUS)
        message(FATAL_ERROR
            "expected machine status ${EXPECT_STATUS}, got ${CMAKE_MATCH_1}\n${output}")
    endif()
endif()
endif()
if(DEFINED EXPECT_FRAME AND NOT EXPECT_FRAME STREQUAL "")
    if(NOT output MATCHES "frame ${EXPECT_FRAME}")
    # A drawing golden that equals the frame a program commits without drawing
    # anything is not a drawing: two were recorded that way when the graphics
    # clip clipped every pixel away and the device still answered OK.
    if(DEFINED BLANK_IMAGE AND NOT BLANK_IMAGE STREQUAL "" AND EXISTS "${BLANK_IMAGE}")
        execute_process(COMMAND "${VM}" vm "${BLANK_IMAGE}" --display null --dump frame-hash
                        OUTPUT_VARIABLE blank_output RESULT_VARIABLE blank_code)
        if(NOT blank_code EQUAL 0 OR NOT blank_output MATCHES "frame ([0-9a-f]+)")
            message(FATAL_ERROR "cannot measure the blank frame: ${blank_output}")
        endif()
        if(CMAKE_MATCH_1 STREQUAL EXPECT_FRAME)
            message(FATAL_ERROR
                "the golden ${EXPECT_FRAME} is the blank committed frame: nothing was drawn")
        endif()
    endif()
        message(FATAL_ERROR "expected frame ${EXPECT_FRAME}, got:\n${output}${error}")
    endif()
endif()
if(DEFINED EXPECT_TRANSCRIPT AND NOT EXPECT_TRANSCRIPT STREQUAL "")
    if(NOT output MATCHES "${EXPECT_TRANSCRIPT}")
        message(FATAL_ERROR
            "expected transcript matching '${EXPECT_TRANSCRIPT}', got:\n${output}${error}")
    endif()
endif()
message(STATUS "the program exited ${result} as expected")
