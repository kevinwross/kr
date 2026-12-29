cmake_minimum_required(VERSION 3.28)
project(kr232 VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KR232_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(KR232_BUILD_TESTS "Build the unit tests" ON)

# Needed before the target's INSTALL_INTERFACE include directory is spelled: a
# relative install destination is resolved against the install prefix, and an empty
# one is dropped from the exported target entirely.
include(GNUInstallDirs)

# The host text display, the `krvm surface 1` CLI and the host presenter come from
# the installed KRCompiler packages (docs/display-abi.md, docs/vm-cli.md and
# docs/presenter.md in the compiler tree), not from copies in this repository.
# They live in the same prefix as krc, so the hint is derived from the compiler path
# when one is named, then from the family prefix and the local development prefix. A
# configure without the packages fails here rather than at link time.
#
# The presenter is optional (`KR232_WITH_PRESENTER`): a server or a CI host with no
# window backend still builds and gates the machine, with `--display` and
# `--screenshot` reporting that the build has no display. Every other row is
# unaffected, because the display options are off by default.
option(KR232_WITH_PRESENTER
    "Link krcm::presenter and build the kr232 host display (needs the family prefix)" ON)
if(NOT TARGET krcm::display)
    set(KR232_KRC_PREFIX "" CACHE PATH
    "Installed KRCompiler prefix that carries krcm::display, krcm::vmcli and krcm::presenter (default: derived from KR232_KRC, KRG_PREFIX or ../build/family-prefix)")
if(NOT KR232_KRC_PREFIX)
    set(_kr232_prefix_guesses "")
    if(DEFINED KR232_KRC AND KR232_KRC)
        get_filename_component(_kr232_krc_bin "${KR232_KRC}" DIRECTORY)
        get_filename_component(_kr232_krc_prefix "${_kr232_krc_bin}" DIRECTORY)
        list(APPEND _kr232_prefix_guesses "${_kr232_krc_prefix}")
    endif()
    if(DEFINED ENV{KRG_PREFIX})
        list(APPEND _kr232_prefix_guesses "$ENV{KRG_PREFIX}")
    endif()
    list(APPEND _kr232_prefix_guesses
        "${CMAKE_CURRENT_SOURCE_DIR}/../build/family-prefix"
        "${CMAKE_CURRENT_SOURCE_DIR}/../build/kr232-display-prefix")
    foreach(_guess IN LISTS _kr232_prefix_guesses)
        if(EXISTS "${_guess}/lib/cmake/krcm/krcm-config.cmake")
            set(KR232_KRC_PREFIX "${_guess}")
            break()
        endif()
    endforeach()
endif()
if(KR232_KRC_PREFIX)
    list(APPEND CMAKE_PREFIX_PATH "${KR232_KRC_PREFIX}")
    # krcm::display, krcm::vmcli and krcm::presenter are three package configs over one
    # import set: `krc-targets.cmake` defines krc::toolchain, krc::debug,
    # krcm::display, krcm::vmcli and krcm::presenter together, and refuses to be
    # included a second time if only some of them are already defined. A cached
    # `<package>_DIR` from a configure made before krcm::presenter existed names a
    # prefix that does not carry it, so the later find would re-include the export
    # set and fail. Pin every package to the prefix this configure resolved, so the
    # export set is loaded once, from one install.
    foreach(_kr232_package krcm)
        if(EXISTS "${KR232_KRC_PREFIX}/lib/cmake/${_kr232_package}/${_kr232_package}-config.cmake")
            set(${_kr232_package}_DIR "${KR232_KRC_PREFIX}/lib/cmake/${_kr232_package}"
                CACHE PATH "Directory containing ${_kr232_package}-config.cmake" FORCE)
        endif()
    endforeach()
endif()
find_package(krcm CONFIG REQUIRED)
# The `krvm surface 1` CLI model and parser (ADR 0074, docs/vm-cli.md in the
# compiler checkout). It is header-only and lives in the same prefix as
# krcm::display, so the kr232 front end and its tests share the family tables.
# The shared host presenter (ADR 0074, docs/presenter.md in the compiler
# checkout): the window, the neutral event loop, the font and the committed-frame
# view. It is a public dependency of nothing in this tree: only the kr232
# executable's display host links it.
if(KR232_WITH_PRESENTER)
    endif()
endif()

# The guest runtime, sysroot and package fixture live in the merged tree;
# the package row is only registered when the compiler is configured.
set(KR232_RUNTIME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../krc/targets/kr232/runtime"
    CACHE PATH "Guest runtime sources")
set(KR232_SYSROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../krc/sysroot/kr232/include"
    CACHE PATH "Guest sysroot headers")
set(KR232_PACKAGE_FIXTURE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../krc/tests/fixtures/c/kr232_user_packages.c"
    CACHE FILEPATH "The package program the row builds")
option(KR232_LAYOUT_SELFTEST
    "Add a targets/ file to a host target, so the layout guard must fail the configure" OFF)

add_library(kr232_warnings INTERFACE)
if(MSVC)
    target_compile_options(kr232_warnings INTERFACE /W4 /permissive- /Zc:__cplusplus)
    if(KR232_WARNINGS_AS_ERRORS)
        target_compile_options(kr232_warnings INTERFACE /WX)
    endif()
    # kr232-impl.md §1: no build-host path in any artifact, so a debug record is
    # the same whichever host built it. krdbg resolves /src through its source root.
    # /pathmap is accepted only together with /experimental:deterministic;
    # without it cl warns D9007 and silently ignores the mapping.
    target_compile_options(kr232_warnings INTERFACE
        /experimental:deterministic
        "/pathmap:${PROJECT_SOURCE_DIR}=/src")
else()
    target_compile_options(kr232_warnings INTERFACE -Wall -Wextra -Wpedantic -ffp-contract=off)
    if(KR232_WARNINGS_AS_ERRORS)
        target_compile_options(kr232_warnings INTERFACE -Werror)
    endif()
    target_compile_options(kr232_warnings INTERFACE
        "-ffile-prefix-map=${PROJECT_SOURCE_DIR}=/src"
        "-fdebug-prefix-map=${PROJECT_SOURCE_DIR}=/src")
endif()

# Host code only. Guest code lives under targets/kr232/ and is compiled by krc;
# kr232_guard_host_sources() fails the configure if a host target ever names it.
add_library(kr232_core STATIC
    src/decoder.cpp
    src/devices.cpp
    src/frame.cpp
    src/loader.cpp
    src/machine.cpp
    src/memory.cpp
    src/host_fs.cpp
    src/version.cpp
)
target_include_directories(kr232_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

# The core is the machine, loader, decoder and devices without the emulator
# front end. Exporting it as `kr232::core` is what lets krdbg link one machine
# rather than compile these sources into its adapter, which is D4 of the build
# cleanup plan: the debugger and the emulator should run the same object code.
add_library(kr232::core ALIAS kr232_core)
# The exported package has to present `kr232::core`, so the target carries that
# name into the install tree; the alias above only serves this build.
set_target_properties(kr232_core PROPERTIES EXPORT_NAME core)
set_target_properties(kr232_warnings PROPERTIES EXPORT_NAME warnings)
# The core's headers use std::span, and a consumer that links kr232::core should
# not have to discover that by reading a compile error.
target_compile_features(kr232_core PUBLIC cxx_std_20)
option(KR232_INSTALL "Install kr232::core and its headers for other trees" OFF)
if(KR232_INSTALL)
    install(TARGETS kr232_core kr232_warnings EXPORT kr232Targets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
        RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(EXPORT kr232Targets
        FILE kr232Targets.cmake
        NAMESPACE kr232::
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/kr232-core")
    include(CMakePackageConfigHelpers)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/kr232-core-config.cmake.in"
        "@PACKAGE_INIT@\n"
        "include(CMakeFindDependencyMacro)\n"
        "find_dependency(krcm CONFIG)\n"
        "include(\"\${CMAKE_CURRENT_LIST_DIR}/kr232Targets.cmake\")\n")
    configure_package_config_file(
        "${CMAKE_CURRENT_BINARY_DIR}/kr232-core-config.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/kr232-core-config.cmake"
        INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/kr232-core")
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/kr232-core-config.cmake"
        DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/kr232-core")
endif()
target_link_libraries(kr232_core PRIVATE kr232_warnings)
# The device header names krcm::display::TextDisplay, so the display package is a
# public dependency: a consumer of kr232::core resolves it through kr232-core's
# package config.
target_link_libraries(kr232_core PUBLIC krcm::display)

# `dis` is a command of the surface-2 executable, so there is no kr232-dis
# executable: the compiler harness that wants the disassembler invokes
# `kr232 dis` instead (migration P4).

# The surface-2 application: krcm::app_entry owns main(), the VM fills typed
# options, and the engine (vm_run.cpp), the commands (commands.cpp) and the
# display host (display.cpp) are linked behind it.
add_library(kr232_app STATIC
    src/app.cpp
    src/commands.cpp
    src/display.cpp
    src/input_encoding.cpp
    src/vm_run.cpp
)
target_include_directories(kr232_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(kr232_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(kr232_app PUBLIC kr232_core kr232_warnings krcm::app)

# The KDBG adapter belongs to the machine it debugs.
add_subdirectory(src/adapter)

if(KR_WITH_DEBUGGER)
    add_library(kr232_embed STATIC
        "${CMAKE_CURRENT_SOURCE_DIR}/../../debugger/apps/demo/main.cpp")
    target_include_directories(kr232_embed PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/../../debugger/include")
    target_compile_definitions(kr232_embed PRIVATE KRDBG_HAVE_KR232=1)
    target_link_libraries(kr232_embed PRIVATE
        krdbg_kr232 krdbg_ui krdbg_host ${KRDBG_PLATFORM_TARGET}
        krc::toolchain krdbg_warnings kr232_warnings)
endif()

add_executable(kr232 src/entry.cpp)
target_link_libraries(kr232 PRIVATE krcm::app_entry kr232_app)

if(KR_WITH_DEBUGGER)
    target_compile_definitions(kr232_app PRIVATE KR232_WITH_DEBUGGER=1)
    target_include_directories(kr232_app PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../debugger/include")
    target_link_libraries(kr232_app PUBLIC kr232_embed)
endif()
install(TARGETS kr232 RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
# The display host is the only user of the presenter. The definition is always
# present so `src/display.cpp` has one branch to compile: with the package, the
# window and font; without it, a constructor that names KR232_WITH_PRESENTER.
if(KR232_WITH_PRESENTER)
    target_link_libraries(kr232_app PRIVATE krcm::presenter)
    target_compile_definitions(kr232_app PRIVATE KR232_HAS_PRESENTER=1)
else()
    target_compile_definitions(kr232_app PRIVATE KR232_HAS_PRESENTER=0)
endif()

if(KR232_LAYOUT_SELFTEST)
    message(STATUS "kr232: layout selftest is on; adding targets/kr232/probe.cpp to kr232_core on purpose")
    target_sources(kr232_core PRIVATE targets/kr232/probe.cpp)
endif()

# A host target's source list must never name a file under targets/. The
# symptom of a miss is a confusing link error, or worse, guest code compiled by
# the host compiler that only misbehaves under the VM (kr232-impl.md §1).
function(kr232_guard_host_sources target)
    get_target_property(_sources ${target} SOURCES)
    if(NOT _sources)
        return()
    endif()
    foreach(_source IN LISTS _sources)
        get_filename_component(_absolute "${_source}" ABSOLUTE)
        file(RELATIVE_PATH _relative "${PROJECT_SOURCE_DIR}" "${_absolute}")
        if(_relative MATCHES "(^|/)targets/")
            message(FATAL_ERROR
                "${target} lists '${_source}', which is guest code under targets/. "
                "Host targets never compile guest code; krc does. See kr232-impl.md §1.")
        endif()
    endforeach()
endfunction()

kr232_guard_host_sources(kr232_core)
kr232_guard_host_sources(kr232)

if(KR232_BUILD_TESTS)
    enable_testing()

# Resolve the guest toolchain before any test row is registered, so the rows that
# rebuild the kernel see the same paths the build does. See cmake/KrGuest.cmake.
# The family's toolchain option, spelled the same in every tree. This repository
# has one path -- the compiler -- so the value set is one long; `builtin` exists
# only where a tree carries its own compiler, and saying so is better than
# pretending the value is unknown.
set(KRG_TOOLCHAIN "krc" CACHE STRING "Program build path: krc (this tree has one path)")
set_property(CACHE KRG_TOOLCHAIN PROPERTY STRINGS krc)
if(NOT KRG_TOOLCHAIN STREQUAL "krc")
  message(FATAL_ERROR
    "KRG_TOOLCHAIN must be 'krc' in this tree: guest code here is built by krc, "
    "and the only other family value, 'builtin', exists in kr16, which carries "
    "its own compiler")
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/KrGuest.cmake")
option(KR232_BUILD_KERNEL "Build the guest kernel and fixtures with the tree's krc" ON)
set(KRG_KRC "" CACHE FILEPATH "krc executable that builds the kernel")
set(KRG_KRLD "" CACHE FILEPATH "krld executable that links the kernel")
if(TARGET krc)
    # Merged-tree build: the guest toolchain is the compiler in this configure.
    set(KRG_KRC "$<TARGET_FILE:krc>")
    set(KRG_KRLD "$<TARGET_FILE:krld>")
else()
    set(KRG_LEGACY_KRC "${KR232_KRC}")
    set(KRG_LEGACY_KRLD "${KR232_KRLD}")
    if(KR232_BUILD_KERNEL)
        krguest_find_toolchain()
    endif()
endif()

# The kernel and the test fixtures are build output: every image is built from
# its source, so a clean tree has the inputs the tests below read.
set(KR232_KERNEL_IMAGE "${PROJECT_BINARY_DIR}/fixtures/kernel.kr232")
set(KR232_FIXTURE_DIR "${PROJECT_BINARY_DIR}/fixtures")

# dbg hosts the krdbg surface inside the kr232 executable; headless drives it.
add_test(NAME kr232_dbg_headless
    COMMAND $<TARGET_FILE:kr232> dbg ${KR232_FIXTURE_DIR}/display-stdio.kr232
            --headless --frames 1)
set_tests_properties(kr232_dbg_headless PROPERTIES
    PASS_REGULAR_EXPRESSION "frame hash")

# The `krvm surface 1` contract files live in the compiler checkout beside the
# library. The schema document is what a --dump-schema document must satisfy, and
# the golden is the byte reference every VM prints (docs/vm-cli.md,
# "`--dump-schema`"). A tree without the sibling checkout fails the row by name.
set(KR232_VMCLI_SCHEMA
    "${CMAKE_CURRENT_SOURCE_DIR}/../../krcm/docs/vm-cli.schema.json"
    CACHE FILEPATH "The JSON schema the --dump-schema document must satisfy")
set(KR232_VMCLI_GOLDEN
    "${CMAKE_CURRENT_SOURCE_DIR}/../../krcm/tests/fixtures/vmcli/surface1.json"
    CACHE FILEPATH "The byte golden every VM's --dump-schema prints")
# The schema validator needs Node, which the Linux WSL image does not install; the
# golden-byte row still runs there and the validate row is registered only where a
# validator can run, so the skip shows in the row count instead of passing silently.
find_program(KR232_NODE_EXECUTABLE NAMES node)
set(KR232_CHECK_VMCLI "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVmcliCli.cmake")
set(KR232_CHECK_VMCLI_DIAGNOSTICS
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVmcliDiagnostics.cmake")
set(KR232_CHECK_VMCLI_INTEGERS
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVmcliIntegers.cmake")
set(KR232_CHECK_VMCLI_EXIT_POLICY
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVmcliExitPolicy.cmake")
set(KR232_CHECK_VMCLI_ALIAS
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVmcliAlias.cmake")
set(KR232_CHECK_VMCLI_EXIT_CODES
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVmcliExitCodes.cmake")
set(KR232_CHECK_VMCLI_SCHEMA
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckVmcliSchema.cmake")
set(KR232_CHECK_DISPLAY
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckDisplayRender.cmake")
set(KR232_VMCLI_SCHEMA_WORK "${PROJECT_BINARY_DIR}/vmcli-schema")


    add_executable(kr232_tests
        tests/main.cpp
        tests/test_app.cpp
        tests/test_decode.cpp
        tests/test_fs.cpp
        tests/test_devices.cpp
        tests/test_frame.cpp
        tests/test_loader.cpp
        tests/test_machine.cpp
        tests/test_memory.cpp
        tests/test_register_preservation.cpp
        tests/test_version.cpp
    )
    # The decoding test reads Appendix A from the document rather than a copy of
    # it, so a vector cannot drift from the test that checks it.
    target_compile_definitions(kr232_tests PRIVATE
        "KR232_ISA_PATH=\"${CMAKE_CURRENT_SOURCE_DIR}/kr232-isa.md\"")
    # The conformance rows drive the application layer in process: one configure
    # coverage row (every declared option consumed) and a run row per command.
    target_include_directories(kr232_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tests"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(kr232_tests PRIVATE
        "KR232_FIXTURE_DIR=\"${KR232_FIXTURE_DIR}\"")
    target_link_libraries(kr232_tests PRIVATE kr232_core kr232_warnings kr232_app krcm::app)

    # The unit binary: the machine's own tests plus the application conformance
    # rows (configure coverage, a run row per command).
    add_test(NAME kr232_unit COMMAND kr232_tests)
    set_tests_properties(kr232_unit PROPERTIES LABELS "unit")

    # G-022: one row per host-filesystem behaviour. Each runs only its case, so a
    # failure names the sandbox rule rather than the whole unit binary.
    foreach(fs_case IN ITEMS fs_read fs_write fs_quota fs_read_only fs_sandbox_escape)
        add_test(NAME kr232_${fs_case}
            COMMAND $<TARGET_FILE:kr232_tests> ${fs_case})
        set_tests_properties(kr232_${fs_case} PROPERTIES LABELS "unit")
    endforeach()


    # Kernel and user-program rows: guest code built by the tree's krc and run
    # through the surface-2 `vm` command.
    if(KR232_BUILD_KERNEL)
        add_test(NAME kr232_kernel_user
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-exit42.kr232
                    -DEXPECT_EXIT=42
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        add_test(NAME kr232_kernel_text_reports_error
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-text.kr232
                    -DEXPECT_EXIT=0
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        add_test(NAME kr232_kernel_read
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-echo.kr232
                    -DEXPECT_EXIT=0
                    -DINPUT=hey!
                    -DEXPECT_TRANSCRIPT=hey!
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        add_test(NAME kr232_kernel_calls
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-calls.kr232
                    -DEXPECT_EXIT=0
                    # Recaptured 2026-12-22: COPY_RECT now uses ARG0 as an absolute
                    # aperture source offset; this fixture's gfx_copy_rect(0,0,8,8)
                    # was previously a self-copy no-op.
                    -DFRAME_HASH=d2ba62c596a618c5
                    -DBLANK_IMAGE=${KR232_FIXTURE_DIR}/blank-flip.kr232
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        # A raw SYSCALL preserves the C ABI's callee-saved R8-R10, R12 and FP;
        # the kernel handler saves R8-R10 itself rather than relying on the C
        # stubs. This bypasses those stubs and checks the kernel directly.
        add_test(NAME kr232_kernel_syscall_regs
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-syscall-regs.kr232
                    -DEXPECT_EXIT=0
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        # R1: the pointer-argument syscalls (COPY_RECT, DRAW_LINE, DRAW_TEXT,
        # UPLOAD and FB_INFO) validate the whole argument block against user RAM.
        # The fixture passes a low pointer, a base above user_high, a block that
        # straddles user_high and one whose end wraps; each must answer -1 and
        # leave the guest running. It then exercises valid blocks for the same
        # calls. It returns the set of failed expectations, so exit 0 is success.
        add_test(NAME kr232_kernel_pointer_guard
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-pointer-guard.kr232
                    -DEXPECT_EXIT=0
                    -DMAX_STEPS=200000
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        # R2: <limits.h> follows the KR232 profile: 32-bit int and long, no
        # long long, so the LLONG_*/ULLONG_MAX limits are absent.
        add_test(NAME kr232_limits_header
            COMMAND ${KRG_KRC} --target=kr232 -fsyntax-only
                    --sysroot "${PROJECT_SOURCE_DIR}/../../krc/sysroot"
                    "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/limits-kr232.c")
        # G-219: the bulk copy/fill device calls through the kernel. The fixture
        # moves a frame through the blitter; the row's 200000-step budget would be
        # exhausted by a byte loop, so passing is evidence of the host move. The
        # blitter is a graphics device; the C library's memory functions are the
        # SYS 6 hypercall and the row below.
        add_test(NAME kr232_kernel_blit
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-blit.kr232
                    -DEXPECT_EXIT=0
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        # SYS 6, the family memory hypercall (krcm/docs/memory-abi.md) from user
        # mode: libc_user.c's memcpy/memmove/memset over small, large, zero-length
        # and overlapping ranges, plus the kernel's refused block and range cases.
        # The kernel validates the block and both ranges before it forwards the
        # call; the host performs the operation. The budget is larger than the
        # other kernel rows because the fixture verifies a 4096-byte copy and fill
        # with guest loops (263855 steps measured); the frame fill that would need
        # millions of steps if it were a byte loop still proves the host move.
        add_test(NAME kr232_kernel_memory
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-memory.kr232
                    -DEXPECT_EXIT=0
                    -DEXPECT_TRANSCRIPT=memory ok
                    -DMAX_STEPS=500000
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        # SYS 64, the family millisecond sleep (ADR 0081), from user mode: the
        # user runtime's sleep trampoline traps through SYSCALL 64, the kernel
        # forwards the call unchanged, and the host releases the CPU. The guest
        # checks that sleep(0) and sleep(20) return and that the delay did not
        # spin (retired instructions), then prints "sleep ok".
        add_test(NAME kr232_kernel_sleep
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-sleep.kr232
                    -DEXPECT_EXIT=0
                    -DEXPECT_TRANSCRIPT=sleep ok
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        # The user-mode allocator: libc_user.c's shared family heap over the
        # user image's __heap_start..__heap_end; prints "user heap ok".
        add_test(NAME kr232_kernel_user_heap
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DPROGRAM=${KR232_FIXTURE_DIR}/user-heap.kr232
                    -DEXPECT_EXIT=0
                    -DEXPECT_TRANSCRIPT=user heap ok
                    -DMAX_STEPS=1000000
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
        # The kernel-mode blitter: an image without the kernel programs page 11
        # directly, so this checks the graphics byte mover without the
        # user/kernel boundary.
        add_test(NAME kr232_blit_kernel
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    "-DARGS=vm|${KR232_FIXTURE_DIR}/kernel-blit.kr232|--display|null|--max-steps|200000"
                    -DEXPECT_EXIT=0
                    "-DSTDOUT_CONTAINS=halted status 0"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
        # The kernel-mode runtime's memory path: libc.c's memcpy/memmove/memset
        # issue SYS directly, and the machine validates the request block, the
        # operation, the fill unit and both guest ranges before the host moves or
        # fills anything.
        add_test(NAME kr232_memory_kernel
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    "-DARGS=vm|${KR232_FIXTURE_DIR}/kernel-memory.kr232|--display|null|--max-steps|200000|--dump|display"
                    -DEXPECT_EXIT=0
                    "-DSTDOUT_CONTAINS=memory ok"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
        # A user image run without its kernel: SYSCALL reaches vector 9, whose
        # table word is zero, so the machine stops with the zero handler as PC.
        # The report must name the missing kernel handler, not just "trap 9".
        add_test(NAME kr232_syscall_no_handler
            COMMAND ${CMAKE_COMMAND}
                    -DVM=$<TARGET_FILE:kr232>
                    "-DARGS=vm|${KR232_FIXTURE_DIR}/user-exit42.kr232|--display|null|--max-steps|100000"
                    -DEXPECT_EXIT=126
                    "-DSTDERR_CONTAINS=trap 9 (system call) with no kernel handler"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
        # G-019: the one builder is also the one drift check. Every fixture, the
        # kernel included, is rebuilt from source through krc image and compared.
        add_test(NAME kr232_fixture_drift
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=${KRG_KRC}
                    -DROOT=${CMAKE_CURRENT_SOURCE_DIR}
                    -DRUNTIME=${KR232_RUNTIME_DIR}
                    -DBUILT=${KR232_FIXTURE_DIR}
                    -DWORK=${PROJECT_BINARY_DIR}/fixture-drift
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232FixtureDrift.cmake)
        set_tests_properties(kr232_fixture_drift PROPERTIES LABELS "integration")

        add_test(NAME kr232_kernel_packages
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=${KRG_KRC}
                    -DKRLD=${KRG_KRLD}
                    -DVM=$<TARGET_FILE:kr232>
                    -DKERNEL=${KR232_KERNEL_IMAGE}
                    -DRUNTIME=${KR232_RUNTIME_DIR}
                    -DINCLUDE=${KR232_SYSROOT_DIR}
                    -DFIXTURE=${KR232_PACKAGE_FIXTURE}
                    -DWORK=${PROJECT_BINARY_DIR}/packages
                    # Recaptured with the same corrected COPY_RECT semantics.
                    -DFRAME_HASH=057ec8b77f92cbe5
                    -DINPUT=z
                    -DBLANK_IMAGE=${KR232_FIXTURE_DIR}/blank-flip.kr232
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232UserPackages.cmake)
    endif()

    # Surface-2 process and command rows: help, version, schema and the named
    # diagnostics, all from the executable the driver owns.
    add_test(NAME kr232_version COMMAND $<TARGET_FILE:kr232> --version)
    set_tests_properties(kr232_version PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "krvm surface 2 \\(schema 2\\)")
    add_test(NAME kr232_help COMMAND $<TARGET_FILE:kr232> vm --help)
    set_tests_properties(kr232_help PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "krvm surface 2")
    add_test(NAME kr232_help_command COMMAND $<TARGET_FILE:kr232> help vm)
    set_tests_properties(kr232_help_command PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "run an image")
    add_test(NAME kr232_dump_schema COMMAND $<TARGET_FILE:kr232> --dump-schema)
    set_tests_properties(kr232_dump_schema PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "\\\"schema_version\\\": 2")
    add_test(NAME kr232_unknown_option
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|image.kr232|--bogus"
                -DEXPECT_EXIT=125
                "-DSTDERR_CONTAINS=kr232: unknown option '--bogus'"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_unknown_option PROPERTIES LABELS "unit")
    add_test(NAME kr232_na_option
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|image.kr232|--ram|1M"
                -DEXPECT_EXIT=125
                "-DSTDERR_CONTAINS=kr232: '--ram' is not applicable; kr232 memory is fixed by its image"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_na_option PROPERTIES LABELS "unit")
    # G-008: the scripted console bytes and keyboard events reach the devices.
    add_test(NAME kr232_console_input
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|${KR232_FIXTURE_DIR}/halt.bin|--base|0x08000000|--console-input|hello|--display|null|--max-steps|1000000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=halted status 0"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_console_input PROPERTIES LABELS "unit")
    add_test(NAME kr232_keyboard_input
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|${KR232_FIXTURE_DIR}/halt.bin|--base|0x08000000|--keyboard-input|A|--display|null|--max-steps|1000000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=halted status 0"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_keyboard_input PROPERTIES LABELS "unit")
    add_test(NAME kr232_input_files
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|${KR232_FIXTURE_DIR}/halt.bin|--base|0x08000000|--console-inputfile|${CMAKE_CURRENT_SOURCE_DIR}/kr232-isa.md|--keyboard-inputfile|${CMAKE_CURRENT_SOURCE_DIR}/kr232-isa.md|--display|null|--max-steps|1000000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=halted status 0"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_input_files PROPERTIES LABELS "unit")
    add_test(NAME kr232_missing_image
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm"
                -DEXPECT_EXIT=125
                "-DSTDERR_CONTAINS=kr232: 'vm' needs an image"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_missing_image PROPERTIES LABELS "unit")

    # Command rows and VM behaviour rows on the generated fixtures.
    add_test(NAME kr232_dis_command
        COMMAND $<TARGET_FILE:kr232> dis ${KR232_FIXTURE_DIR}/kernel-gate.bin)
    set_tests_properties(kr232_dis_command PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "ld r2, #0xfff08000")
    add_test(NAME kr232_size_command
        COMMAND $<TARGET_FILE:kr232> size ${KR232_FIXTURE_DIR}/user-exit42.kr232)
    set_tests_properties(kr232_size_command PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "container: entry=")
    add_test(NAME kr232_vm_frame_hash
        COMMAND $<TARGET_FILE:kr232> vm ${KR232_FIXTURE_DIR}/kernel-gate.bin
                --base 0x104 --max-steps 100 --display null --dump frame-hash)
    set_tests_properties(kr232_vm_frame_hash PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "frame [0-9a-f]+")
    add_test(NAME kr232_vm_transcript
        COMMAND $<TARGET_FILE:kr232> vm ${KR232_FIXTURE_DIR}/display-stdio.kr232
                --display-input Z --max-steps 2000000 --display null --dump display)
    set_tests_properties(kr232_vm_transcript PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "first=Z second=eof")
    # RT-02: 32-bit strtol/strtoul ERANGE and the sscanf conversions. The
    # fixture prints "convert scan ok" only when every case holds.
    add_test(NAME kr232_runtime_convert_scan
        COMMAND $<TARGET_FILE:kr232> vm ${KR232_FIXTURE_DIR}/runtime-convert-scan.kr232
                --max-steps 4000000 --display null --dump display)
    set_tests_properties(kr232_runtime_convert_scan PROPERTIES
        LABELS "unit" PASS_REGULAR_EXPRESSION "convert scan ok")
    # RT-02: full-runtime stdio/math/tmpfile and exit-family regressions.
    add_test(NAME kr232_runtime_stdio_math
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-stdio-math.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_stdio_math
                -DEXPECT_EXIT=0
                -DEXPECT_OUTPUT=stdio math ok
                -DCHECK_NO_TMPFILE=ON
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_quick_exit
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-exit-1.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_quick_exit
                -DEXPECT_EXIT=7
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_underscore_exit
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-exit-2.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_underscore_exit
                -DEXPECT_EXIT=7
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_abort
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-exit-3.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_abort
                -DEXPECT_EXIT=134
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_printf
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-printf.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_printf
                -DEXPECT_EXIT=0
                -DEXPECT_OUTPUT=printf ok
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_sysroot_lows
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-sysroot-lows.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_sysroot_lows
                -DEXPECT_EXIT=0
                -DEXPECT_OUTPUT=sysroot lows ok
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_assert_text
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-assert-text.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_assert_text
                -DEXPECT_EXIT=0
                "-DEXPECT_OUTPUT=captured:2 + 2 == 5"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_low_sweep
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-low-sweep.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_low_sweep
                -DEXPECT_EXIT=0
                -DEXPECT_OUTPUT=low sweep ok
                # stderr is now its own guest stream and defaults to the display;
                # the --dump display transcript intentionally contains it. Check
                # the host stderr mirror instead of treating the transcript as
                # stdout.
                -DEXPECT_STDERR=perror-probe
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_heap_double_free
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-heap-double-free.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_heap_double_free
                -DEXPECT_EXIT=0
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)
    add_test(NAME kr232_runtime_input_pending
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DIMAGE=${KR232_FIXTURE_DIR}/runtime-input-pending.kr232
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/runtime_input_pending
                -DKEYBOARD_INPUT=ab
                -DEXPECT_EXIT=0
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Runtime.cmake)

    # The presentation font scale (--display-font-scale): the standalone presenter
    # ships the krdbg DISPLAY default (130%), 100 is the native 8x16 cell, and a
    # committed frame is presented at its own size whatever the scale.
    add_test(NAME kr232_display_font_scale_default
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|${KR232_FIXTURE_DIR}/display-stdio.kr232|--display-input|Z|--display|null|--max-steps|2000000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=display: text 800x630"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_display_font_scale_default PROPERTIES LABELS "unit")
    add_test(NAME kr232_display_font_scale_native
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|${KR232_FIXTURE_DIR}/display-stdio.kr232|--display-input|Z|--display|null|--display-font-scale|100|--max-steps|2000000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=display: text 640x480"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_display_font_scale_native PROPERTIES LABELS "unit")
    add_test(NAME kr232_display_font_scale_out_of_range
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|${KR232_FIXTURE_DIR}/display-stdio.kr232|--display|null|--display-font-scale|10"
                -DEXPECT_EXIT=125
                "-DSTDERR_CONTAINS=kr232: invalid value for '--display-font-scale': '10' (out of range: 50..200)"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_display_font_scale_out_of_range PROPERTIES LABELS "unit")
    add_test(NAME kr232_display_framebuffer_unscaled
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|${KR232_FIXTURE_DIR}/blank-flip.kr232|--base|0x08000000|--display|null|--display-font-scale|200|--max-steps|200000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=display: framebuffer 800x600"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_display_framebuffer_unscaled PROPERTIES LABELS "unit")

    add_test(NAME kr232_budget_stop
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|${KR232_FIXTURE_DIR}/halt.bin|--base|0x08000000|--max-steps|1|--display|null"
                -DEXPECT_EXIT=124
                "-DSTDOUT_CONTAINS=stopped after"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_budget_stop PROPERTIES LABELS "unit")

    # G-006: the declared `disassembly` dump kind. The listing uses the family
    # shape (eight-digit address, encoded field, two spaces, text) exactly as
    # kr32's `--dump disassembly` does, and the run stops before executing. The
    # surface-2 model still lists only display/frame-hash for kr232 (the root owns
    # that table), so the row registers once the cell is declared.
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../../krcm/src/surface2/spec.cpp" _kr232_spec)
    if(_kr232_spec MATCHES "kDumpKr232[^\\n]*disassembly")
    add_test(NAME kr232_vm_disassembly
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                "-DARGS=vm|--dump|disassembly|--base|0x08000000|${KR232_FIXTURE_DIR}/halt.bin"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=08000000: "
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Cli.cmake)
    set_tests_properties(kr232_vm_disassembly PROPERTIES LABELS "unit")
    endif()

    # ASan/UBSan instrumented binaries embed runtime paths; the release
    # artifacts are what this check describes.
    if(NOT KRC_SANITIZE)
        add_test(NAME kr232_path_hygiene
            COMMAND ${CMAKE_COMMAND}
                "-DBINARY=$<TARGET_FILE:kr232>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckPathHygiene.cmake")
        set_tests_properties(kr232_path_hygiene PROPERTIES LABELS "hygiene")
        add_test(NAME kr232_path_hygiene_selftest
            COMMAND ${CMAKE_COMMAND} -DSELFTEST=ON
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckPathHygiene.cmake")
        set_tests_properties(kr232_path_hygiene_selftest PROPERTIES
            WILL_FAIL TRUE LABELS "hygiene")
    endif()
endif()

# One builder for every image the kr232 rows read: the kernel, the user programs and
# the CLI probes. It runs krc only -- `krc -c` for objects and `krc image` to link --
# so a fixture cannot come from a second toolchain path. G-019 removed the separate
# `kr232_kernel` target that used `krc image` beside a fixture builder that used
# `krld`; `krc image` is canonical because the tree already builds its kernel, OS
# images and packages with it, and one tool means one set of recorded-path and
# container defaults.
if(KR232_BUILD_KERNEL)
    add_custom_command(
        OUTPUT "${KR232_FIXTURE_DIR}/.stamp"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${KR232_FIXTURE_DIR}"
        COMMAND ${CMAKE_COMMAND}
                "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
                "-DKRC=${KRG_KRC}"
                "-DRUNTIME=${KR232_RUNTIME_DIR}"
                "-DOUT=${KR232_FIXTURE_DIR}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildKr232Fixtures.cmake"
        COMMAND ${CMAKE_COMMAND} -E touch "${KR232_FIXTURE_DIR}/.stamp"
        DEPENDS
            # The builder is krc; a compiler change must rebuild every image, or the
            # drift row reports a stale fixture as builder drift (G-019).
            $<TARGET_FILE:krc>
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildKr232Fixtures.cmake"
            "${CMAKE_CURRENT_SOURCE_DIR}/targets/kr232/kernel/kernel.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-exit42.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-echo.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-readcount.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-text.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-syscall-regs.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-calls.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-pointer-guard.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-blit.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-memory.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-sleep.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-blit.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-memory.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/blank-flip.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-gate.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/halt.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-draw.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trap-null.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trap-frameless.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/display-stdio.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-convert-scan.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-stdio-math.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-exit-family.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-printf.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-sysroot-lows.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-assert-text.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-low-sweep.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-heap-double-free.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/runtime-input-pending.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/../../krc/targets/kr232/runtime/input.c"
            "${KR232_RUNTIME_DIR}/crt0_user.s"
            "${KR232_RUNTIME_DIR}/crt0.s"
            "${KR232_RUNTIME_DIR}/libc_full.c"
            "${KR232_RUNTIME_DIR}/libc.c"
            "${KR232_RUNTIME_DIR}/libc_user.c"
            "${KR232_RUNTIME_DIR}/fileio_full.s"
            "${KR232_RUNTIME_DIR}/fileio_user.s"
            "${KR232_RUNTIME_DIR}/syscall.s"
            "${KR232_RUNTIME_DIR}/syscall6.s"
        COMMENT "Building the kr232 fixtures and kernel with krc"
        VERBATIM)
    add_custom_target(kr232_fixtures ALL DEPENDS "${KR232_FIXTURE_DIR}/.stamp")
endif()

# Rows measured at >=60 s on the x64 sanitizer host, minus the named kept
# representatives in scripts/extended-tests-policy.json: see
# scripts/x64-extended-tests.txt and scripts/update-extended-tests.ps1. Only
# this directory's kr232_ rows are labelled here; krc/tests and debugger read
# the same list for theirs.
set(KR_X64_EXTENDED_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/x64-extended-tests.txt")
if(EXISTS "${KR_X64_EXTENDED_FILE}")
    file(STRINGS "${KR_X64_EXTENDED_FILE}" KR_X64_EXTENDED_TESTS)
    foreach(_kr_x64_extended_test IN LISTS KR_X64_EXTENDED_TESTS)
        if(_kr_x64_extended_test MATCHES "^kr232_")
            if(TEST ${_kr_x64_extended_test})
                set_property(TEST ${_kr_x64_extended_test} APPEND PROPERTY LABELS "extended")
            else()
                message(WARNING "x64-extended list names unknown kr232 test '${_kr_x64_extended_test}'")
            endif()
        endif()
    endforeach()
endif()
