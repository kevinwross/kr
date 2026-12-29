cmake_minimum_required(VERSION 3.28)
project(krdbg_surface VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KRDBG_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(KRDBG_BUILD_TESTS "Build the unit tests" ON)
set(KRDBG_PLATFORM "auto" CACHE STRING "Presenter: win32, sdl2, null, or auto")

if(KRDBG_PLATFORM STREQUAL "auto")
    if(WIN32)
        set(KRDBG_PLATFORM "win32")
    elseif(UNIX)
        set(KRDBG_PLATFORM "sdl2")
    else()
        set(KRDBG_PLATFORM "null")
    endif()
endif()

if(NOT KRDBG_PLATFORM MATCHES "^(win32|sdl2|null)$")
    message(FATAL_ERROR
        "KRDBG_PLATFORM must be win32, sdl2 or null; got '${KRDBG_PLATFORM}'")
endif()
if(KRDBG_PLATFORM STREQUAL "win32" AND NOT WIN32)
    message(FATAL_ERROR "KRDBG_PLATFORM=win32 requires Windows")
endif()
if(KRDBG_PLATFORM STREQUAL "sdl2" AND NOT UNIX)
    message(FATAL_ERROR "KRDBG_PLATFORM=sdl2 requires a Unix host")
endif()
message(STATUS "krdbg presenter: ${KRDBG_PLATFORM}")


# In the merged tree the compiler is an in-tree target; a standalone configure of
# this component finds the packages instead.
if(NOT TARGET krc::toolchain)
    find_package(krc-toolchain CONFIG REQUIRED)
endif()
if(NOT TARGET krc::debug)
    find_package(krc-debug CONFIG REQUIRED)
endif()

add_library(krdbg_warnings INTERFACE)
if(MSVC)
    target_compile_options(krdbg_warnings INTERFACE /W4 /permissive- /Zc:__cplusplus)
    if(KRDBG_WARNINGS_AS_ERRORS)
        target_compile_options(krdbg_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(krdbg_warnings INTERFACE -Wall -Wextra -Wpedantic)
    if(KRDBG_WARNINGS_AS_ERRORS)
        target_compile_options(krdbg_warnings INTERFACE -Werror)
    endif()
    # Keep font rasterization byte-identical between compilers: no fused
    # multiply-add in the golden path.
    target_compile_options(krdbg_warnings INTERFACE -ffp-contract=off)
endif()

# krdbg_core owns the neutral session and the fake target. It never includes a
# VM header or a platform header.
add_library(krdbg_core STATIC
    ../src/core/session.cpp
    ../src/core/debug_info.cpp
    ../src/core/disassembly.cpp
    ../src/core/settings_json.cpp
    ../src/core/settings_host.cpp
    ../src/core/tool_settings.cpp
    ../src/core/variables.cpp
    ../src/core/fake_target.cpp
    ../src/core/fake_debug_info.cpp
    ../src/core/io_log.cpp
)
target_include_directories(krdbg_core
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../include"
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../src/core"
)
target_link_libraries(krdbg_core PRIVATE krdbg_warnings)
# The adapter table lives in the compiler's headers, and every part of krdbg that
# names a target should read that table rather than carry its own copy.
target_link_libraries(krdbg_core PUBLIC krc::toolchain)

# Host-side process and build chain. It runs installed krc/krld; no compiler
# code is linked into krdbg.
add_library(krdbg_host STATIC
    ../src/host/process.cpp
    ../src/host/build_chain.cpp
)
target_include_directories(krdbg_host
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../include"
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../src/host"
)
target_link_libraries(krdbg_host PUBLIC krdbg_core krc::toolchain PRIVATE krdbg_warnings)

# KDBG translation. The decoder is the compiler's krc::debug target; only
# src/kdbg and tests/test_kdbg.cpp include krc/debug/kdbg.h, and only they see a
# KdbgImage (the test builds records no compiler path emits yet).
add_library(krdbg_kdbg STATIC ../src/kdbg/kdbg.cpp)
target_include_directories(krdbg_kdbg
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../include")
target_link_libraries(krdbg_kdbg
    PUBLIC krdbg_core krc::debug PRIVATE krdbg_warnings)

# Each adapter is built when its machine core is in this configure. The cores are
# linked, never compiled: a debugger that rebuilt a VM would drift from the
# emulator it debugs (D4 of the build cleanup plan).
if(TARGET kr32_core)
    set(KRDBG_KR32_ADAPTER ON)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/adapters/kr32")
endif()

if(TARGET kr216_core)
    set(KRDBG_KR216_ADAPTER ON)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/adapters/kr216")
endif()

if(TARGET kr232_core)
    set(KRDBG_KR232_ADAPTER ON)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/adapters/kr232")
endif()
add_library(krdbg_ui STATIC
    ../src/ui/canvas.cpp
    ../src/ui/embedded_fonts.cpp
    ../src/ui/surface.cpp
)
target_include_directories(krdbg_ui
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src/ui"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/stb"
)
target_link_libraries(krdbg_ui PUBLIC krdbg_core PRIVATE krdbg_warnings)

# The null presenter always exists: tests link it regardless of the presenter
# the application uses.
add_library(krdbg_platform_null STATIC ../src/platform/null/window.cpp)
target_include_directories(krdbg_platform_null
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../include")
target_link_libraries(krdbg_platform_null
    PUBLIC krdbg_ui PRIVATE krdbg_warnings)

if(KRDBG_PLATFORM STREQUAL "win32")
    add_library(krdbg_platform_win32 STATIC ../src/platform/win32/window.cpp)
    target_include_directories(krdbg_platform_win32
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../include")
    target_link_libraries(krdbg_platform_win32
        PUBLIC krdbg_ui PRIVATE krdbg_warnings user32 gdi32)
    set(KRDBG_PLATFORM_TARGET krdbg_platform_win32)
elseif(KRDBG_PLATFORM STREQUAL "sdl2")
    find_package(SDL2 CONFIG QUIET)
    if(SDL2_FOUND AND TARGET SDL2::SDL2)
        set(KRDBG_SDL2_TARGET SDL2::SDL2)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
        set(KRDBG_SDL2_TARGET PkgConfig::SDL2)
    endif()
    add_library(krdbg_platform_sdl2 STATIC ../src/platform/sdl2/window.cpp)
    target_include_directories(krdbg_platform_sdl2
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../include")
    target_link_libraries(krdbg_platform_sdl2
        PUBLIC krdbg_ui ${KRDBG_SDL2_TARGET} PRIVATE krdbg_warnings)
    set(KRDBG_PLATFORM_TARGET krdbg_platform_sdl2)
else()
    set(KRDBG_PLATFORM_TARGET krdbg_platform_null)
endif()

# A cache entry because the debugger component is a sibling directory and its
# scope cannot see this one.
set(KRDBG_PLATFORM_TARGET "${KRDBG_PLATFORM_TARGET}" CACHE INTERNAL
    "The window layer the debugger applications link" FORCE)
