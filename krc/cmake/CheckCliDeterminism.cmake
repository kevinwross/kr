# Checks that the compiler's command-line output is deterministic across two
# separate processes: version and target listing, the IR dump, diagnostics, and
# emitted assembly (both stdout/stderr and the written file). Object and image
# byte determinism have their own rows; this row covers the CLI surfaces that
# the README's "objects, images, and CLI output" claim names.
#
# Required: EXE
# Optional: SOURCE (a valid C fixture for --dump-ir and -S), DIAG_SOURCE (a
#           fixture that must fail), KRC_TARGET (default kr32), WORK.

if(NOT DEFINED EXE)
    message(FATAL_ERROR "EXE is required")
endif()
if(NOT DEFINED KRC_TARGET OR KRC_TARGET STREQUAL "")
    set(KRC_TARGET kr32)
endif()
if(DEFINED WORK AND NOT WORK STREQUAL "")
    file(MAKE_DIRECTORY "${WORK}")
endif()

# Runs one fixed command twice and compares status, stdout and stderr.
function(krc_compare_cli label)
    execute_process(
        COMMAND "${EXE}" ${ARGN}
        OUTPUT_VARIABLE first_output
        ERROR_VARIABLE first_error
        RESULT_VARIABLE first_result
    )
    execute_process(
        COMMAND "${EXE}" ${ARGN}
        OUTPUT_VARIABLE second_output
        ERROR_VARIABLE second_error
        RESULT_VARIABLE second_result
    )
    if(NOT first_result EQUAL second_result)
        message(FATAL_ERROR
            "${label}: exit status is not deterministic (${first_result} vs ${second_result})")
    endif()
    if(NOT first_output STREQUAL second_output)
        message(FATAL_ERROR "${label}: stdout is not deterministic")
    endif()
    if(NOT first_error STREQUAL second_error)
        message(FATAL_ERROR "${label}: stderr is not deterministic")
    endif()
endfunction()

krc_compare_cli("--version" --version)
krc_compare_cli("--list-targets" --list-targets)

if(DEFINED SOURCE AND NOT SOURCE STREQUAL "")
    krc_compare_cli("--dump-ir" "--target=${KRC_TARGET}" --dump-ir "${SOURCE}")
    if(DEFINED DIAG_SOURCE AND NOT DIAG_SOURCE STREQUAL "")
        krc_compare_cli("diagnostics" -fsyntax-only "${DIAG_SOURCE}")
    endif()
    if(DEFINED WORK AND NOT WORK STREQUAL "")
        foreach(round 1 2)
            execute_process(
                COMMAND "${EXE}" -S "--target=${KRC_TARGET}" "${SOURCE}"
                        -o "${WORK}/cli_determinism_${round}.s"
                OUTPUT_VARIABLE asm_stdout_${round}
                ERROR_VARIABLE asm_stderr_${round}
                RESULT_VARIABLE asm_result_${round}
            )
            if(NOT asm_result_${round} EQUAL 0)
                message(FATAL_ERROR
                    "-S failed on round ${round}: ${asm_stderr_${round}}${asm_stdout_${round}}")
            endif()
        endforeach()
        if(NOT asm_result_1 EQUAL asm_result_2 OR
           NOT asm_stdout_1 STREQUAL asm_stdout_2 OR
           NOT asm_stderr_1 STREQUAL asm_stderr_2)
            message(FATAL_ERROR "-S process output is not deterministic")
        endif()
        file(READ "${WORK}/cli_determinism_1.s" first_assembly)
        file(READ "${WORK}/cli_determinism_2.s" second_assembly)
        if(NOT first_assembly STREQUAL second_assembly)
            message(FATAL_ERROR "-S assembly text is not deterministic")
        endif()
    endif()
endif()
