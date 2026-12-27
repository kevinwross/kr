cmake_minimum_required(VERSION 3.28)

project(KRCompiler VERSION 0.2.0 LANGUAGES CXX)

# Build provenance for krc --version: an image can say which compiler built it
# only if the compiler can say what it is. The revision is optional -- a source
# tree without git still builds, and says "unknown" rather than guessing.
# A hermetic build can pin it with -DKRC_BUILD_REVISION=<rev> and never invoke
# git; an empty value asks for git rev-parse --short HEAD at configure time.
set(KRC_BUILD_REVISION "" CACHE STRING
    "Revision reported by krc --version (default: git rev-parse --short HEAD, or unknown)")
if(KRC_BUILD_REVISION STREQUAL "")
    execute_process(
        COMMAND git rev-parse --short HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE KRC_BUILD_REVISION
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET)
endif()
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
    "#pragma once\n\n// The build tree defines KRC_BUILD_TYPE per configuration; an installed package\n// has no compiler definition, so the stamp supplies the configure-time fallback.\n#ifndef KRC_BUILD_TYPE\n#define KRC_BUILD_TYPE \"@KRC_BUILD_TYPE@\"\n#endif\n#define KRC_BUILD_REVISION \"@KRC_BUILD_REVISION@\"\n#define KRC_BUILD_COMPILER \"@KRC_BUILD_COMPILER@\"\n"
    KRC_BUILD_STAMP_CONTENT @ONLY)
file(WRITE "${PROJECT_BINARY_DIR}/generated/krc/version_stamp.h" "${KRC_BUILD_STAMP_CONTENT}")
# Every tool that reports its version reads the stamp, so the directory is on the
# include path of the whole build rather than of one target at a time.
include_directories("${PROJECT_BINARY_DIR}/generated")
# The configuration is a per-configuration fact, so it travels as a generator
# expression rather than being frozen into the generated header: a multi-config
# generator has no CMAKE_BUILD_TYPE at configure time to freeze.
add_compile_definitions($<$<COMPILE_LANGUAGE:CXX>:KRC_BUILD_TYPE="$<CONFIG>">)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/host/bin")
foreach(config Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER "${config}" config_upper)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${config_upper} "${PROJECT_BINARY_DIR}/host/bin/${config}")
endforeach()

set(KRC_STAGE_DIR "${PROJECT_BINARY_DIR}/stage")
set(KRC_STAGE_SYSROOT "${KRC_STAGE_DIR}/sysroot")
set(KRC_STAGE_RUNTIME "${KRC_STAGE_SYSROOT}/kr32/lib")
set(KRC_STAGE_RUNTIME_KR232 "${KRC_STAGE_SYSROOT}/kr232/lib")
# The VM components in the merged configure read these; the installed package
# exports the same two values (KRC_SYSROOT_CACHE_MARKER).
set(KRC_SYSROOT "${KRC_STAGE_SYSROOT}" CACHE PATH "The staged target sysroot")
set(KRC_KR32_RUNTIME_DIR "${KRC_STAGE_RUNTIME}" CACHE PATH "The staged kr32 runtime")
set(KRC_TEST_OUTPUT_DIR "${KRC_STAGE_DIR}/tests")
file(MAKE_DIRECTORY "${KRC_TEST_OUTPUT_DIR}")

# Vendored copies of the root cmake modules, so a krc-only checkout configures
# standalone (T4). CheckThirdPartyConsistency keeps the copies identical to the
# root files.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CompilerWarnings.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Sanitizers.cmake)
include(cmake/Determinism.cmake)

option(KRC_BUILD_TESTS "Build the KRCompiler test suite (requires KRC_BUILD_TARGET_RUNTIME=ON)" ON)
option(KRC_BUILD_TOOLS "Build krc, krld, and the fixture extractor" ON)
option(KRC_BUILD_TARGET_RUNTIME
       "Build target runtime objects with krc (required by KRC_BUILD_TESTS=ON)" ON)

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
         "--source-root=${PROJECT_SOURCE_DIR}"
         "--root-map=${KRC_STAGE_SYSROOT}=${KRC_SYSROOT_TOKEN}")
