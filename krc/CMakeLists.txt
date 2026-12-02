cmake_minimum_required(VERSION 3.25)

project(KRCompiler VERSION 0.2.0 LANGUAGES CXX)

# Build provenance for krc --version: an image can say which compiler built it
# only if the compiler can say what it is. The revision is optional -- a source
# tree without git still builds, and says "unknown" rather than guessing.
execute_process(
    COMMAND git rev-parse --short HEAD
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    OUTPUT_VARIABLE KRC_BUILD_REVISION
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
if(NOT KRC_BUILD_REVISION)
    set(KRC_BUILD_REVISION "unknown")
endif()
if(CMAKE_BUILD_TYPE)
    set(KRC_BUILD_TYPE "${CMAKE_BUILD_TYPE}")
elseif(CMAKE_CONFIGURATION_TYPES)
    # A multi-config generator has no single configuration to name; the binary
    # reports the one it was built for, and the stamp says so.
    string(REPLACE ";" "/" KRC_CONFIG_LIST "${CMAKE_CONFIGURATION_TYPES}")
    set(KRC_BUILD_TYPE "multi-config ${KRC_CONFIG_LIST}")
else()
    set(KRC_BUILD_TYPE "unspecified")
endif()
set(KRC_BUILD_COMPILER "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
string(CONFIGURE
    "#pragma once\n\n#define KRC_BUILD_REVISION \"@KRC_BUILD_REVISION@\"\n#define KRC_BUILD_COMPILER \"@KRC_BUILD_COMPILER@\"\n"
    KRC_BUILD_STAMP_CONTENT @ONLY)
file(WRITE "${CMAKE_BINARY_DIR}/generated/krc/version_stamp.h" "${KRC_BUILD_STAMP_CONTENT}")
# Every tool that reports its version reads the stamp, so the directory is on the
# include path of the whole build rather than of one target at a time.
include_directories("${CMAKE_BINARY_DIR}/generated")
# The configuration is a per-configuration fact, so it travels as a generator
# expression rather than being frozen into the generated header: a multi-config
# generator has no CMAKE_BUILD_TYPE at configure time to freeze.
add_compile_definitions($<$<COMPILE_LANGUAGE:CXX>:KRC_BUILD_TYPE="$<CONFIG>">)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/host/bin")
foreach(config Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER "${config}" config_upper)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${config_upper} "${CMAKE_BINARY_DIR}/host/bin/${config}")
endforeach()

set(KRC_STAGE_DIR "${CMAKE_BINARY_DIR}/stage")
set(KRC_STAGE_SYSROOT "${KRC_STAGE_DIR}/sysroot")
set(KRC_STAGE_RUNTIME "${KRC_STAGE_SYSROOT}/kr32/lib")
set(KRC_STAGE_RUNTIME_KR16 "${KRC_STAGE_SYSROOT}/kr16/lib")
set(KRC_STAGE_RUNTIME_KR232 "${KRC_STAGE_SYSROOT}/kr232/lib")
set(KRC_TEST_OUTPUT_DIR "${KRC_STAGE_DIR}/tests")
file(MAKE_DIRECTORY "${KRC_TEST_OUTPUT_DIR}")

include(cmake/CompilerWarnings.cmake)
include(cmake/Sanitizers.cmake)
include(cmake/Determinism.cmake)

option(KRC_BUILD_TESTS "Build the KRCompiler test suite" ON)
option(KRC_BUILD_TOOLS "Build krc, krld, and the fixture extractor" ON)
option(KRC_BUILD_TARGET_RUNTIME "Build target runtime objects with krc" ON)

# The presenter's platform window backend (ADR 0074). The null backend is always
# built; exactly one platform backend is added. Windows uses Win32 and ships no
# SDL2 DLL, so the option is forced off there. The installed Linux package always
# carries the SDL2 backend: turning the option off there produces a headless-only
# source build and no krc-presenter install, because that combination would not
# be the decided package.
if(WIN32)
    set(_krc_presenter_sdl2_default OFF)
else()
    set(_krc_presenter_sdl2_default ON)
endif()
option(KRC_PRESENTER_SDL2
       "Build the SDL2 presenter window backend (required by the Linux install)"
       ${_krc_presenter_sdl2_default})

# The cross-host build gate (ADR 0020). A build that names its sources by
# absolute path records that path in every staged runtime object and in every
# linked image, so `libkrcrt.kro` and the images differ between a Windows and a
# Linux checkout of the same revision. This option makes the build pass the
# recorded-path options to the `krc` invocations that produce those artifacts:
# repository paths are recorded relative to the source tree, and headers reached
# through the staged sysroot record the stable token `KRC_SYSROOT_TOKEN` instead
# of an absolute root. Executable bytes and section layout are unchanged; only the
# path strings inside `.debug_info`/`.debug_line` and the debug-label hashes that
# cover them change, so a build with the option off reproduces the historical
# bytes. ON by default because the staged artifacts are what the build ships and
# what the gate compares.
option(KRC_BUILD_PATH_REMAP
       "Record staged-runtime and linked-image debug paths portably (ADR 0020)" ON)
set(KRC_SYSROOT_TOKEN "sysroot" CACHE STRING
    "Recorded prefix for headers reached through the staged sysroot (ADR 0020)")
set(KRC_BUILD_PATH_REMAP_ARGS)
if(KRC_BUILD_PATH_REMAP)
    list(APPEND KRC_BUILD_PATH_REMAP_ARGS
         "--source-root=${CMAKE_SOURCE_DIR}"
         "--root-map=${KRC_STAGE_SYSROOT}=${KRC_SYSROOT_TOKEN}")
endif()

# Executed tests need a KR32 VM. A copy kept in this tree is preferred over the
# sibling checkout, because sibling agents rebuild and run their own binaries in
# those directories, so a test that launches one there can be killed mid-run. The
# copy lives in `vm/`, not under `build/`: `build/` is deleted for a clean gate and
# the binaries are not reproducible from this tree, so a gate that removed them
# would silently drop the executed tests while the suite stayed green. `build/vm/`
# is read after `vm/` so a checkout that still keeps the copies there keeps
# working. The lookup uses the host's executable suffix, so a Windows host picks up
# `krc_kr32.exe` and a Linux host `krc_kr32`; both then run the executed tests
# instead of leaving them unregistered. The sibling fallbacks are Windows builds
# and are tried only there. An empty result still registers no run tests, which
# keeps a host without a VM green.
set(KRC_KR32_VM "" CACHE FILEPATH "Path to a kr32 VM binary for the executed tests")
if(NOT KRC_KR32_VM)
    foreach(_krc_vm_dir IN ITEMS
            "${CMAKE_CURRENT_SOURCE_DIR}/vm"
            "${CMAKE_CURRENT_SOURCE_DIR}/build/vm")
        if(NOT KRC_KR32_VM AND EXISTS "${_krc_vm_dir}/krc_kr32${CMAKE_EXECUTABLE_SUFFIX}")
            set(KRC_KR32_VM "${_krc_vm_dir}/krc_kr32${CMAKE_EXECUTABLE_SUFFIX}"
                CACHE FILEPATH "Path to a kr32 VM binary for the executed tests" FORCE)
        endif()
    endforeach()
    if(WIN32 AND NOT KRC_KR32_VM)
        set(_krc_sibling_vm "${CMAKE_CURRENT_SOURCE_DIR}/../kr32/build/windows-msvc/Debug/kr32.exe")
        if(EXISTS "${_krc_sibling_vm}")
            set(KRC_KR32_VM "${_krc_sibling_vm}" CACHE FILEPATH
                "Path to a kr32 VM binary for the executed tests" FORCE)
        endif()
    endif()
endif()

# The KR16 VM comes from the same place by the same rule. Its `vm` command takes
# an image and reports the program's exit status, so one runner script covers both
# targets.
set(KRC_KR16_VM "" CACHE FILEPATH "Path to a kr16 VM binary for the executed tests")
if(NOT KRC_KR16_VM)
    foreach(_krc_vm_dir IN ITEMS
            "${CMAKE_CURRENT_SOURCE_DIR}/vm"
            "${CMAKE_CURRENT_SOURCE_DIR}/build/vm")
        if(NOT KRC_KR16_VM AND EXISTS "${_krc_vm_dir}/krc_kr16${CMAKE_EXECUTABLE_SUFFIX}")
            set(KRC_KR16_VM "${_krc_vm_dir}/krc_kr16${CMAKE_EXECUTABLE_SUFFIX}"
                CACHE FILEPATH "Path to a kr16 VM binary for the executed tests" FORCE)
        endif()
    endforeach()
    if(WIN32 AND NOT KRC_KR16_VM)
        foreach(_krc_sibling_vm IN ITEMS
                "${CMAKE_CURRENT_SOURCE_DIR}/../kr16/build/windows-ninja/kr16.exe"
                "${CMAKE_CURRENT_SOURCE_DIR}/../kr16/build/shell-debug/kr16.exe")
            if(NOT KRC_KR16_VM AND EXISTS "${_krc_sibling_vm}")
                set(KRC_KR16_VM "${_krc_sibling_vm}" CACHE FILEPATH
                    "Path to a kr16 VM binary for the executed tests" FORCE)
            endif()
        endforeach()
    endif()
endif()

# The kr232 emulator is the sibling repository's `kr232`, by the same rule as
# the other two: a copy kept in this tree is preferred, the sibling checkout is a
# Windows-only fallback, and an empty result registers no run test so a host
# without the emulator stays green.
set(KRC_KR232_VM "" CACHE FILEPATH "Path to a kr232 VM binary for the executed tests")
set(KRC_KR232_BLANK_IMAGE
    "${CMAKE_CURRENT_SOURCE_DIR}/../kr232/tests/fixtures/blank-flip.kr232"
    CACHE FILEPATH "A program that commits the surface without drawing: no drawing golden may equal its frame")
if(NOT KRC_KR232_VM)
    foreach(_krc_vm_dir IN ITEMS
            "${CMAKE_CURRENT_SOURCE_DIR}/vm"
            "${CMAKE_CURRENT_SOURCE_DIR}/build/vm")
        if(NOT KRC_KR232_VM AND EXISTS "${_krc_vm_dir}/kr232${CMAKE_EXECUTABLE_SUFFIX}")
            set(KRC_KR232_VM "${_krc_vm_dir}/kr232${CMAKE_EXECUTABLE_SUFFIX}"
                CACHE FILEPATH "Path to a kr232 VM binary for the executed tests" FORCE)
        endif()
    endforeach()
    if(WIN32 AND NOT KRC_KR232_VM)
        set(_krc_sibling_vm
            "${CMAKE_CURRENT_SOURCE_DIR}/../kr232/build/windows-msvc/kr232.exe")
        if(EXISTS "${_krc_sibling_vm}")
            set(KRC_KR232_VM "${_krc_sibling_vm}" CACHE FILEPATH
                "Path to a kr232 VM binary for the executed tests" FORCE)
        endif()
    endif()
endif()

# The kr216 emulator is the sibling repository's `kr216-emu` build output, by the
# same rule as the others: a copy kept in this tree is preferred, the sibling
# checkout is a Windows-only fallback, and an empty result registers no run test so
# a host without the emulator stays green.
set(KRC_KR216_VM "" CACHE FILEPATH "Path to a kr216 emulator binary for the executed tests")
if(NOT KRC_KR216_VM)
    foreach(_krc_vm_dir IN ITEMS
            "${CMAKE_CURRENT_SOURCE_DIR}/vm"
            "${CMAKE_CURRENT_SOURCE_DIR}/build/vm")
        if(NOT KRC_KR216_VM AND EXISTS "${_krc_vm_dir}/kr216${CMAKE_EXECUTABLE_SUFFIX}")
            set(KRC_KR216_VM "${_krc_vm_dir}/kr216${CMAKE_EXECUTABLE_SUFFIX}"
                CACHE FILEPATH "Path to a kr216 emulator binary for the executed tests" FORCE)
        endif()
    endforeach()
    if(WIN32 AND NOT KRC_KR216_VM)
        foreach(_krc_sibling_vm IN ITEMS
                "${CMAKE_CURRENT_SOURCE_DIR}/../kr216/build/windows-msvc-debug/tools/kr216-emu/Debug/kr216.exe"
                "${CMAKE_CURRENT_SOURCE_DIR}/../kr216/build/windows-msvc-release/tools/kr216-emu/Release/kr216.exe")
            if(NOT KRC_KR216_VM AND EXISTS "${_krc_sibling_vm}")
                set(KRC_KR216_VM "${_krc_sibling_vm}" CACHE FILEPATH
                    "Path to a kr216 emulator binary for the executed tests" FORCE)
            endif()
        endforeach()
    endif()
endif()

# The disassembler that reads a kr232 image back. The round-trip and frame rows
# need it, and the tests treat a configured emulator without one as an error
# rather than silently registering fewer rows. It defaults to `kr232-dis` beside
# the emulator, which is where the kr232 build puts it.
set(KRC_KR232_DIS "" CACHE FILEPATH "Path to a kr232 disassembler for the round-trip tests")
if(NOT KRC_KR232_DIS AND KRC_KR232_VM)
    get_filename_component(_krc_kr232_dir "${KRC_KR232_VM}" DIRECTORY)
    if(EXISTS "${_krc_kr232_dir}/kr232-dis${CMAKE_EXECUTABLE_SUFFIX}")
        set(KRC_KR232_DIS "${_krc_kr232_dir}/kr232-dis${CMAKE_EXECUTABLE_SUFFIX}"
            CACHE FILEPATH "Path to a kr232 disassembler for the round-trip tests" FORCE)
    endif()
endif()

# The implementation is an object library, not an installable target. The public
# surface is `krc::toolchain`, whose archive carries these objects; `krc_impl`
# never appears in the exported package.
add_library(krc_impl OBJECT
    src/asm/kro_writer.cpp
    src/asm/kr32_assembler.cpp
    src/asm/kr32_encoder.cpp
    src/asm/kr16_encoder.cpp
    src/asm/kr216_encoder.cpp
    src/asm/kr16_assembler.cpp
    src/asm/kr16_object.cpp
    src/asm/kr216_object.cpp
    src/backend/kr32_backend.cpp
    src/backend/kr16_backend.cpp
    src/backend/kr216_backend.cpp
    src/backend/machine_ir.cpp
    src/backend/machine_liveness.cpp
    src/backend/machine_cfg.cpp
    src/backend/kr232_backend.cpp
    src/backend/kr232_cfg.cpp
    src/backend/kr232_descriptor.cpp
    src/asm/kr232_assembler.cpp
    src/asm/kr232_encoder.cpp
    src/asm/kr232_object.cpp
    src/image/k232.cpp
    src/linker/kr232_image.cpp
    src/asm/kr232_parser.cpp
    src/backend/kr32_descriptor.cpp
    src/backend/peephole.cpp
    src/backend/register_allocator.cpp
    src/frontend/ast.cpp
    src/linker/kro_object.cpp
    src/linker/kr16_image.cpp
    src/linker/kr216_image.cpp
    src/linker/archive.cpp
    src/linker/linker.cpp
    src/frontend/diagnostics.cpp
    src/frontend/lexer.cpp
    src/frontend/parser.cpp
    src/frontend/preprocessor.cpp
    src/frontend/sema.cpp
    src/frontend/source_manager.cpp
    src/frontend/types.cpp
    src/ir/ir.cpp
    src/ir/mem2reg.cpp
    src/ir/passes.cpp
    src/ir/inline.cpp
    src/irgen/c_irgen.cpp
    src/irgen/c_irgen_expressions.cpp
    src/irgen/c_irgen_setup.cpp
    src/target/sysroot_bits.cpp
    src/target/target.cpp
)
target_include_directories(krc_impl PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_BINARY_DIR}/generated")
target_include_directories(krc_impl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(krc_impl PUBLIC cxx_std_20)
krc_apply_warnings(krc_impl)
krc_apply_sanitizers(krc_impl)

# `krc::debug` is the KDBG reader/writer and depends only on the standard
# library, so a host that only decodes images links it alone.
add_library(krc_debug STATIC
    src/debug/kdbg.cpp
)
add_library(krc::debug ALIAS krc_debug)
set_target_properties(krc_debug PROPERTIES
    OUTPUT_NAME krc-debug
    EXPORT_NAME debug
)
target_include_directories(krc_debug PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(krc_debug PUBLIC cxx_std_20)
krc_apply_warnings(krc_debug)
krc_apply_sanitizers(krc_debug)

# `krc::display` is the shared host display device and framebuffer core
# (docs/display-abi.md). It depends only on the standard library, so a VM or a
# debugger links it without the compiler. The guest side of the same ABI lives
# in the target runtimes and the common sysroot header.
add_library(krc_display STATIC
    src/display/display_service.cpp
    src/display/surface.cpp
    src/display/text_display.cpp
)
add_library(krc::display ALIAS krc_display)
set_target_properties(krc_display PROPERTIES
    OUTPUT_NAME krc-display
    EXPORT_NAME display
)
target_include_directories(krc_display PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(krc_display PUBLIC cxx_std_20)
krc_apply_warnings(krc_display)
krc_apply_sanitizers(krc_display)

# `krc::presenter` is the shared host presenter (ADR 0074): a neutral event loop
# over one window, presenting either a VM's committed frame through a FrameView
# or a krc::display::TextDisplay, with the dirty-cell diff, aspect fit and the
# package's own bitmap font. The null window is always built; exactly one platform
# backend is added, Win32 on Windows and SDL2 on Linux, where the installed package
# always carries it. SDL2 is required at configure time on Linux: the decision
# names it as a system package and a headless-only configure has to say so.
set(KRC_PRESENTER_BACKEND null)
set(_krc_presenter_sources
    src/presenter/content.cpp
    src/presenter/frame.cpp
    src/presenter/glyphs.cpp
    src/presenter/presenter.cpp
    src/presenter/window.cpp
    src/presenter/window_null.cpp)
set(_krc_presenter_link_libraries krc::display)
set(_krc_presenter_installable OFF)
if(WIN32)
    if(KRC_PRESENTER_SDL2)
        message(FATAL_ERROR
            "KRC_PRESENTER_SDL2=ON is not supported on Windows: the presenter uses "
            "the Win32 backend and ships no SDL2 DLL (ADR 0074). Configure with "
            "-DKRC_PRESENTER_SDL2=OFF.")
    endif()
    list(APPEND _krc_presenter_sources src/presenter/window_win32.cpp)
    list(APPEND _krc_presenter_link_libraries user32 gdi32)
    set(KRC_PRESENTER_BACKEND win32)
    set(_krc_presenter_installable ON)
elseif(KRC_PRESENTER_SDL2)
    # libsdl2-dev ships an SDL2 CMake package; pkg-config is the fallback for a
    # system that ships only sdl2.pc. Both produce the SDL2::SDL2 target the
    # installed export references.
    find_package(SDL2 CONFIG QUIET)
    if(NOT TARGET SDL2::SDL2)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(KRC_PRESENTER_PKG_SDL2 REQUIRED IMPORTED_TARGET sdl2)
        add_library(SDL2::SDL2 INTERFACE IMPORTED)
        set_target_properties(SDL2::SDL2 PROPERTIES
            INTERFACE_LINK_LIBRARIES PkgConfig::KRC_PRESENTER_PKG_SDL2)
    endif()
    list(APPEND _krc_presenter_sources src/presenter/window_sdl2.cpp)
    list(APPEND _krc_presenter_link_libraries SDL2::SDL2)
    set(KRC_PRESENTER_BACKEND sdl2)
    set(_krc_presenter_installable ON)
else()
    message(STATUS
        "KRC_PRESENTER_SDL2=OFF: krc-presenter is null-only and is not installed. "
        "The installed Linux package always carries the SDL2 backend (ADR 0074); "
        "install libsdl2-dev to build it.")
endif()

add_library(krc_presenter STATIC ${_krc_presenter_sources})
add_library(krc::presenter ALIAS krc_presenter)
set_target_properties(krc_presenter PROPERTIES
    OUTPUT_NAME krc-presenter
    EXPORT_NAME presenter
)
target_include_directories(krc_presenter PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(krc_presenter PUBLIC ${_krc_presenter_link_libraries})
target_compile_features(krc_presenter PUBLIC cxx_std_20)
if(WIN32)
    target_compile_definitions(krc_presenter PRIVATE KRC_PRESENTER_HAS_WIN32=1)
elseif(KRC_PRESENTER_SDL2)
    target_compile_definitions(krc_presenter PRIVATE KRC_PRESENTER_HAS_SDL2=1)
endif()
krc_apply_warnings(krc_presenter)
krc_apply_sanitizers(krc_presenter)
message(STATUS "krc-presenter: ${KRC_PRESENTER_BACKEND} window backend")

# `krc::vmcli` is the header-only `krvm surface 1` model (ADR 0074): the option
# tables, the strict parser, the generated help and the schema document. A VM
# links it to get the contract, the parser and the diagnostics; krdbg links it
# to read the schema. It has no source files and no dependency beyond the
# standard library.
add_library(krc_vmcli INTERFACE)
add_library(krc::vmcli ALIAS krc_vmcli)
set_target_properties(krc_vmcli PROPERTIES EXPORT_NAME vmcli)
target_include_directories(krc_vmcli INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(krc_vmcli INTERFACE cxx_std_20)

# `krc::toolchain` is the public build facade. Its archive carries the compiler
# implementation, so a host links one static library and gets compile, assemble
# and link without a subprocess or a second entry point.
add_library(krc_toolchain STATIC
    src/toolchain/toolchain.cpp
    $<TARGET_OBJECTS:krc_impl>
)
add_library(krc::toolchain ALIAS krc_toolchain)
set_target_properties(krc_toolchain PROPERTIES
    OUTPUT_NAME krc-toolchain
    EXPORT_NAME toolchain
)
target_include_directories(krc_toolchain PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_include_directories(krc_toolchain PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(krc_toolchain PRIVATE krc_debug)
target_compile_features(krc_toolchain PUBLIC cxx_std_20)
krc_apply_warnings(krc_toolchain)
krc_apply_sanitizers(krc_toolchain)

add_library(krc_fixture_extractor STATIC
    src/tools/fixture_extractor.cpp
)
target_include_directories(krc_fixture_extractor PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(krc_fixture_extractor PUBLIC krc_toolchain)
target_compile_features(krc_fixture_extractor PUBLIC cxx_std_20)
krc_apply_warnings(krc_fixture_extractor)
krc_apply_sanitizers(krc_fixture_extractor)

if(KRC_BUILD_TOOLS)
    add_executable(krc_gen_sysroot_bits src/tools/gen_sysroot_bits/main.cpp)
    target_link_libraries(krc_gen_sysroot_bits PRIVATE krc_toolchain)
    krc_apply_warnings(krc_gen_sysroot_bits)
    krc_apply_sanitizers(krc_gen_sysroot_bits)

    # `ALL`: a stage that only refreshes when this target is named by hand goes
    # stale the first time someone adds a header, and the install then ships a
    # sysroot missing it -- which is how stdarg.h was absent from both prefixes.
    add_custom_target(krc_stage_sysroot ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory "${KRC_STAGE_SYSROOT}"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/sysroot/include"
                "${KRC_STAGE_SYSROOT}/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/sysroot/kr32/include"
                "${KRC_STAGE_SYSROOT}/kr32/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/sysroot/kr16/include"
                "${KRC_STAGE_SYSROOT}/kr16/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/sysroot/kr64/include"
                "${KRC_STAGE_SYSROOT}/kr64/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/sysroot/kr232/include"
                "${KRC_STAGE_SYSROOT}/kr232/include"
        COMMAND $<TARGET_FILE:krc_gen_sysroot_bits> --out "${KRC_STAGE_SYSROOT}"
        COMMENT "Staging target sysroot headers and generated bits"
        VERBATIM)
    add_dependencies(krc_stage_sysroot krc_gen_sysroot_bits)

    add_executable(krc src/tools/krc/main.cpp)
# The build stamp lives in the build tree, so the tool needs that include path.
target_include_directories(krc PRIVATE "${CMAKE_BINARY_DIR}/generated")
    target_link_libraries(krc PRIVATE krc::toolchain)
    target_compile_definitions(krc PRIVATE
        KRC_SYSROOT_DIR="${KRC_STAGE_SYSROOT}")
    krc_apply_warnings(krc)
    krc_apply_sanitizers(krc)
    add_dependencies(krc krc_stage_sysroot)

    add_executable(krld src/tools/krld/main.cpp)
    target_link_libraries(krld PRIVATE krc::toolchain)
    target_include_directories(krld PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    krc_apply_warnings(krld)
    krc_apply_sanitizers(krld)

    add_executable(krc_extract_fixtures src/tools/extract_fixtures/main.cpp)
    target_link_libraries(krc_extract_fixtures PRIVATE krc_fixture_extractor)
    krc_apply_warnings(krc_extract_fixtures)
    krc_apply_sanitizers(krc_extract_fixtures)

    if(KRC_BUILD_TARGET_RUNTIME)
        # Each staged object is written under a temporary name and renamed into
        # place. A reader that opens the final path must never see a partially
        # written object: a truncated read makes `krld` report a KRO CRC
        # mismatch on a runtime that is in fact correct.
        add_custom_target(krc_target_runtime_kr32 ALL
            COMMAND ${CMAKE_COMMAND} -E make_directory "${KRC_STAGE_RUNTIME}"
            COMMAND $<TARGET_FILE:krc> --target=kr32 -c ${KRC_BUILD_PATH_REMAP_ARGS}
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr32/runtime/libc.c"
                    -o "${KRC_STAGE_RUNTIME}/libkrcrt.kro.new"
            COMMAND ${CMAKE_COMMAND} -E rename
                    "${KRC_STAGE_RUNTIME}/libkrcrt.kro.new"
                    "${KRC_STAGE_RUNTIME}/libkrcrt.kro"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr32/runtime/crt0.s"
                    "${KRC_STAGE_RUNTIME}/crt0.s"
            COMMENT "Building the staged KR32 runtime"
            VERBATIM)
        add_dependencies(krc_target_runtime_kr32 krc krc_stage_sysroot)

        add_custom_target(krc_target_runtime_kr16 ALL
            COMMAND ${CMAKE_COMMAND} -E make_directory "${KRC_STAGE_RUNTIME_KR16}"
            COMMAND $<TARGET_FILE:krc> --target=kr16 -c --emit-object
                    ${KRC_BUILD_PATH_REMAP_ARGS}
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr16/runtime/libc.c"
                    -o "${KRC_STAGE_RUNTIME_KR16}/libkrcrt.kro.new"
            COMMAND ${CMAKE_COMMAND} -E rename
                    "${KRC_STAGE_RUNTIME_KR16}/libkrcrt.kro.new"
                    "${KRC_STAGE_RUNTIME_KR16}/libkrcrt.kro"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr16/runtime/crt0.s"
                    "${KRC_STAGE_RUNTIME_KR16}/crt0.s"
            COMMAND $<TARGET_FILE:krc> --target=kr16 -c --emit-object
                    ${KRC_BUILD_PATH_REMAP_ARGS}
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr16/runtime/host.s"
                    -o "${KRC_STAGE_RUNTIME_KR16}/libkrcrt_host.kro.new"
            COMMAND ${CMAKE_COMMAND} -E rename
                    "${KRC_STAGE_RUNTIME_KR16}/libkrcrt_host.kro.new"
                    "${KRC_STAGE_RUNTIME_KR16}/libkrcrt_host.kro"
            COMMAND $<TARGET_FILE:krc> --target=kr16 -c --emit-object
                    ${KRC_BUILD_PATH_REMAP_ARGS}
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr16/runtime/fileio.c"
                    -o "${KRC_STAGE_RUNTIME_KR16}/libkrcrt_fileio.kro.new"
            COMMAND ${CMAKE_COMMAND} -E rename
                    "${KRC_STAGE_RUNTIME_KR16}/libkrcrt_fileio.kro.new"
                    "${KRC_STAGE_RUNTIME_KR16}/libkrcrt_fileio.kro"
            COMMENT "Building the staged KR16 runtime"
            VERBATIM)
        add_dependencies(krc_target_runtime_kr16 krc krc_stage_sysroot)

        # The kr232 packages. A program that includes <kr232/cons.h>, gfx.h, fb.h
        # or input.h links these objects; without them the header declares a
        # function no object defines and every such program fails at link time
        # with an undefined symbol. Each object is written to a temporary name and
        # renamed, for the same reason as the runtimes above.
        set(KRC_KR232_PACKAGE_SOURCES
            cons_user.c gfx_user.c fb_user.c input_user.c syscall6.s
            display.c display_call.s)
        set(_kr232_package_commands
            COMMAND ${CMAKE_COMMAND} -E make_directory "${KRC_STAGE_RUNTIME_KR232}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/crt0.s"
                    "${KRC_STAGE_RUNTIME_KR232}/crt0.s")
        foreach(package IN LISTS KRC_KR232_PACKAGE_SOURCES)
            get_filename_component(_stem "${package}" NAME_WE)
            list(APPEND _kr232_package_commands
                COMMAND $<TARGET_FILE:krc> --target=kr232 -c
                        "--sysroot=${KRC_STAGE_SYSROOT}"
                        ${KRC_BUILD_PATH_REMAP_ARGS}
                        "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/${package}"
                        -o "${KRC_STAGE_RUNTIME_KR232}/${_stem}.kro.new"
                COMMAND ${CMAKE_COMMAND} -E rename
                        "${KRC_STAGE_RUNTIME_KR232}/${_stem}.kro.new"
                        "${KRC_STAGE_RUNTIME_KR232}/${_stem}.kro")
        endforeach()
        add_custom_target(krc_target_runtime_kr232 ALL
            ${_kr232_package_commands}
            COMMENT "Building the staged kr232 packages"
            VERBATIM)
        add_dependencies(krc_target_runtime_kr232 krc krc_stage_sysroot)
    endif()
endif()

if(KRC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

# The exported package. Consumers see five targets — `krc::toolchain`,
# `krc::debug`, `krc::display`, `krc::presenter` and `krc::vmcli` — and the
# headers under include/krc. The compiler implementation is compiled into
# krc-toolchain's archive and never exported as a target. `krc::presenter` is
# absent only from a headless-only build (KRC_PRESENTER_SDL2=OFF on Linux).
set(KRC_INSTALL_TARGETS krc_toolchain krc_debug krc_display krc_vmcli)
if(_krc_presenter_installable)
    list(APPEND KRC_INSTALL_TARGETS krc_presenter)
endif()
install(TARGETS ${KRC_INSTALL_TARGETS}
    EXPORT krcTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
# The presenter's source assets: the subset face the committed bitmap was
# rasterised from, its SIL OFL 1.1 licence text, and the provenance/regeneration
# notes. They ship because the licence and the origin must travel with the glyph
# data (ADR 0074); the embedded bitmap itself is compiled into the library.
set(KRC_PRESENTER_FONTS_INSTALL_REL "${CMAKE_INSTALL_DATADIR}/krc/presenter/fonts")
if(_krc_presenter_installable)
    install(DIRECTORY src/presenter/fonts/
        DESTINATION "${KRC_PRESENTER_FONTS_INSTALL_REL}"
        PATTERN "__pycache__" EXCLUDE
        PATTERN "*.pyc" EXCLUDE)
endif()
if(_krc_presenter_installable)
    install(DIRECTORY include/krc DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
else()
    # A null-only source build installs no presenter target, so it must not ship
    # the presenter headers either.
    install(DIRECTORY include/krc DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
        PATTERN "presenter" EXCLUDE)
endif()
install(EXPORT krcTargets
    NAMESPACE krc::
    FILE krc-targets.cmake
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/krc"
)
# A stamp describing this prefix, installed beside the package config so a
# consumer can read it without running anything. It is written at configure time
# and therefore cannot name the configuration of a multi-config build; the
# binary itself does, through `krc --version`, which is the answer that matters
# when two prefixes differ only in how they were built.
file(WRITE "${CMAKE_BINARY_DIR}/krc-stamp.cmake"
    "# Generated by the KRCompiler build; describes this prefix.\n"
    "set(KRC_STAMP_VERSION \"${PROJECT_VERSION}\")\n"
    "set(KRC_STAMP_BUILD \"${KRC_BUILD_TYPE}\")\n"
    "set(KRC_STAMP_REVISION \"${KRC_BUILD_REVISION}\")\n"
    "set(KRC_STAMP_COMPILER \"${KRC_BUILD_COMPILER}\")\n")
install(FILES "${CMAKE_BINARY_DIR}/krc-stamp.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/krc")

# The target sysroot and runtime. A consumer builds a runnable image from the
# install alone: the staged sysroot carries the headers, the generated bits and
# `libkrcrt.kro`, and the KR32 runtime assembly is installed beside them.
# `KRC_SYSROOT` and `KRC_KR32_RUNTIME_DIR` are exported by the package config.
set(KRC_INSTALL_SYSROOT_REL "${CMAKE_INSTALL_DATADIR}/krc/sysroot")
if(KRC_BUILD_TOOLS)
    # The build chain itself: a host that gets the package can run the compiler
    # and linker from <prefix>/bin instead of a KRCompiler build tree. This is
    # the same prefix rule the libraries use; the executables are not exported
    # as CMake targets.
    install(TARGETS krc krld
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(DIRECTORY "${KRC_STAGE_SYSROOT}/"
        DESTINATION "${KRC_INSTALL_SYSROOT_REL}")
    install(FILES
        targets/kr32/runtime/crt0.s
        targets/kr32/runtime/fileio.s
        targets/kr32/runtime/eh.s
        DESTINATION "${KRC_INSTALL_SYSROOT_REL}/kr32/lib")
else()
    message(STATUS
        "KRC_BUILD_TOOLS=OFF: the installed package carries no target sysroot or runtime")
endif()

set(KRC_PACKAGE_CONFIGS krc-toolchain krc-debug krc-display krc-vmcli)
if(_krc_presenter_installable)
    list(APPEND KRC_PACKAGE_CONFIGS krc-presenter)
endif()
foreach(package IN LISTS KRC_PACKAGE_CONFIGS)
    configure_package_config_file(
        "cmake/${package}-config.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/${package}-config.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/${package}"
    )
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/${package}-config-version.cmake"
        VERSION "${PROJECT_VERSION}"
        COMPATIBILITY SameMajorVersion
    )
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/${package}-config.cmake"
        "${CMAKE_CURRENT_BINARY_DIR}/${package}-config-version.cmake"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/${package}"
    )
endforeach()
