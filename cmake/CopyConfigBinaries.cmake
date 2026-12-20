# Copies the shipped executables into the tree's canonical output directory:
#   Release -> <repo>/bin
#   Debug   -> <repo>/bin/debug
# Other configurations do not write. The root kr_bin target passes the
# configuration, the target files and the base directory.
if(NOT DEFINED CONFIG OR NOT DEFINED SOURCES OR NOT DEFINED BIN_DIR)
    message(FATAL_ERROR "CopyConfigBinaries: CONFIG, SOURCES and BIN_DIR are required")
endif()
if(CONFIG STREQUAL "Release")
    set(_dest "${BIN_DIR}")
elseif(CONFIG STREQUAL "Debug")
    set(_dest "${BIN_DIR}/debug")
else()
    return()
endif()
file(MAKE_DIRECTORY "${_dest}")
foreach(_source IN LISTS SOURCES)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_source}" "${_dest}"
        RESULT_VARIABLE _result)
    if(NOT _result EQUAL 0)
        message(FATAL_ERROR "CopyConfigBinaries: cannot copy ${_source} to ${_dest}")
    endif()
endforeach()

# A collection is a working toolchain root: the in-VM debugger builds a source with
# the krc/krld beside it and the target sysroot under share/krc/sysroot.
if(DEFINED SYSROOT AND NOT SYSROOT STREQUAL "" AND EXISTS "${SYSROOT}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
                "${SYSROOT}" "${_dest}/share/krc/sysroot"
        RESULT_VARIABLE _sysroot_result)
    if(NOT _sysroot_result EQUAL 0)
        message(FATAL_ERROR "CopyConfigBinaries: cannot stage ${SYSROOT}")
    endif()
endif()

# Per-target option catalogs and their catalog-relative assets travel beside the
# sysroot so a collection is a complete toolchain root for the debugger/project
# workflow. They are source assets: no build step generates them.
if(DEFINED KRC_TARGETS AND NOT KRC_TARGETS STREQUAL "" AND EXISTS "${KRC_TARGETS}")
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
                "${KRC_TARGETS}" "${_dest}/share/krc/targets"
        RESULT_VARIABLE _targets_result)
    if(NOT _targets_result EQUAL 0)
        message(FATAL_ERROR "CopyConfigBinaries: cannot stage ${KRC_TARGETS}")
    endif()
endif()