endif()

# The executed tests need a VM executable. In the merged tree the root sets
# these to generator expressions for the in-tree targets; a standalone component
# configure leaves them empty and registers no VM-backed row. There is no
# sibling-checkout fallback: the tree builds its own VMs. tests/CMakeLists.txt
# with cmake/ExecutedRows.cmake counts every VM-guarded row, prints the
# registered/skipped summary, and fails a merged-root or stale-path configure
# that would silently shrink the suite (T3/M-38).
set(KRC_KR32_VM "" CACHE FILEPATH "kr32 VM for the executed tests (set by the merged root)")
set(KRC_KR216_VM "" CACHE FILEPATH "kr216 emulator for the executed tests (set by the merged root)")
set(KRC_KR232_VM "" CACHE FILEPATH "kr232 emulator for the executed tests (set by the merged root)")
set(KRC_KR232_BLANK_IMAGE "" CACHE FILEPATH
    "A kr232 program that commits the surface without drawing: no drawing golden may equal its frame")
set(KRC_VMS_ARE_TARGETS OFF CACHE BOOL
    "The VM entries are generator expressions for in-tree targets, not existing paths")

# The implementation is an object library, not an installable target. The public
# surface is `krc::toolchain`, whose archive carries these objects; `krc_impl`
# never appears in the exported package.
add_library(krc_impl OBJECT
    src/asm/kro_writer.cpp
    src/asm/kr32_assembler.cpp
    src/asm/kr32_encoder.cpp
    src/asm/kr216_encoder.cpp
    src/asm/kr216_object.cpp
    src/backend/kr32_backend.cpp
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
    "${PROJECT_BINARY_DIR}/generated")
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
                "${CMAKE_CURRENT_SOURCE_DIR}/sysroot/kr64/include"
                "${KRC_STAGE_SYSROOT}/kr64/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/sysroot/kr232/include"
                "${KRC_STAGE_SYSROOT}/kr232/include"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/sysroot/kr216/include"
                "${KRC_STAGE_SYSROOT}/kr216/include"
        # Per-target option catalogs + catalog-relative assets. The debugger and
        # project builder find them at <sysroot>/../targets/<id>/catalog.json.
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/targets"
                "${KRC_STAGE_DIR}/targets"
        # The common guest libc memory shape (SYS 6): each target's libc includes
        # it by the same relative path. The kr232 debug runtime sits one level
        # deeper, so it gets its own copy too.
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "${KRC_STAGE_SYSROOT}/common/runtime"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/runtime/memory.inc"
                "${KRC_STAGE_SYSROOT}/common/runtime/memory.inc"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/runtime/heap.inc"
                "${KRC_STAGE_SYSROOT}/common/runtime/heap.inc"
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "${KRC_STAGE_SYSROOT}/kr232/common/runtime"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/runtime/memory.inc"
                "${KRC_STAGE_SYSROOT}/kr232/common/runtime/memory.inc"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/targets/common/runtime/heap.inc"
                "${KRC_STAGE_SYSROOT}/kr232/common/runtime/heap.inc"
        COMMAND $<TARGET_FILE:krc_gen_sysroot_bits> --out "${KRC_STAGE_SYSROOT}"
        COMMENT "Staging target sysroot headers and generated bits"
        VERBATIM)
    add_dependencies(krc_stage_sysroot krc_gen_sysroot_bits)

    add_executable(krc src/tools/krc/main.cpp)
