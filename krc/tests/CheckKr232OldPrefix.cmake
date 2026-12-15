# Simulates a toolchain prefix staged before the KR232 far-call package copies
# existed: the narrow packages and the full-runtime sources are present, but
# PACKAGES/debug-runtime/far is not. BuildAndRunKr232's full-runtime path must
# fail with that directory named and a "refresh the toolchain prefix" message,
# not silently link the narrow packages and overflow a rel16 call.
#
# Required: KRC, KRLD, VM, CRT0, SOURCE, NARROW_PACKAGES, WORK
cmake_minimum_required(VERSION 3.25)

foreach(required KRC KRLD VM CRT0 SOURCE NARROW_PACKAGES WORK)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
foreach(file KRC KRLD VM CRT0 SOURCE)
    if(NOT EXISTS "${${file}}")
        message(FATAL_ERROR "${file} does not exist: ${${file}}")
    endif()
endforeach()
if(NOT IS_DIRECTORY "${NARROW_PACKAGES}")
    message(FATAL_ERROR "NARROW_PACKAGES is not a directory: ${NARROW_PACKAGES}")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/old/lib/debug-runtime")

file(GLOB narrow_packages "${NARROW_PACKAGES}/*.kro")
if(narrow_packages STREQUAL "")
    message(FATAL_ERROR "no narrow package objects in ${NARROW_PACKAGES}")
endif()
foreach(package IN LISTS narrow_packages)
    file(COPY "${package}" DESTINATION "${WORK}/old/lib")
endforeach()
foreach(runtime IN ITEMS fileio_full.s libc_full.c eh.s)
    # The old prefix carried the full-runtime sources; it only predates the
    # far-call copies.
    if(EXISTS "${NARROW_PACKAGES}/debug-runtime/${runtime}")
        file(COPY "${NARROW_PACKAGES}/debug-runtime/${runtime}"
             DESTINATION "${WORK}/old/lib/debug-runtime")
    endif()
endforeach()
if(EXISTS "${WORK}/old/lib/debug-runtime/far")
    message(FATAL_ERROR "the simulated old prefix unexpectedly has a far directory")
endif()

execute_process(
    COMMAND "${CMAKE_COMMAND}"
            "-DKRC=${KRC}"
            "-DKRLD=${KRLD}"
            "-DVM=${VM}"
            "-DCRT0=${CRT0}"
            "-DSOURCE=${SOURCE}"
            "-DPACKAGES=${WORK}/old/lib"
            "-DFAR_PACKAGES=ON"
            "-DFAR_CALLS=ON"
            "-DWORK=${WORK}/build"
            "-DEXPECT_EXIT=0"
            -P "${CMAKE_CURRENT_LIST_DIR}/../cmake/BuildAndRunKr232.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(result EQUAL 0)
    message(FATAL_ERROR
        "a full-runtime far-call build succeeded against an old prefix without "
        "debug-runtime/far:\n${output}${error}")
endif()
if(NOT error MATCHES "far-call packages")
    message(FATAL_ERROR
        "the old-prefix failure does not name the missing far-call packages:\n${output}${error}")
endif()
if(NOT error MATCHES "debug-runtime/far")
    message(FATAL_ERROR
        "the old-prefix failure does not name debug-runtime/far:\n${output}${error}")
endif()
if(NOT error MATCHES "refresh the toolchain prefix")
    message(FATAL_ERROR
        "the old-prefix failure does not tell the user to refresh the prefix:\n${output}${error}")
endif()
message(STATUS "old prefix without debug-runtime/far fails explicitly: ${error}")
