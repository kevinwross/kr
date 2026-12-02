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