# The build stamp lives in the build tree, so the tool needs that include path.
target_include_directories(krc PRIVATE "${PROJECT_BINARY_DIR}/generated"
                                      "${CMAKE_CURRENT_SOURCE_DIR}/src")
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
                    "--sysroot=${KRC_STAGE_SYSROOT}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr32/runtime/libc.c"
                    -o "${KRC_STAGE_RUNTIME}/libkrcrt.kro.new"
            COMMAND ${CMAKE_COMMAND} -E rename
                    "${KRC_STAGE_RUNTIME}/libkrcrt.kro.new"
                    "${KRC_STAGE_RUNTIME}/libkrcrt.kro"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr32/runtime/crt0.s"
                    "${KRC_STAGE_RUNTIME}/crt0.s"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr32/runtime/fileio.s"
                    "${KRC_STAGE_RUNTIME}/fileio.s"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr32/runtime/eh.s"
                    "${KRC_STAGE_RUNTIME}/eh.s"
            # The common display device (<krc/display.h>, docs/display-abi.md).
            # display.c is compiled and staged as a separate object, and
            # display_call.s is the SYS 60 trampoline a link assembles, so a
            # guest program links display_* the same way it links the runtime.
            COMMAND $<TARGET_FILE:krc> --target=kr32 -c ${KRC_BUILD_PATH_REMAP_ARGS}
                    "--sysroot=${KRC_STAGE_SYSROOT}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr32/runtime/display.c"
                    -o "${KRC_STAGE_RUNTIME}/display.kro.new"
            COMMAND ${CMAKE_COMMAND} -E rename
                    "${KRC_STAGE_RUNTIME}/display.kro.new"
                    "${KRC_STAGE_RUNTIME}/display.kro"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr32/runtime/display_call.s"
                    "${KRC_STAGE_RUNTIME}/display_call.s"
            COMMENT "Building the staged KR32 runtime"
            VERBATIM)
        add_dependencies(krc_target_runtime_kr32 krc krc_stage_sysroot)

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
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/far"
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
                        "${KRC_STAGE_RUNTIME_KR232}/${_stem}.kro"
                # A full-runtime fallback image is compiled wide; a narrow
                # package's internal calls can then be too far from their
                # targets (cons_putc -> __kr232_syscall6). Keep far-call copies
                # beside the runtime sources so the debugger/project fallback
                # links the same package set as the external stng recipe.
                COMMAND $<TARGET_FILE:krc> --target=kr232 --far-calls -c
                        "--sysroot=${KRC_STAGE_SYSROOT}"
                        ${KRC_BUILD_PATH_REMAP_ARGS}
                        "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/${package}"
                        -o "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/far/${_stem}.kro.new"
                COMMAND ${CMAKE_COMMAND} -E rename
                        "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/far/${_stem}.kro.new"
                        "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/far/${_stem}.kro")
        endforeach()
        # The full C/C++ runtime is staged beside the packages, but deliberately
        # not as a .kro: the debugger's source chain links the small package set
        # first and retries with these sources only when the program needs malloc,
        # printf, stdio or the file API. Keeping the sources here means an
        # installed prefix carries the same fallback as the build tree.
        list(APPEND _kr232_package_commands
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/libc_full.c"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/fileio_full.s"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/eh.s"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/eh.s"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/crt0_user.s"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/crt0_user.s"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/libc_user.c"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/libc_user.c"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/syscall.s"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/syscall.s"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/fileio_user.s"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/fileio_user.s"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/eh_user.s"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/eh_user.s"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/runtime/display_call_user.s"
                    "${KRC_STAGE_RUNTIME_KR232}/debug-runtime/display_call_user.s")
        # The kr216 runtime sources. The in-VM debugger builds a source against the
        # staged sysroot, and a kr216 program links crt0/syscalls/eh/libc/display
        # plus the selected printf source (standard by default; minimal is the
        # catalog's alternative printf group item).
        set(KRC_STAGE_RUNTIME_KR216 "${KRC_STAGE_SYSROOT}/kr216/lib")
        set(KRC_KR216_STAGED_FILES crt0.s syscalls.s eh.s libc.c display.c
                                    printf_internal.h printf_standard.c
                                    printf_minimal.c)
        set(_kr216_stage_commands
            COMMAND ${CMAKE_COMMAND} -E make_directory "${KRC_STAGE_RUNTIME_KR216}")
        foreach(_file IN LISTS KRC_KR216_STAGED_FILES)
            list(APPEND _kr216_stage_commands
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr216/runtime/${_file}"
                        "${KRC_STAGE_RUNTIME_KR216}/${_file}")
        endforeach()
        add_custom_target(krc_target_runtime_kr216 ALL
            ${_kr216_stage_commands}
            COMMENT "Staging the kr216 runtime sources"
            VERBATIM)
        add_dependencies(krc_target_runtime_kr216 krc_stage_sysroot)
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

