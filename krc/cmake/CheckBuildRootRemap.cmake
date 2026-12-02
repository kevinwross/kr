# The compile-time build-root remap (ADR 0020): one source is copied under two
# different absolute roots, compiled with `krc -c --source-root=<that root>`, and
# the results must be byte-identical because the recorded path is the same
# root-relative path in both.
#
# MODE selects what is proven:
#
#   object   - the two `.kro` objects compared, and each object's bytes checked
#              to carry the relative path and no absolute root
#   image    - each object linked into an image with the same root passed to the
#              link-time rewrite as well, proving the two rewrites compose; the
#              KDBG dump must name the relative path and no root
#   relative - a build from a relative source path, with and without the option,
#              must be byte-identical: an already-portable build is untouched
#
# Required: KRC, SOURCE, WORK, MODE. Optional: KRC_TARGET (default kr32) and, for
# relative mode, ROOT, WORKING_DIRECTORY and RELATIVE_SOURCE.

if(NOT DEFINED KRC OR NOT DEFINED SOURCE OR NOT DEFINED WORK OR NOT DEFINED MODE)
    message(FATAL_ERROR "CheckBuildRootRemap.cmake requires KRC, SOURCE, WORK, MODE")
endif()
if(NOT DEFINED KRC_TARGET OR KRC_TARGET STREQUAL "")
    set(KRC_TARGET kr32)
endif()

function(hash_file path out)
    file(SHA256 "${path}" value)
    set("${out}" "${value}" PARENT_SCOPE)
endfunction()

function(require_relative_and_no_root file root relative)
    file(READ "${file}" content HEX)
    string(HEX "${root}" root_hex)
    string(HEX "${relative}" relative_hex)
    string(FIND "${content}" "${root_hex}" root_position)
    if(NOT root_position EQUAL -1)
        message(FATAL_ERROR "${file} still carries the absolute root ${root}")
    endif()
    string(FIND "${content}" "${relative_hex}" relative_position)
    if(relative_position EQUAL -1)
        message(FATAL_ERROR
                "${file} does not carry the relative source path ${relative}")
    endif()
endfunction()

if(MODE STREQUAL "relative")
    if(NOT DEFINED ROOT OR NOT DEFINED WORKING_DIRECTORY OR NOT DEFINED RELATIVE_SOURCE)
        message(FATAL_ERROR
                "relative mode requires ROOT, WORKING_DIRECTORY and RELATIVE_SOURCE")
    endif()
    set(plain "${WORK}/relative-plain.kro")
    set(rooted "${WORK}/relative-rooted.kro")
    file(MAKE_DIRECTORY "${WORK}")
    file(REMOVE "${plain}" "${rooted}")
    execute_process(
        COMMAND "${KRC}" -c --target=${KRC_TARGET} "${RELATIVE_SOURCE}" -o "${plain}"
        WORKING_DIRECTORY "${WORKING_DIRECTORY}"
        RESULT_VARIABLE plain_result)
    if(NOT plain_result EQUAL 0)
        message(FATAL_ERROR "the relative build without --source-root failed")
    endif()
    execute_process(
        COMMAND "${KRC}" -c --target=${KRC_TARGET} "--source-root=${ROOT}"
                "${RELATIVE_SOURCE}" -o "${rooted}"
        WORKING_DIRECTORY "${WORKING_DIRECTORY}"
        RESULT_VARIABLE rooted_result)
    if(NOT rooted_result EQUAL 0)
        message(FATAL_ERROR "the relative build with --source-root failed")
    endif()
    hash_file("${plain}" plain_hash)
    hash_file("${rooted}" rooted_hash)
    file(REMOVE "${plain}" "${rooted}")
    if(NOT plain_hash STREQUAL rooted_hash)
        message(FATAL_ERROR
            "a relative-path build changed when --source-root was added: "
            "${plain_hash} != ${rooted_hash}")
    endif()
    message(STATUS "relative-path build unchanged: ${plain_hash}")
    return()
endif()

# The source path under each root is the same, so both record `src/<name>`.
get_filename_component(source_name "${SOURCE}" NAME)
set(relative_source "src/${source_name}")

set(objects)
set(images)
foreach(root_name IN ITEMS root-alpha root-beta)
    set(root "${WORK}/${root_name}")
    file(REMOVE_RECURSE "${root}")
    file(MAKE_DIRECTORY "${root}/src")
    file(COPY "${SOURCE}" DESTINATION "${root}/src")
    set(object "${root}/prog.${KRC_TARGET}.kro")
    execute_process(
        COMMAND "${KRC}" -c --target=${KRC_TARGET} "--source-root=${root}"
                "${root}/${relative_source}" -o "${object}"
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "krc failed under ${root_name}")
    endif()
    require_relative_and_no_root("${object}" "${root}" "${relative_source}")
    list(APPEND objects "${object}")

    if(MODE STREQUAL "image")
        set(image "${root}/prog.${KRC_TARGET}")
        # The same root reaches the link-time rewrite too: the object's paths are
        # already relative, so the linker must leave them alone (the composition
        # rule ADR 0020 records).
        execute_process(
            COMMAND "${KRC}" image --target=${KRC_TARGET} --entry=main
                    "--source-root=${root}" "${object}" -o "${image}"
            RESULT_VARIABLE link_result)
        if(NOT link_result EQUAL 0)
            message(FATAL_ERROR "krc image failed under ${root_name}")
        endif()
        execute_process(
            COMMAND "${KRC}" --dump-symbols "${image}"
            RESULT_VARIABLE dump_result
            OUTPUT_VARIABLE dump
            ERROR_VARIABLE dump_error)
        if(NOT dump_result EQUAL 0)
            message(FATAL_ERROR "krc --dump-symbols failed: ${dump_error}")
        endif()
        string(FIND "${dump}" "${root}" root_position)
        if(NOT root_position EQUAL -1)
            message(FATAL_ERROR
                    "the image still carries the absolute root ${root}: ${dump}")
        endif()
        string(FIND "${dump}" "${relative_source}" relative_position)
        if(relative_position EQUAL -1)
            message(FATAL_ERROR
                    "the image does not record the relative source path "
                    "${relative_source}: ${dump}")
        endif()
        list(APPEND images "${image}")
    endif()
endforeach()

list(GET objects 0 first_object)
list(GET objects 1 second_object)
hash_file("${first_object}" first_hash)
hash_file("${second_object}" second_hash)
if(NOT first_hash STREQUAL second_hash)
    message(FATAL_ERROR
        "objects under two absolute roots differ: ${first_hash} != ${second_hash}")
endif()
if(MODE STREQUAL "image")
    list(GET images 0 first_image)
    list(GET images 1 second_image)
    hash_file("${first_image}" first_hash)
    hash_file("${second_image}" second_hash)
    if(NOT first_hash STREQUAL second_hash)
        message(FATAL_ERROR
            "images under two absolute roots differ: ${first_hash} != ${second_hash}")
    endif()
endif()
message(STATUS "${MODE} identical under two absolute roots: ${first_hash}")
