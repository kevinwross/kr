# The external-header half of ADR 0020's recorded-path policy (third amendment),
# and the cross-host build gate it enables. An "external SDK" is a header tree
# reached through an absolute `-I` that is no part of the checkout, which is the
# case `--source-root` alone does not cover: the header's path reaches
# `.debug_info`, the KR232 `.debug_line` directives and therefore the assembler's
# whole-text hash, so two hosts that install the SDK under different absolute
# paths produce different bytes -- unless the build maps that root.
#
# MODE selects what is proven:
#
#   identity - the same source and the same external header tree, copied under two
#              different absolute locations and depths, compile to byte-identical
#              objects when each build passes its own `--source-root` and
#              `--root-map=<sdk>=external`; the object names the `external/`
#              token and neither host path
#   unmapped - the same build without the sdk `--root-map` is refused, and the
#              diagnostic names the unmapped header path and tells the caller to
#              add a `--root-map`; no object is written
#   opt-out  - with `--record-absolute-paths` the same unmapped build succeeds,
#              records the host path instead of the token, and the two locations
#              produce different bytes: the opt-out restores the historical
#              host-dependent recording
#   relative - a build whose source and `-I` tree are named relatively is
#              unchanged by the policy: adding `--source-root` and `--root-map`
#              to it produces the same bytes as the plain build
#
# Required: KRC, WORK, MODE, FIXTURE. Optional: KRC_TARGET (default kr32).

if(NOT DEFINED KRC OR NOT DEFINED WORK OR NOT DEFINED MODE OR NOT DEFINED FIXTURE)
    message(FATAL_ERROR "CheckExternalHeaderRemap.cmake requires KRC, WORK, MODE and FIXTURE")
endif()
if(NOT DEFINED KRC_TARGET OR KRC_TARGET STREQUAL "")
    set(KRC_TARGET kr32)
endif()

set(external_token "external")
# The header carries a called inline function, so code is attributed to it and
# its path is recorded. A declaration-only header would prove nothing.
set(sdk_header "#ifndef EXTERNAL_SDK_MATHX_H\n\
#define EXTERNAL_SDK_MATHX_H\n\
static inline int sdk_answer(void) { return 42; }\n\
#endif\n")

function(hash_file path out)
    file(SHA256 "${path}" value)
    set("${out}" "${value}" PARENT_SCOPE)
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

# Fails when `file` carries `text` as bytes; used to prove no host path leaked.
function(require_absent_bytes file text)
    file(READ "${file}" content HEX)
    string(HEX "${text}" text_hex)
    string(FIND "${content}" "${text_hex}" position)
    if(NOT position EQUAL -1)
        message(FATAL_ERROR "${file} still carries '${text}'")
    endif()
endfunction()

function(require_contains_text needle haystack)
    string(FIND "${haystack}" "${needle}" position)
    if(position EQUAL -1)
        message(FATAL_ERROR "the diagnostic does not name '${needle}': ${haystack}")
    endif()
endfunction()

get_filename_component(fixture_name "${FIXTURE}" NAME)
set(relative_source "src/${fixture_name}")

# One host-like checkout and its external SDK tree, at the given absolute roots.
function(prepare_setup repo sdk)
    file(REMOVE_RECURSE "${repo}" "${sdk}")
    file(MAKE_DIRECTORY "${repo}/src" "${sdk}/include/sdk")
    file(COPY "${FIXTURE}" DESTINATION "${repo}/src")
    file(WRITE "${sdk}/include/sdk/mathx.h" "${sdk_header}")
endfunction()

function(compile_object setup target outvar)
    execute_process(
        COMMAND "${KRC}" -c "--target=${target}" "--source-root=${setup_${setup}_repo}"
                "--root-map=${setup_${setup}_sdk}=${external_token}"
                -I "${setup_${setup}_sdk}/include" "${setup_${setup}_repo}/${relative_source}"
                -o "${${setup}_object}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR
            "the ${setup} external-header build failed (${result}):\n${output}${error}")
    endif()
    set("${outvar}" "${${setup}_object}" PARENT_SCOPE)
endfunction()

set(setup_alpha_repo "${WORK}/alpha/checkout")
set(setup_alpha_sdk "${WORK}/alpha/opt/sdk")
set(setup_beta_repo "${WORK}/beta/a/much/longer/checkout")
set(setup_beta_sdk "${WORK}/beta/a/much/longer/opt/sdk")

if(MODE STREQUAL "identity")
    set(objects)
    foreach(setup IN ITEMS alpha beta)
        prepare_setup("${setup_${setup}_repo}" "${setup_${setup}_sdk}")
        set(${setup}_object "${WORK}/${setup}.${KRC_TARGET}.kro")
        file(REMOVE "${${setup}_object}")
        compile_object("${setup}" "${KRC_TARGET}" object)
        # No host root may survive, and the record must be the stable token.
        require_absent_bytes("${object}" "${setup_${setup}_repo}")
        require_absent_bytes("${object}" "${setup_${setup}_sdk}")
        require_absent_bytes("${object}" "${WORK}")
        require_bytes("${object}" "${external_token}/include/sdk/mathx.h")
        require_bytes("${object}" "${relative_source}")
        list(APPEND objects "${object}")
    endforeach()
    list(GET objects 0 alpha_object)
    list(GET objects 1 beta_object)
    hash_file("${alpha_object}" alpha_hash)
    hash_file("${beta_object}" beta_hash)
    if(NOT alpha_hash STREQUAL beta_hash)
        message(FATAL_ERROR
            "external-header objects under two absolute locations differ: "
            "${alpha_hash} != ${beta_hash}")
    endif()
    message(STATUS
        "external-header object identical under two absolute SDK roots: ${alpha_hash}")
    return()
