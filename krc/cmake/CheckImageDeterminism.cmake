# Builds the same program + runtime image twice and requires byte-identical
# image, map and assembly output.
#
# Required: KRC, KRLD, CRT0, SOURCE, WORK
# Optional: KRC_TARGET (default kr32), KRC_ARGS (extra compiler flags)
#
# kr232 has its own row/script (CheckKr232Determinism.cmake); this generic row
# covers the targets that previously had no image determinism row (KR216 and
# KR32). The two rounds write different paths so a leaked path would show up.

foreach(required KRC KRLD CRT0 SOURCE WORK)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
if(NOT DEFINED KRC_TARGET OR KRC_TARGET STREQUAL "")
    set(KRC_TARGET kr32)
endif()
set(extra_args)
if(DEFINED KRC_ARGS AND NOT KRC_ARGS STREQUAL "")
    list(APPEND extra_args ${KRC_ARGS})
endif()
file(MAKE_DIRECTORY "${WORK}")

# KR216's crt0 calls __krc_run_atexit after a return from main. This row links
# only crt0 and the program (there is no libc object here), so provide the
# minimal no-op definition the runtime would supply; KR32's crt0 already has a
# weak __krc_run_atexit default. Keeping the stub tiny keeps the determinism
# image about crt0 + program rather than the whole runtime.
set(atexit_stub "")
if(KRC_TARGET STREQUAL "kr216")
    set(atexit_stub "${WORK}/atexit_stub.s")
    file(WRITE "${atexit_stub}"
        ".text\n.global __krc_run_atexit\n__krc_run_atexit:\n    ret\n")
endif()

foreach(round 1 2)
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}" ${extra_args}
                "${SOURCE}" -o "${WORK}/det_program_${round}.o"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "compiling ${SOURCE} failed on round ${round}: ${output}${error}")
    endif()
    if(KRC_TARGET STREQUAL "kr32")
        # The kr32 runtime is assembled by the linker, which accepts the
        # assembly file directly as a link input.
        set(runtime_input "${CRT0}")
    else()
        execute_process(
            COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "${CRT0}"
                    -o "${WORK}/det_crt0_${round}.o"
            RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "assembling crt0 failed on round ${round}: ${output}${error}")
        endif()
        set(runtime_input "${WORK}/det_crt0_${round}.o")
        if(NOT atexit_stub STREQUAL "")
            execute_process(
                COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "${atexit_stub}"
                        -o "${WORK}/det_atexit_${round}.o"
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
            if(NOT result EQUAL 0)
                message(FATAL_ERROR "assembling atexit stub failed on round ${round}: ${output}${error}")
            endif()
            list(APPEND runtime_input "${WORK}/det_atexit_${round}.o")
        endif()
    endif()
    execute_process(
        COMMAND "${KRLD}" --entry=_start "--map=${WORK}/det_${round}.map"
                ${runtime_input} "${WORK}/det_program_${round}.o"
                -o "${WORK}/det_${round}.${KRC_TARGET}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "linking failed on round ${round}: ${output}${error}")
    endif()
endforeach()

file(SHA256 "${WORK}/det_1.${KRC_TARGET}" first_image)
file(SHA256 "${WORK}/det_2.${KRC_TARGET}" second_image)
if(NOT first_image STREQUAL second_image)
    message(FATAL_ERROR "two ${KRC_TARGET} image builds differ: ${first_image} vs ${second_image}")
endif()
file(SHA256 "${WORK}/det_1.map" first_map)
file(SHA256 "${WORK}/det_2.map" second_map)
if(NOT first_map STREQUAL second_map)
    message(FATAL_ERROR "two ${KRC_TARGET} map files differ: ${first_map} vs ${second_map}")
endif()

foreach(round 1 2)
    execute_process(
        COMMAND "${KRC}" -S "--target=${KRC_TARGET}" ${extra_args}
                "${SOURCE}" -o "${WORK}/det_${round}.s"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "emitting assembly failed on round ${round}: ${output}${error}")
    endif()
endforeach()
file(SHA256 "${WORK}/det_1.s" first_assembly)
file(SHA256 "${WORK}/det_2.s" second_assembly)
if(NOT first_assembly STREQUAL second_assembly)
    message(FATAL_ERROR "two ${KRC_TARGET} -S builds differ: ${first_assembly} vs ${second_assembly}")
endif()

message(STATUS
    "${KRC_TARGET}: image ${first_image}, map ${first_map} and assembly ${first_assembly} are identical across two builds")
