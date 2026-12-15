# The sysroot/header half of ADR 0020's recorded-path policy, and the cross-host
# build gate it enables. Two "host-like" checkouts are simulated under different
# absolute roots and different prefixes, each with its own copy of the sysroot.
# Both build the same fixture with `--source-root=<that checkout>` and
# `--root-map=<that sysroot>=sysroot`; the artifacts must be byte-identical where
# the same host builds them, and must carry no absolute root and no host
# separator.
#
# MODE selects what is proven:
#
#   header-object  - a C++ fixture that includes sysroot headers compiles to
#                    byte-identical objects under two source roots and two sysroot
#                    prefixes, and the same command run twice is identical
#   runtime-object - a staged-runtime source (targets/<vm-target>/runtime/libc.c)
#                    compiles to a byte-identical object under two host-like
#                    setups
#   image          - the fixture is compiled WITHOUT remapping under each setup
#                    (so the two objects differ), then linked with the link-time
#                    `--source-root` and `--root-map`; the linked images must be
#                    byte-identical and the KDBG dump must name the token and the
#                    relative source, not either absolute root
#   option-forms   - `--root-map=FROM=TO` and the two-argument
#                    `--root-map FROM TO` produce the same mapped object
#
# Required: KRC, KRLD, WORK, MODE, SOURCE_ROOT, SYSROOT_ROOT.
# Per mode: header-object and option-forms need FIXTURE; runtime-object needs
# RUNTIME_SOURCE; image needs FIXTURE, RUNTIME, CRT0, IO and EH. Optional:
# KRC_TARGET (default kr32).

if(NOT DEFINED KRC OR NOT DEFINED KRLD OR NOT DEFINED WORK OR NOT DEFINED MODE OR
   NOT DEFINED SOURCE_ROOT OR NOT DEFINED SYSROOT_ROOT)
    message(FATAL_ERROR
        "CheckSysrootRemap.cmake requires KRC, KRLD, WORK, MODE, SOURCE_ROOT and SYSROOT_ROOT")
endif()
if(NOT DEFINED KRC_TARGET OR KRC_TARGET STREQUAL "")
    set(KRC_TARGET kr32)
endif()
if(NOT DEFINED SYSROOT_TOKEN OR SYSROOT_TOKEN STREQUAL "")
    set(SYSROOT_TOKEN sysroot)
endif()

if(MODE STREQUAL "header-object" OR MODE STREQUAL "option-forms")
    if(NOT DEFINED FIXTURE)
        message(FATAL_ERROR "${MODE} mode requires FIXTURE")
    endif()
elseif(MODE STREQUAL "runtime-object")
    if(NOT DEFINED RUNTIME_SOURCE)
        message(FATAL_ERROR "runtime-object mode requires RUNTIME_SOURCE")
    endif()
    set(FIXTURE "${RUNTIME_SOURCE}")
elseif(MODE STREQUAL "image")
    if(NOT DEFINED FIXTURE OR NOT DEFINED RUNTIME OR NOT DEFINED CRT0 OR
       NOT DEFINED IO OR NOT DEFINED EH)
        message(FATAL_ERROR
            "image mode requires FIXTURE, RUNTIME, CRT0, IO and EH")
    endif()
else()
    message(FATAL_ERROR "unknown MODE '${MODE}' (expected header-object, runtime-object or image)")
endif()

function(hash_file path out)
    file(SHA256 "${path}" value)
    set("${out}" "${value}" PARENT_SCOPE)
endfunction()