# The exported package. Consumers see two targets — `krc::toolchain` and
# `krc::debug` — and the headers under include/krc. The compiler implementation
# is compiled into krc-toolchain's archive and never exported as a target. The
# host layer (display, presenter, vmcli) is the separate krcm package.
set(KRC_INSTALL_TARGETS krc_toolchain krc_debug)
install(TARGETS ${KRC_INSTALL_TARGETS}
    EXPORT krcTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
# The package headers. The presenter assets that used to sit beside these now
# ship with the krcm package, which owns them.
install(DIRECTORY include/krc DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
# version.h includes the generated stamp, so the installed prefix must carry it.
install(FILES "${PROJECT_BINARY_DIR}/generated/krc/version_stamp.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/krc")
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
file(WRITE "${PROJECT_BINARY_DIR}/krc-stamp.cmake"
    "# Generated by the KRCompiler build; describes this prefix.\n"
    "set(KRC_STAMP_VERSION \"${PROJECT_VERSION}\")\n"
    "set(KRC_STAMP_BUILD \"${KRC_BUILD_TYPE}\")\n"
    "set(KRC_STAMP_REVISION \"${KRC_BUILD_REVISION}\")\n"
    "set(KRC_STAMP_COMPILER \"${KRC_BUILD_COMPILER}\")\n")
install(FILES "${PROJECT_BINARY_DIR}/krc-stamp.cmake"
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
    # install(DIRECTORY) cannot declare a dependency on a build target. The
    # generated install target builds ALL first (which includes the ALL target
    # krc_stage_sysroot), so a normal `cmake --build --target install` has the
    # tree populated; a bare `cmake --install` on an unbuilt tree gets this
    # actionable error instead of silently installing an empty sysroot.
    install(CODE "
        if(NOT EXISTS \"${KRC_STAGE_SYSROOT}/include\")
            message(FATAL_ERROR \"krc: the staged sysroot ${KRC_STAGE_SYSROOT} is missing. Build krc_stage_sysroot (an ALL target) first, e.g. cmake --build --preset <preset> or cmake --build <dir> --target install.\")
        endif()")
    install(DIRECTORY "${KRC_STAGE_SYSROOT}/"
        DESTINATION "${KRC_INSTALL_SYSROOT_REL}")
    # Per-target option catalogs and the assets they name (runtime packages,
    # kernel sources, examples metadata). The debugger and project builder read
    # them from <prefix>/share/krc/targets/<id>/catalog.json.
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/targets/"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/krc/targets")
    install(FILES
        targets/kr32/runtime/crt0.s
        targets/kr32/runtime/fileio.s
        targets/kr32/runtime/eh.s
        targets/kr32/runtime/display_call.s
        DESTINATION "${KRC_INSTALL_SYSROOT_REL}/kr32/lib")
else()
    message(STATUS
        "KRC_BUILD_TOOLS=OFF: the installed package carries no target sysroot or runtime")
endif()

set(KRC_PACKAGE_CONFIG krc)
configure_package_config_file(
    "cmake/krc-config.cmake.in"
    "${CMAKE_CURRENT_BINARY_DIR}/krc-config.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/krc"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/krc-config-version.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/krc-config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/krc-config-version.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/krc"
)
