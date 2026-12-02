cmake_minimum_required(VERSION 3.28)
project(kr216 VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KR216_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

# Needed before the target's INSTALL_INTERFACE include directory is spelled: a
# relative install destination is resolved against the install prefix, and an empty
# one is dropped from the exported target entirely.
include(GNUInstallDirs)

# In the merged tree the host layer and the compiler are in-tree targets. A
# standalone configure of this component still works: it finds the krcm package
# from an installed prefix instead of the sibling directory.
if(NOT TARGET krcm::display)
    find_package(krcm CONFIG REQUIRED)
endif()

# The host text display and the window/headless presentation are krcm targets now
# (migration P1 split them out of the compiler); the machine core links the display
# device, the emulator tool links the presenter.
option(KR216_DISPLAY "Build the emulator's presenter-backed display window (krcm::presenter)" ON)

# src/ is host code, built by the host toolchain. src216/ is guest code, compiled by
# `krc --target=kr216`, and is deliberately not part of this build: the boundary is
# which compiler builds the tree (migration §7.5).
set(SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckBoundary.cmake")
unset(SOURCE_ROOT)

add_library(kr216_warnings INTERFACE)
if(MSVC)
    target_compile_options(kr216_warnings INTERFACE /W4 /permissive- /Zc:__cplusplus)
    if(KR216_WARNINGS_AS_ERRORS)
        target_compile_options(kr216_warnings INTERFACE /WX)
    endif()
    # No build-host path in any artifact, so a debug record is the same whichever
    # host built it. /pathmap needs /experimental:deterministic or cl ignores it.
    target_compile_options(kr216_warnings INTERFACE
        /experimental:deterministic
        "/pathmap:${PROJECT_SOURCE_DIR}=/src")
else()
    target_compile_options(kr216_warnings INTERFACE -Wall -Wextra -Wpedantic -ffp-contract=off)
    if(KR216_WARNINGS_AS_ERRORS)
        target_compile_options(kr216_warnings INTERFACE -Werror)
    endif()
    target_compile_options(kr216_warnings INTERFACE
        "-ffile-prefix-map=${PROJECT_SOURCE_DIR}=/src"
        "-fdebug-prefix-map=${PROJECT_SOURCE_DIR}=/src")
endif()

# The guest tests need krc and krld. In the merged tree they are targets in this
# configure, so the rows are unconditional there; a standalone component configure
# resolves the sibling build tree instead.
option(KR216_BUILD_GUEST_TESTS "Build the guest program tests, which need krc and krld" ON)
set(KRC_EXECUTABLE "" CACHE FILEPATH "krc executable used by guest program tests (legacy alias)")
set(KRLD_EXECUTABLE "" CACHE FILEPATH "krld executable used by guest program tests (legacy alias)")
set(KRG_KRC "" CACHE FILEPATH "krc executable used by guest program tests")
set(KRG_KRLD "" CACHE FILEPATH "krld executable used by guest program tests")
set(KRG_LEGACY_KRC "${KRC_EXECUTABLE}")
set(KRG_LEGACY_KRLD "${KRLD_EXECUTABLE}")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/KrGuest.cmake")
if(TARGET krc)
    # Merged-tree build: the guest toolchain is the compiler in this configure.
    set(KRG_KRC "$<TARGET_FILE:krc>")
    set(KRG_KRLD "$<TARGET_FILE:krld>")
elseif(KR216_BUILD_GUEST_TESTS)
    krguest_find_toolchain()
endif()

enable_testing()
add_subdirectory(src)
add_subdirectory(tools)

# The KDBG adapter belongs to the machine it debugs.
add_subdirectory(src/adapter)

if(KR_WITH_DEBUGGER)
    add_library(kr216_embed STATIC
        "${CMAKE_CURRENT_SOURCE_DIR}/../../debugger/apps/demo/main.cpp")
    target_include_directories(kr216_embed PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/../../debugger/include")
    target_compile_definitions(kr216_embed PRIVATE KRDBG_HAVE_KR216=1)
    target_link_libraries(kr216_embed PRIVATE
        krdbg_kr216 krdbg_ui krdbg_host ${KRDBG_PLATFORM_TARGET}
        krc::toolchain krdbg_warnings kr216_warnings)
endif()

add_executable(kr216 src/entry.cpp)
target_link_libraries(kr216 PRIVATE krcm::app_entry kr216_app)

if(KR_WITH_DEBUGGER)
    target_link_libraries(kr216 PRIVATE kr216_embed)
endif()
install(TARGETS kr216 RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

add_subdirectory(tests)

# Guest code (src216/) is compiled by `krc --target=kr216`, never by this build. The
# target exists so the gap is explicit rather than silent: it names what is missing
# and fails until the compiler has a kr216 backend.
add_custom_target(guest
    COMMAND ${CMAKE_COMMAND} -E echo "guest: src216/ needs krc with --target=kr216, which this toolchain does not have yet"
    COMMAND ${CMAKE_COMMAND} -E false
    VERBATIM)

# Re-run the boundary check as a test too, so a cross-tree include fails even when a
# build directory was configured before the include was added.
add_test(NAME kr216_boundary
         COMMAND ${CMAKE_COMMAND} -DSOURCE_ROOT=${CMAKE_CURRENT_SOURCE_DIR}
                 -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckBoundary.cmake)
