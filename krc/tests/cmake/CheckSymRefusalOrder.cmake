# H-07 regression driver: `--sym` is a kr32-only sidecar. A request for another
# target must be refused before the tool creates the image or the sidecar, so a
# failed run leaves no output on disk.
#
#   cmake -DKRLD=<krld> -DKRC=<krc> -DWORK=<scratch dir> -P CheckSymRefusalOrder.cmake
cmake_minimum_required(VERSION 3.25)

foreach(required KRLD KRC WORK)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "pass -D${required}=...")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(asm "${WORK}/probe216.s")
file(WRITE "${asm}" ".text\n.global _start\n_start:\n    HALT\n")

function(expect_sym_refusal name exe)
    set(out_image "${WORK}/${name}.img")
    set(out_sym "${WORK}/${name}.sym")
    file(REMOVE "${out_image}" "${out_sym}")
    execute_process(COMMAND "${exe}" ${ARGN} -o "${out_image}" --sym "${out_sym}"
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                    TIMEOUT 30)
    set(combined "${out}${err}")
    if(status EQUAL 0)
        message(FATAL_ERROR "${name}: command succeeded; --sym on kr216 should be refused: ${combined}")
    endif()
    string(FIND "${combined}" "--sym is defined for kr32 images" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "${name}: refusal did not mention --sym: ${combined}")
    endif()
    if(EXISTS "${out_image}")
        message(FATAL_ERROR "${name}: refused --sym run left an image at ${out_image}")
    endif()
    if(EXISTS "${out_sym}")
        message(FATAL_ERROR "${name}: refused --sym run left a sidecar at ${out_sym}")
    endif()
    message(STATUS "${name}: refused with no output written: ${combined}")
endfunction()

expect_sym_refusal(krld "${KRLD}" --target=kr216 --entry=_start "${asm}")
expect_sym_refusal(krc_image "${KRC}" image --target=kr216 --entry=_start "${asm}")

# A kr232 KRO object decides the linked target by itself. `--sym` must be
# refused both with an explicit `--target=kr232` and with the tool's default
# declared target (kr32), where the old code wrote a KR32-format sidecar of a
# kr232 link before returning success.
set(asm232 "${WORK}/probe232.s")
file(WRITE "${asm232}"
    ".globl main\n.text\nmain:\n  push r2\n  sys\n")
set(obj232 "${WORK}/probe232.kro")
file(REMOVE "${obj232}")
execute_process(COMMAND "${KRC}" -c --target kr232 "${asm232}" -o "${obj232}"
                RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                TIMEOUT 30)
if(NOT status EQUAL 0 OR NOT EXISTS "${obj232}")
    message(FATAL_ERROR "could not build the kr232 probe object: ${out}${err}")
endif()
expect_sym_refusal(krld_kr232_inferred "${KRLD}" --entry=main "${obj232}")
expect_sym_refusal(krld_kr232_declared "${KRLD}" --target=kr232 --entry=main "${obj232}")
expect_sym_refusal(krc_image_kr232_inferred "${KRC}" image --entry=main "${obj232}")
expect_sym_refusal(krc_image_kr232_declared "${KRC}" image --target=kr232 --entry=main "${obj232}")

# A kr32 sidecar request still works and writes both files.
set(asm32 "${WORK}/probe32.s")
file(WRITE "${asm32}" ".text\n.global _start\n_start:\n    MOV R2, #7\n")
file(REMOVE "${WORK}/kr32_ok.bin" "${WORK}/kr32_ok.sym")
execute_process(COMMAND "${KRLD}" --target=kr32 --entry=_start "${asm32}"
                        -o "${WORK}/kr32_ok.bin" --sym "${WORK}/kr32_ok.sym"
                RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                TIMEOUT 30)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "kr32 --sym should succeed: ${out}${err}")
endif()
if(NOT EXISTS "${WORK}/kr32_ok.bin" OR NOT EXISTS "${WORK}/kr32_ok.sym")
    message(FATAL_ERROR "kr32 --sym did not write both the image and the sidecar")
endif()
