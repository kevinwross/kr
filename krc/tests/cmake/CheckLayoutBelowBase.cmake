# L2 regression driver: a --layout placement below --base must be refused at
# layout time, so krld --flat, krc image --flat and the kr32 --sym (which flattens
# for its CRC) fail cleanly instead of computing a wrapped offset and copying out
# of bounds. A placement above the base still links and lands at its address.
#
#   cmake -DKRLD=<krld> -DKRC=<krc> -DWORK=<scratch dir> -P CheckLayoutBelowBase.cmake
cmake_minimum_required(VERSION 3.25)

foreach(required KRLD KRC WORK)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "pass -D${required}=...")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(asm "${WORK}/probe32.s")
file(WRITE "${asm}"
    ".text\n.global _start\n_start:\n    MOV R2, #7\n"
    ".data\n.global value\nvalue:\n    .WORD 0x11223344\n")
set(below "${WORK}/below.layout")
file(WRITE "${below}" ".data 0x0\n")
set(above "${WORK}/above.layout")
file(WRITE "${above}" ".data 0x1100\n")

function(expect_below_refusal name exe)
    execute_process(COMMAND "${exe}" ${ARGN}
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                    TIMEOUT 30)
    if(status EQUAL 0)
        message(FATAL_ERROR "${name}: command succeeded; a below-base layout must be refused")
    endif()
    set(combined "${out}${err}")
    string(FIND "${combined}" "below the image base" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "${name}: refusal did not mention the image base: ${combined}")
    endif()
    message(STATUS "${name}: refused: ${combined}")
endfunction()

set(flat_krld "${WORK}/flat_krld.bin")
file(REMOVE "${flat_krld}")
expect_below_refusal(krld_flat "${KRLD}" --target=kr32 --entry=_start --base=0x1000
    "--layout=${below}" "${asm}" -o "${flat_krld}" --flat)
if(EXISTS "${flat_krld}")
    message(FATAL_ERROR "krld --flat left an image after refusing the below-base layout")
endif()

set(flat_krc "${WORK}/flat_krc.bin")
file(REMOVE "${flat_krc}")
expect_below_refusal(krc_flat "${KRC}" image --target=kr32 --entry=_start --base=0x1000
    "--layout=${below}" "${asm}" -o "${flat_krc}" --flat)
if(EXISTS "${flat_krc}")
    message(FATAL_ERROR "krc image --flat left an image after refusing the below-base layout")
endif()

set(sym_krld "${WORK}/sym_krld.bin")
set(sym_krld_file "${WORK}/sym_krld.sym")
file(REMOVE "${sym_krld}" "${sym_krld_file}")
expect_below_refusal(krld_sym "${KRLD}" --target=kr32 --entry=_start --base=0x1000
    "--layout=${below}" "${asm}" -o "${sym_krld}" --sym "${sym_krld_file}")
if(EXISTS "${sym_krld}" OR EXISTS "${sym_krld_file}")
    message(FATAL_ERROR "krld --sym left output after refusing the below-base layout")
endif()

set(sym_krc "${WORK}/sym_krc.bin")
set(sym_krc_file "${WORK}/sym_krc.sym")
file(REMOVE "${sym_krc}" "${sym_krc_file}")
expect_below_refusal(krc_sym "${KRC}" image --target=kr32 --entry=_start --base=0x1000
    "--layout=${below}" "${asm}" -o "${sym_krc}" --sym "${sym_krc_file}")
if(EXISTS "${sym_krc}" OR EXISTS "${sym_krc_file}")
    message(FATAL_ERROR "krc image --sym left output after refusing the below-base layout")
endif()

# The same link with a placement above the base still succeeds and the .data word
# lands at 0x1100 - base 0x1000 = offset 0x100 in the flat image.
foreach(tool krld krc)
    if(tool STREQUAL "krld")
        set(command "${KRLD}" --target=kr32 --entry=_start --base=0x1000
            "--layout=${above}" "${asm}" -o "${WORK}/valid_${tool}.bin" --flat)
    else()
        set(command "${KRC}" image --target=kr32 --entry=_start --base=0x1000
            "--layout=${above}" "${asm}" -o "${WORK}/valid_${tool}.bin" --flat)
    endif()
    file(REMOVE "${WORK}/valid_${tool}.bin")
    execute_process(COMMAND ${command}
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                    TIMEOUT 30)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "${tool}: an above-base layout should link: ${out}${err}")
    endif()
    if(NOT EXISTS "${WORK}/valid_${tool}.bin")
        message(FATAL_ERROR "${tool}: above-base layout wrote no flat image")
    endif()
    file(READ "${WORK}/valid_${tool}.bin" word OFFSET 256 LIMIT 4 HEX)
    string(TOLOWER "${word}" word)
    if(NOT word STREQUAL "44332211")
        message(FATAL_ERROR "${tool}: .data did not land at offset 0x100 (read ${word})")
    endif()
endforeach()