endif()

if(MODE STREQUAL "unmapped")
    prepare_setup("${setup_alpha_repo}" "${setup_alpha_sdk}")
    set(object "${WORK}/unmapped.${KRC_TARGET}.kro")
    file(REMOVE "${object}")
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}"
                "--source-root=${setup_alpha_repo}"
                -I "${setup_alpha_sdk}/include"
                "${setup_alpha_repo}/${relative_source}" -o "${object}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    if(result EQUAL 0)
        message(FATAL_ERROR
            "an unmapped external header compiled silently; the object would record "
            "the host path")
    endif()
    if(EXISTS "${object}")
        message(FATAL_ERROR "the refused build wrote an object: ${object}")
    endif()
    set(combined "${output}${error}")
    # The diagnostic must name the path the caller has to map, and the remedy.
    require_contains_text("${setup_alpha_sdk}" "${combined}")
    require_contains_text("covered by no --root-map" "${combined}")
    require_contains_text("add --root-map=" "${combined}")
    message(STATUS "an unmapped external header is refused and named")
    return()
endif()

if(MODE STREQUAL "opt-out")
    set(objects)
    foreach(setup IN ITEMS alpha beta)
        prepare_setup("${setup_${setup}_repo}" "${setup_${setup}_sdk}")
        set(object "${WORK}/${setup}.opt-out.${KRC_TARGET}.kro")
        file(REMOVE "${object}")
        execute_process(
            COMMAND "${KRC}" -c "--target=${KRC_TARGET}"
                    "--source-root=${setup_${setup}_repo}" "--record-absolute-paths"
                    -I "${setup_${setup}_sdk}/include"
                    "${setup_${setup}_repo}/${relative_source}" -o "${object}"
            RESULT_VARIABLE result
            OUTPUT_VARIABLE output
            ERROR_VARIABLE error)
        if(NOT result EQUAL 0)
            message(FATAL_ERROR
                "the ${setup} opted-out build failed (${result}):\n${output}${error}")
        endif()
        # The opt-out records the physical path, which is what makes the two
        # locations' bytes differ.
        require_bytes("${object}" "${setup_${setup}_sdk}")
        require_absent_bytes("${object}" "${external_token}/include/sdk/mathx.h")
        list(APPEND objects "${object}")
    endforeach()
    list(GET objects 0 alpha_object)
    list(GET objects 1 beta_object)
    hash_file("${alpha_object}" alpha_hash)
    hash_file("${beta_object}" beta_hash)
    if(alpha_hash STREQUAL beta_hash)
        message(FATAL_ERROR
            "the opted-out objects are identical; the row would not prove the "
            "historical host-dependent recording")
    endif()
    message(STATUS
        "the opt-out records the host path and the two locations differ: "
        "${alpha_hash} != ${beta_hash}")
    return()
endif()

if(MODE STREQUAL "relative")
    set(home "${WORK}/relative")
    file(REMOVE_RECURSE "${home}")
    file(MAKE_DIRECTORY "${home}/src" "${home}/sdk/include/sdk")
    file(COPY "${FIXTURE}" DESTINATION "${home}/src")
    file(WRITE "${home}/sdk/include/sdk/mathx.h" "${sdk_header}")
    set(plain "${home}/plain.${KRC_TARGET}.kro")
    set(governed "${home}/governed.${KRC_TARGET}.kro")
    file(REMOVE "${plain}" "${governed}")
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "${relative_source}"
                -I "sdk/include" -o "${plain}"
        WORKING_DIRECTORY "${home}"
        RESULT_VARIABLE plain_result
        OUTPUT_VARIABLE plain_output
        ERROR_VARIABLE plain_error)
    if(NOT plain_result EQUAL 0)
        message(FATAL_ERROR
            "the plain relative build failed:\n${plain_output}${plain_error}")
    endif()
    execute_process(
        COMMAND "${KRC}" -c "--target=${KRC_TARGET}" "--source-root=${home}"
                "--root-map=${home}/sdk=${external_token}" "${relative_source}"
                -I "sdk/include" -o "${governed}"
        WORKING_DIRECTORY "${home}"
        RESULT_VARIABLE governed_result
        OUTPUT_VARIABLE governed_output
        ERROR_VARIABLE governed_error)
    if(NOT governed_result EQUAL 0)
        message(FATAL_ERROR
            "the governed relative build failed:\n${governed_output}${governed_error}")
    endif()
    # A relative build is already portable: the policy must change neither the
    # bytes nor add a host root.
    require_absent_bytes("${governed}" "${home}")
    hash_file("${plain}" plain_hash)
    hash_file("${governed}" governed_hash)
    if(NOT plain_hash STREQUAL governed_hash)
        message(FATAL_ERROR
            "the policy changed a relative build: ${plain_hash} != ${governed_hash}")
    endif()
    message(STATUS "a relative-path build is unchanged: ${plain_hash}")
    return()
endif()

message(FATAL_ERROR
    "unknown MODE '${MODE}' (expected identity, unmapped, opt-out or relative)")
