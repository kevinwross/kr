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
