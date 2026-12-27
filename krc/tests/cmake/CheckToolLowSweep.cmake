# LNK-03 Low-sweep CLI driver for the driver/toolchain fixes:
#  - `--base=0` no longer silently selects the target default (usage error 2);
#  - an empty `--entry=` no longer silently becomes `main` (usage error 2);
#  - `--json` without `--dump-symbols` is a usage error instead of ignored;
#  - default_sysroot() prefers a sysroot beside the executable over the baked
#    build-tree path, so an installed-style layout is relocatable.
#
#   cmake -DKRC=<krc> -DKRLD=<krld> -DWORK=<scratch dir> -P CheckToolLowSweep.cmake
cmake_minimum_required(VERSION 3.25)

foreach(required KRC KRLD WORK)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "pass -D${required}=...")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK}")
set(asm "${WORK}/good32.s")
file(WRITE "${asm}" ".text\n.global _start\n_start:\n    MOV R2, #7\n.global main\nmain:\n    MOV R2, #8\n")
set(good_c "${WORK}/good.c")
file(WRITE "${good_c}" "int main(void) { return 0; }\n")

function(expect_usage label exe message)
    execute_process(COMMAND "${exe}" ${ARGN}
                    WORKING_DIRECTORY "${WORK}"
                    RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err
                    TIMEOUT 30)
    if(NOT status EQUAL 2)
        message(FATAL_ERROR "${label}: expected usage exit 2, got ${status}: ${out}${err}")
    endif()
    string(FIND "${err}" "${message}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "${label}: diagnostic did not say '${message}': ${out}${err}")
    endif()
    message(STATUS "${label}: exit 2: ${err}")
endfunction()

# --base=0 is no longer a silent alias for the default.
set(base_out "${WORK}/base0.kr32")
file(REMOVE "${base_out}")
expect_usage("krld --base=0" "${KRLD}" "--base 0 is not supported"
    --target=kr32 --entry=_start --base=0 "${asm}" -o "${base_out}")
if(EXISTS "${base_out}")
    message(FATAL_ERROR "krld --base=0 left an image at ${base_out}")
endif()
expect_usage("krc image --base=0x0" "${KRC}" "--base 0 is not supported"
    image --target=kr32 --entry=_start --base=0x0 "${asm}" -o "${base_out}")
if(EXISTS "${base_out}")
    message(FATAL_ERROR "krc image --base=0x0 left an image at ${base_out}")
endif()

# Empty --entry= is rejected instead of becoming the facade's "main" default.
set(entry_out "${WORK}/entry0.kr32")
file(REMOVE "${entry_out}")
expect_usage("krld --entry=" "${KRLD}" "--entry requires a name"
    --target=kr32 --entry= "${asm}" -o "${entry_out}")
if(EXISTS "${entry_out}")
    message(FATAL_ERROR "krld --entry= left an image at ${entry_out}")
endif()
expect_usage("krc image --entry=" "${KRC}" "--entry requires a name"
    image --target=kr32 --entry= "${asm}" -o "${entry_out}")
if(EXISTS "${entry_out}")
    message(FATAL_ERROR "krc image --entry= left an image at ${entry_out}")
endif()

# --json only means something with --dump-symbols.
set(json_out "${WORK}/json.s")
file(REMOVE "${json_out}")
expect_usage("krc --json without --dump-symbols" "${KRC}" "--json is only valid with --dump-symbols"
    --json -S --target=kr32 "${good_c}" -o "${json_out}")
if(EXISTS "${json_out}")
    message(FATAL_ERROR "krc --json without --dump-symbols left output at ${json_out}")
endif()

# Positive controls: default base/entry links, and --json with --dump-symbols.
set(ok_image "${WORK}/ok.kr32")
file(REMOVE "${ok_image}")
execute_process(COMMAND "${KRC}" image --target=kr32 "${asm}" -o "${ok_image}"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status
                OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
if(NOT status EQUAL 0 OR NOT EXISTS "${ok_image}")
    message(FATAL_ERROR "default-base krc image link failed: ${out}${err}")
endif()
set(good_o "${WORK}/good.kro")
execute_process(COMMAND "${KRC}" -c --target=kr32 "${good_c}" -o "${good_o}"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status
                OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
if(NOT status EQUAL 0 OR NOT EXISTS "${good_o}")
    message(FATAL_ERROR "krc -c failed for the --dump-symbols --json control: ${out}${err}")
endif()
set(json_image "${WORK}/json_image.kr32")
execute_process(COMMAND "${KRC}" image --target=kr32 --entry=main "${good_o}" -o "${json_image}"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status
                OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
if(NOT status EQUAL 0 OR NOT EXISTS "${json_image}")
    message(FATAL_ERROR "krc image link failed for the --dump-symbols --json control: ${out}${err}")
endif()
execute_process(COMMAND "${KRC}" --dump-symbols --json "${json_image}"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status
                OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "krc --dump-symbols --json failed: ${out}${err}")
endif()
string(FIND "${out}" "\"sources\"" found)
if(found EQUAL -1)
    message(FATAL_ERROR "--dump-symbols --json output is not JSON: ${out}")
endif()

# default_sysroot(): a copied executable finds the sysroot beside itself even
# though the baked build-tree sysroot still exists on the build machine.
set(prefix "${WORK}/installed-prefix")
file(REMOVE_RECURSE "${prefix}")
file(MAKE_DIRECTORY "${prefix}/bin" "${prefix}/share/krc/sysroot/include")
file(COPY_FILE "${KRC}" "${prefix}/bin/krc.exe")
file(WRITE "${prefix}/share/krc/sysroot/include/probe.h" "#define PROBE_HEADER 1\n")
set(probe_c "${WORK}/probe.c")
file(WRITE "${probe_c}" "#include <probe.h>\nint probe(void) { return PROBE_HEADER; }\n")
set(probe_out "${WORK}/probe.s")
file(REMOVE "${probe_out}")
execute_process(COMMAND "${prefix}/bin/krc.exe" -S --target=kr32 "${probe_c}" -o "${probe_out}"
                WORKING_DIRECTORY "${WORK}" RESULT_VARIABLE status
                OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 30)
if(NOT status EQUAL 0 OR NOT EXISTS "${probe_out}")
    message(FATAL_ERROR "copied executable did not use the sysroot beside it: ${out}${err}")
endif()