function(run_checked description)
    execute_process(COMMAND ${ARGN}
                    RESULT_VARIABLE result
                    OUTPUT_VARIABLE output
                    ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${description} failed (${result}):\n${output}${error}")
    endif()
endfunction()

# Fails unless `file` contains `text` as bytes.
function(require_bytes file text)
    file(READ "${file}" content HEX)
    string(HEX "${text}" text_hex)
    string(FIND "${content}" "${text_hex}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "${file} does not carry '${text}'")
    endif()
endfunction()

# Fails when `file` carries `text` as bytes; used to prove no absolute root leaked
# into an object.
function(require_absent_bytes file text)
    file(READ "${file}" content HEX)
    string(HEX "${text}" text_hex)
    string(FIND "${content}" "${text_hex}" position)
    if(NOT position EQUAL -1)
        message(FATAL_ERROR "${file} still carries '${text}'")
    endif()
endfunction()

function(require_absent_text text haystack)
    string(FIND "${haystack}" "${text}" position)
    if(NOT position EQUAL -1)
        message(FATAL_ERROR "the linked image still names '${text}': ${haystack}")
    endif()
endfunction()

function(require_contains_text needle haystack)
    string(FIND "${haystack}" "${needle}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "the linked image does not name '${needle}': ${haystack}")
    endif()
endfunction()

get_filename_component(fixture_name "${FIXTURE}" NAME)
if(MODE STREQUAL "runtime-object")
    # The runtime source keeps its path relative to the checkout root, which is
    # what makes the staged object's recorded name compare across hosts.
    file(RELATIVE_PATH fixture_relative "${SOURCE_ROOT}" "${FIXTURE}")
else()
    set(fixture_relative "tests/fixtures/c/${fixture_name}")
endif()

# Two host-like checkouts: different absolute roots, different depths, and a
# different sysroot prefix each. The beta sysroot is nested under its checkout,
# as a real staged sysroot is under the build tree, so the row also proves the
# root map is consulted before the source root.
set(setup_alpha_repo "${WORK}/alpha/checkout")
set(setup_alpha_sysroot "${WORK}/alpha/checkout/build/win-preset/stage/sysroot")
set(setup_beta_repo "${WORK}/beta/a/much/longer/checkout")
set(setup_beta_sysroot "${WORK}/beta/a/much/longer/checkout/build/linux-preset/stage/sysroot")

function(prepare_setup repo sysroot)
    file(REMOVE_RECURSE "${repo}" "${sysroot}")
    get_filename_component(fixture_dir "${repo}/${fixture_relative}" DIRECTORY)
    file(MAKE_DIRECTORY "${fixture_dir}")
    file(COPY "${FIXTURE}" DESTINATION "${fixture_dir}")
    file(COPY "${SYSROOT_ROOT}/" DESTINATION "${sysroot}")
endfunction()

prepare_setup("${setup_alpha_repo}" "${setup_alpha_sysroot}")
prepare_setup("${setup_beta_repo}" "${setup_beta_sysroot}")

if(MODE STREQUAL "option-forms")
    # The equals form and the two-argument form parse to the same map; the object
    # must not depend on which spelling the build script produced.
    set(source "${setup_alpha_repo}/${fixture_relative}")
    set(equals_object "${WORK}/forms-equals.${KRC_TARGET}.kro")
    set(space_object "${WORK}/forms-space.${KRC_TARGET}.kro")
    file(REMOVE "${equals_object}" "${space_object}")
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "--sysroot=${setup_alpha_sysroot}"
                "--source-root=${setup_alpha_repo}"
                "--root-map=${setup_alpha_sysroot}=${SYSROOT_TOKEN}"
                "${source}" -o "${equals_object}"
        RESULT_VARIABLE equals_result
        OUTPUT_VARIABLE equals_output
        ERROR_VARIABLE equals_error)
    if(NOT equals_result EQUAL 0)
        message(FATAL_ERROR "the --root-map=FROM=TO build failed:\n${equals_output}${equals_error}")
    endif()
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "--sysroot=${setup_alpha_sysroot}"
                "--source-root=${setup_alpha_repo}"
                --root-map "${setup_alpha_sysroot}" "${SYSROOT_TOKEN}"
                "${source}" -o "${space_object}"
        RESULT_VARIABLE space_result
        OUTPUT_VARIABLE space_output
        ERROR_VARIABLE space_error)
    if(NOT space_result EQUAL 0)
        message(FATAL_ERROR "the --root-map FROM TO build failed:\n${space_output}${space_error}")
    endif()
    hash_file("${equals_object}" equals_hash)
    hash_file("${space_object}" space_hash)
    if(NOT equals_hash STREQUAL space_hash)
        message(FATAL_ERROR
            "the two --root-map spellings differ: ${equals_hash} != ${space_hash}")
    endif()
    message(STATUS "both --root-map spellings produce the same object: ${equals_hash}")
    return()
endif()

set(objects)
set(repos)
set(sysroots)
foreach(setup IN ITEMS alpha beta)
    set(repo "${setup_${setup}_repo}")
    set(sysroot "${setup_${setup}_sysroot}")
    set(source "${repo}/${fixture_relative}")
    set(object "${WORK}/${setup}.${KRC_TARGET}.kro")
    file(REMOVE "${object}")
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "--sysroot=${sysroot}"
                "--source-root=${repo}"
                "--root-map=${sysroot}=${SYSROOT_TOKEN}"
                "${source}" -o "${object}"
        RESULT_VARIABLE compile_result
        OUTPUT_VARIABLE compile_output
        ERROR_VARIABLE compile_error)
    if(NOT compile_result EQUAL 0)
        message(FATAL_ERROR
            "the ${setup} remapped build failed (${compile_result}):\n${compile_output}${compile_error}")
    endif()
    # No absolute root and no host absolute path may survive in the object.
    require_absent_bytes("${object}" "${repo}")
    require_absent_bytes("${object}" "${sysroot}")
    require_absent_bytes("${object}" "${WORK}")
    # The mapped record carries the token and the `/`-separated remainder; an
    # unmapped sysroot header would carry the host path instead.
    if(MODE STREQUAL "runtime-object")
        require_bytes("${object}" "${fixture_relative}")
        require_bytes("${object}" "${SYSROOT_TOKEN}/include/stdarg.h")
    else()
        require_bytes("${object}" "${SYSROOT_TOKEN}/include/")
        require_bytes("${object}" "${fixture_relative}")
    endif()
    list(APPEND objects "${object}")
    list(APPEND repos "${repo}")
    list(APPEND sysroots "${sysroot}")
