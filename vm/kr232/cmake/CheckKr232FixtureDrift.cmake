# Rebuilds every kr232 fixture with the canonical builder and compares it byte for
# byte with the image the build produced. G-019: one builder, one drift row, so a
# fixture cannot silently come from a second toolchain path.
#
# Required: KRC, ROOT, RUNTIME, BUILT, WORK

foreach(required KRC ROOT RUNTIME BUILT WORK)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
execute_process(
    COMMAND "${CMAKE_COMMAND}"
            "-DROOT=${ROOT}"
            "-DKRC=${KRC}"
            "-DRUNTIME=${RUNTIME}"
            "-DOUT=${WORK}"
            -P "${ROOT}/cmake/BuildKr232Fixtures.cmake"
    RESULT_VARIABLE rebuilt ERROR_VARIABLE rebuild_error)
if(NOT rebuilt EQUAL 0)
    message(FATAL_ERROR "rebuilding the fixtures failed:\n${rebuild_error}")
endif()

file(GLOB images "${BUILT}/*.kr232" "${BUILT}/*.bin")
list(LENGTH images count)
if(count LESS 10)
    message(FATAL_ERROR "expected the built fixture set, found ${count} image(s) in ${BUILT}")
endif()
if(NOT EXISTS "${WORK}/kernel.kr232")
    message(FATAL_ERROR "the canonical builder did not produce kernel.kr232")
endif()

foreach(image IN LISTS images)
    get_filename_component(name "${image}" NAME)
    set(rebuilt_image "${WORK}/${name}")
    if(NOT EXISTS "${rebuilt_image}")
        message(FATAL_ERROR "the canonical builder did not produce ${name}")
    endif()
    file(SHA256 "${image}" built_hash)
    file(SHA256 "${rebuilt_image}" rebuilt_hash)
    if(NOT built_hash STREQUAL rebuilt_hash)
        message(FATAL_ERROR
            "${name} does not match a rebuild from source: the fixture and the builder have drifted (G-019)")
    endif()
endforeach()
message(STATUS "all ${count} fixtures rebuild byte-identically through krc image")