endforeach()

list(GET objects 0 alpha_object)
list(GET objects 1 beta_object)
hash_file("${alpha_object}" alpha_hash)
hash_file("${beta_object}" beta_hash)
if(NOT alpha_hash STREQUAL beta_hash)
    message(FATAL_ERROR
        "${MODE} objects under two host-like setups differ: ${alpha_hash} != ${beta_hash}")
endif()

if(MODE STREQUAL "header-object")
    # Same command, same setup, twice: the mapped object is deterministic.
    set(again "${WORK}/alpha-again.${KRC_TARGET}.kro")
    file(REMOVE "${again}")
    list(GET repos 0 alpha_repo)
    list(GET sysroots 0 alpha_sysroot)
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "--sysroot=${alpha_sysroot}"
                "--source-root=${alpha_repo}"
                "--root-map=${alpha_sysroot}=${SYSROOT_TOKEN}"
                "${alpha_repo}/${fixture_relative}" -o "${again}"
        RESULT_VARIABLE again_result
        OUTPUT_VARIABLE again_output
        ERROR_VARIABLE again_error)
    if(NOT again_result EQUAL 0)
        message(FATAL_ERROR "the repeat remapped build failed:\n${again_output}${again_error}")
    endif()
    hash_file("${again}" again_hash)
    if(NOT again_hash STREQUAL alpha_hash)
        message(FATAL_ERROR
            "the mapped object is not deterministic: ${again_hash} != ${alpha_hash}")
    endif()
    message(STATUS "header object identical under two sysroot roots: ${alpha_hash}")
    return()
endif()

if(MODE STREQUAL "runtime-object")
    message(STATUS "staged runtime object identical under two host-like setups: ${alpha_hash}")
    return()
endif()

# MODE image. The fixture is compiled without any mapping so each object records
# its own absolute checkout root; the two objects must then differ, which is the
# control that proves the link-time mapping is doing the work. Both links pass
# their own `--source-root` and sysroot map and must agree byte for byte.
set(plain_objects)
foreach(setup IN ITEMS alpha beta)
    set(repo "${setup_${setup}_repo}")
    set(sysroot "${setup_${setup}_sysroot}")
    set(object "${WORK}/${setup}.plain.${KRC_TARGET}.kro")
    file(REMOVE "${object}")
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "--sysroot=${sysroot}"
                "${repo}/${fixture_relative}" -o "${object}"
        RESULT_VARIABLE plain_result
        OUTPUT_VARIABLE plain_output
        ERROR_VARIABLE plain_error)
    if(NOT plain_result EQUAL 0)
        message(FATAL_ERROR
            "the ${setup} unmapped build failed:\n${plain_output}${plain_error}")
    endif()
    list(APPEND plain_objects "${object}")
endforeach()
list(GET plain_objects 0 alpha_plain)
list(GET plain_objects 1 beta_plain)
hash_file("${alpha_plain}" alpha_plain_hash)
hash_file("${beta_plain}" beta_plain_hash)
if(alpha_plain_hash STREQUAL beta_plain_hash)
    message(FATAL_ERROR
        "the unmapped objects are already identical; this row would not prove the image remap")
endif()

get_filename_component(image_runtime_dir "${RUNTIME}" DIRECTORY)
set(image_display_objects)
foreach(display_file IN ITEMS display.kro display_call.s)
    if(EXISTS "${image_runtime_dir}/${display_file}")
        list(APPEND image_display_objects "${image_runtime_dir}/${display_file}")
    endif()
endforeach()
set(images)
foreach(setup IN ITEMS alpha beta)
    set(repo "${setup_${setup}_repo}")
    set(sysroot "${setup_${setup}_sysroot}")
    set(object "${WORK}/${setup}.plain.${KRC_TARGET}.kro")
    set(image "${WORK}/${setup}.${KRC_TARGET}")
    file(REMOVE "${image}")
    execute_process(
        COMMAND "${KRLD}" "${object}" "${RUNTIME}" ${image_display_objects}
                "${CRT0}" "${IO}" "${EH}"
                "--source-root=${repo}"
                "--root-map=${sysroot}=${SYSROOT_TOKEN}"
                -o "${image}"
        RESULT_VARIABLE link_result
        OUTPUT_VARIABLE link_output
        ERROR_VARIABLE link_error)
    if(NOT link_result EQUAL 0)
        message(FATAL_ERROR "the ${setup} link failed:\n${link_output}${link_error}")
    endif()
    require_absent_bytes("${image}" "${repo}")
    require_absent_bytes("${image}" "${sysroot}")
    require_absent_bytes("${image}" "${WORK}")
    execute_process(
        COMMAND "${KRC}" --dump-symbols "${image}"
        RESULT_VARIABLE dump_result
        OUTPUT_VARIABLE dump
        ERROR_VARIABLE dump_error)
    if(NOT dump_result EQUAL 0)
        message(FATAL_ERROR "krc --dump-symbols failed: ${dump_error}")
    endif()
    require_absent_text("${repo}" "${dump}")
    require_absent_text("${sysroot}" "${dump}")
    require_absent_text("${WORK}" "${dump}")
    require_contains_text("${fixture_relative}" "${dump}")
    require_contains_text("${SYSROOT_TOKEN}/include/" "${dump}")
    list(APPEND images "${image}")
endforeach()

list(GET images 0 alpha_image)
list(GET images 1 beta_image)
hash_file("${alpha_image}" alpha_image_hash)
hash_file("${beta_image}" beta_image_hash)
if(NOT alpha_image_hash STREQUAL beta_image_hash)
    message(FATAL_ERROR
        "linked images under two host-like setups differ: "
        "${alpha_image_hash} != ${beta_image_hash}")
endif()
message(STATUS "linked image identical under two host-like setups: ${alpha_image_hash}")
