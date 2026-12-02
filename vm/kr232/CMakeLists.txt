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

add_executable(kr232-dis src/dis.cpp)
target_link_libraries(kr232-dis PRIVATE kr232_core kr232_warnings)
target_include_directories(kr232-dis PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_executable(kr232 src/main.cpp src/display.cpp)
# kr232_warnings carries the prefix-map flags, so every target with sources of
# its own links it. Linking it into kr232_core alone left main.cpp unmapped: the
# Linux binary then carried its build-host path and the hygiene check failed.
# krcm::vmcli carries the parser and the surface-1 tables main.cpp parses against.
target_link_libraries(kr232 PRIVATE kr232_core kr232_warnings krcm::vmcli)
# The display host is the only user of the presenter. The definition is always
# present so `src/display.cpp` has one branch to compile: with the package, the
# window and font; without it, a constructor that names KR232_WITH_PRESENTER.
if(KR232_WITH_PRESENTER)
    target_link_libraries(kr232 PRIVATE krcm::presenter)
    target_compile_definitions(kr232 PRIVATE KR232_HAS_PRESENTER=1)
else()
    target_compile_definitions(kr232 PRIVATE KR232_HAS_PRESENTER=0)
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
set(KR232_KERNEL_IMAGE "${PROJECT_BINARY_DIR}/kernel.kr232")
set(KR232_FIXTURE_DIR "${PROJECT_BINARY_DIR}/fixtures")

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
        tests/test_cli.cpp
        tests/test_decode.cpp
        tests/test_devices.cpp
        tests/test_frame.cpp
        tests/test_loader.cpp
        tests/test_machine.cpp
        tests/test_memory.cpp
        tests/test_version.cpp
    )
    # The decoding test reads Appendix A from the document rather than a copy of
    # it, so a vector cannot drift from the test that checks it.
    target_compile_definitions(kr232_tests PRIVATE
        "KR232_ISA_PATH=\"${CMAKE_CURRENT_SOURCE_DIR}/kr232-isa.md\"")
    # src/ carries cli.h, the VmSpec and exit-status mapping the CLI unit rows test;
    # it is not an installed header because it belongs to the front end, not the core.
    target_include_directories(kr232_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/tests"
        "${CMAKE_CURRENT_SOURCE_DIR}/src")
    # krcm::vmcli is the same surface the executable parses, so the unit rows check
    # the registration rather than a copy of it.
    target_link_libraries(kr232_tests PRIVATE kr232_core kr232_warnings krcm::vmcli)

    # The kernel is guest code the host compiler never sees, so it is checked in
    # and run here: a program's syscall exit must come back as the host status.
    # These rows read the generated fixtures and the kernel, which need krc and
    # krld; the compiler-less default suite registers its own rows only.
    if(KR232_BUILD_KERNEL)
    add_test(NAME kr232_kernel_user
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DKERNEL=${KR232_KERNEL_IMAGE}
                -DPROGRAM=${KR232_FIXTURE_DIR}/user-exit42.kr232
                -DEXPECT_EXIT=42
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)

    # One program that calls every entry in the kernel's table, including the
    # block-pointer drawing calls; the frame it commits is the golden.
    # DRAW_TEXT must say it is not supported rather than answer success: the
    # program exits 0 only when STATUS bit 0 ERROR came back through the kernel.
    # Every checked-in image must equal a fresh build of its source: a stale
    # fixture keeps passing tests against a program nobody has.

    add_test(NAME kr232_kernel_text_reports_error
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr232>
                -DKERNEL=${KR232_KERNEL_IMAGE}
                -DPROGRAM=${KR232_FIXTURE_DIR}/user-text.kr232
                -DEXPECT_EXIT=0
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)
    # The kernel's read call: the program echoes whatever the display holds, so the
    # text coming back out of the display grid proves the bytes reached user memory
    # and that standard input and output are the display, not the debug serial.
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
                -DFRAME_HASH=f6b786175f12b425
                -DBLANK_IMAGE=${KR232_FIXTURE_DIR}/blank-flip.kr232
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232Kernel.cmake)

    # Standard input and output are the display: printf reaches the terminal page
    # through SYS write and getchar consumes a scripted display key through SYS read,
    # then reports end of input once the host closes the source. The transcript is
    # the screen a reader would see.
    add_test(NAME kr232_display_stdio
        COMMAND kr232 vm "${KR232_FIXTURE_DIR}/display-stdio.kr232"
                --display-input Z --max-steps 2000000 --display=null
                --kr232.transcript)
    set_tests_properties(kr232_display_stdio PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "first=Z second=eof")

    # The package program names no call numbers: it prints, draws, flips and
    # asks for the mode through <kr232/*.h>, so this row fails when a package
    # does rather than when a test does. It needs the compiler to build.
    if(KR232_BUILD_KERNEL)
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
                    -DFRAME_HASH=659d051c4dc232e5
                    -DINPUT=z
                    -DBLANK_IMAGE=${KR232_FIXTURE_DIR}/blank-flip.kr232
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckKr232UserPackages.cmake)
    endif()

    add_test(NAME kr232_dis_flat
        COMMAND kr232-dis "${KR232_FIXTURE_DIR}/kernel-gate.bin")
    set_tests_properties(kr232_dis_flat PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "ld r2, #0xfff08000")



    add_test(NAME kr232_version COMMAND kr232_tests)
    set_tests_properties(kr232_version PROPERTIES LABELS "unit")

    # The CLI path: a flat image that exits through SYS 0, and the frame hash of
    # the machine it leaves behind. The hash of an uncommitted frame is the FNV
    # offset basis, so this also pins that the flag does not invent a frame.
    add_test(NAME kr232_cli_frame_hash
        COMMAND kr232 vm "${KR232_FIXTURE_DIR}/halt.bin"
                --base 0x08000000 --max-steps 10 --display=null
                --kr232.frame-hash)
    set_tests_properties(kr232_cli_frame_hash PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "frame cbf29ce484222325")

    # A zero budget is unlimited, so the image reaches its SYS exit instead of
    # stopping before the first instruction.
    add_test(NAME kr232_cli_zero_max_steps
        COMMAND kr232 vm "${KR232_FIXTURE_DIR}/halt.bin"
                --base 0x08000000 --max-steps 0 --display=null)
    set_tests_properties(kr232_cli_zero_max_steps PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "halted status")

    # The hand-encoded kernel image: two pixels into the aperture, a FLIP through
    # the framebuffer register, and a clean exit. The hash is what makes the run
    # reproducible across hosts and runs.
    add_test(NAME kr232_cli_kernel
        COMMAND kr232 vm "${KR232_FIXTURE_DIR}/kernel-draw.bin"
                --base 0x104 --max-steps 100 --display=null --kr232.frame-hash)
    set_tests_properties(kr232_cli_kernel PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "frame 1628b6c37bf7a2ad")

    # The trap report names the access, not just the vector. trap-null.bin reads
    # a word from address 0; the report must carry the address, the width, the
    # direction, the labelled instruction and the stack. --symbols takes a
    # `krc --dump-symbols` listing so the VM does not parse KDBG itself.
    add_test(NAME kr232_trap_address
        COMMAND $<TARGET_FILE:kr232> vm "${KR232_FIXTURE_DIR}/trap-null.bin"
                --base 0x104 --max-steps 1000000 --display=null
                --symbols "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trap-null.sym")
    set_tests_properties(kr232_trap_address PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "trap 4 \\(address error\\) at 0x00000000 while reading 4 bytes")

    add_test(NAME kr232_trap_label
        COMMAND $<TARGET_FILE:kr232> vm "${KR232_FIXTURE_DIR}/trap-null.bin"
                --base 0x104 --max-steps 1000000 --display=null
                --symbols "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trap-null.sym")
    set_tests_properties(kr232_trap_label PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "pc 0x00000104  _start")

    # The screen at the fault is printed too; before this, only a normal stop
    # reached the transcript.
    add_test(NAME kr232_trap_transcript
        COMMAND $<TARGET_FILE:kr232> vm "${KR232_FIXTURE_DIR}/trap-null.bin"
                --base 0x104 --max-steps 1000000 --display=null
                --kr232.transcript)
    set_tests_properties(kr232_trap_transcript PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "transcript:")

    # A fault in a function with no frame leaves FP zero, so the frame chain cannot
    # name the caller. The words above the interrupted SP still hold the return
    # address, and the scan reports it as a candidate.
    add_test(NAME kr232_trap_scan
        COMMAND $<TARGET_FILE:kr232> vm "${KR232_FIXTURE_DIR}/trap-frameless.bin"
                --base 0x200 --max-steps 1000000 --display=null
                --symbols "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trap-frameless.sym")
    set_tests_properties(kr232_trap_scan PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "scan from sp=0x[0-9a-f]+")

    add_test(NAME kr232_trap_scan_candidate
        COMMAND $<TARGET_FILE:kr232> vm "${KR232_FIXTURE_DIR}/trap-frameless.bin"
                --base 0x200 --max-steps 1000000 --display=null
                --symbols "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trap-frameless.sym")
    set_tests_properties(kr232_trap_scan_candidate PROPERTIES
        LABELS "unit"
        PASS_REGULAR_EXPRESSION "\\(candidate\\)")

    # Plan §6 item 4: the hash of the gate image must match the checked-in golden.
    add_test(NAME kr232_cli_kernel_golden
        COMMAND ${CMAKE_COMMAND}
            "-DEXE=$<TARGET_FILE:kr232>"
            "-DIMAGE=${KR232_FIXTURE_DIR}/kernel-gate.bin"
            "-DGOLDEN=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-gate.hash"
            "-DBLANK_IMAGE=${KR232_FIXTURE_DIR}/blank-flip.kr232"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckFrameHash.cmake")
    set_tests_properties(kr232_cli_kernel_golden PROPERTIES LABELS "unit")

    if(KR232_WITH_PRESENTER)
    # ADR 0074: the VM presents its own display. The same gate image that has a
    # checked-in frame hash prints that exact hash with the headless presenter
    # active, so the display run cannot change what the machine committed.
    add_test(NAME kr232_display_frame_hash
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|${KR232_FIXTURE_DIR}/kernel-gate.bin|--max-steps|100000|--display=null|--kr232.frame-hash"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=frame dddcd2efdafe5925|display: framebuffer 800x600"
            -DSTDERR_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_display_frame_hash PROPERTIES LABELS "unit")

    # The screenshot is the committed frame: a checked-in presentation hash and a
    # checked-in sha256 of the PPM, at the native size the summary names.
    add_test(NAME kr232_display_screenshot_frame
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DIMAGE=${KR232_FIXTURE_DIR}/kernel-gate.bin"
            "-DWORK=${PROJECT_BINARY_DIR}/display/kernel-gate"
            "-DARGS=--max-steps|100000"
            -DEXPECT_SOURCE=framebuffer
            -DEXPECT_SIZE=800x600
            "-DEXPECT_HASH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-gate.presentation-hash"
            "-DEXPECT_SHA_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-gate.screenshot.sha256"
            -P "${KR232_CHECK_DISPLAY}")
    set_tests_properties(kr232_display_screenshot_frame PROPERTIES LABELS "unit")

    # Text mode renders the terminal's TextDisplay through the presenter's font:
    # the display row is the glyph golden, not a guest artefact.
    add_test(NAME kr232_display_screenshot_text
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DIMAGE=${KR232_FIXTURE_DIR}/display-stdio.kr232"
            "-DWORK=${PROJECT_BINARY_DIR}/display/display-stdio"
            "-DARGS=--display-input|Z|--max-steps|2000000"
            -DEXPECT_SOURCE=text
            -DEXPECT_SIZE=640x480
            "-DEXPECT_HASH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/display-text.presentation-hash"
            "-DEXPECT_SHA_FILE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/display-text.screenshot.sha256"
            -P "${KR232_CHECK_DISPLAY}")
    set_tests_properties(kr232_display_screenshot_text PROPERTIES LABELS "unit")
    endif()

    # The deprecated spelling must be a pure alias: same image, same stdout, same
    # exit status as its canonical name, and exactly the fixed warning on stderr.
    add_test(NAME kr232_vmcli_alias_frame_hash
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DIMAGE=${KR232_FIXTURE_DIR}/halt.bin"
            "-DLEGACY=--base|0x08000000|--max-steps|10|--display=null|--frame-hash"
            "-DCANONICAL=--base|0x08000000|--max-steps|10|--display=null|--kr232.frame-hash"
            "-DEXPECT_EXIT=0"
            "-DSTDOUT_CONTAINS=frame cbf29ce484222325"
            "-DWARNING_FROM=--frame-hash" "-DWARNING_TO=--kr232.frame-hash"
            -P "${KR232_CHECK_VMCLI_ALIAS}")
    set_tests_properties(kr232_vmcli_alias_frame_hash PROPERTIES LABELS "unit")

    add_test(NAME kr232_vmcli_alias_transcript
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DIMAGE=${KR232_FIXTURE_DIR}/kernel-draw.bin"
            "-DLEGACY=--base|0x104|--max-steps|100|--display=null|--transcript"
            "-DCANONICAL=--base|0x104|--max-steps|100|--display=null|--kr232.transcript"
            "-DEXPECT_EXIT=0"
            "-DSTDOUT_CONTAINS=transcript:"
            "-DWARNING_FROM=--transcript" "-DWARNING_TO=--kr232.transcript"
            -P "${KR232_CHECK_VMCLI_ALIAS}")
    set_tests_properties(kr232_vmcli_alias_transcript PROPERTIES LABELS "unit")

    add_test(NAME kr232_vmcli_alias_user
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DIMAGE=${KR232_KERNEL_IMAGE}"
            "-DPROGRAM=${KR232_FIXTURE_DIR}/user-exit42.kr232"
            "-DLEGACY=--max-steps|200000|--display=null|--kr232.transcript|--user|<PROGRAM>"
            "-DCANONICAL=--max-steps|200000|--display=null|--kr232.transcript|--kr232.user|<PROGRAM>"
            "-DEXPECT_EXIT=42"
            "-DSTDOUT_CONTAINS=transcript:"
            "-DWARNING_FROM=--user" "-DWARNING_TO=--kr232.user"
            -P "${KR232_CHECK_VMCLI_ALIAS}")
    set_tests_properties(kr232_vmcli_alias_user PROPERTIES LABELS "unit")

    add_test(NAME kr232_vmcli_alias_input
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DIMAGE=${KR232_KERNEL_IMAGE}"
            "-DPROGRAM=${KR232_FIXTURE_DIR}/user-echo.kr232"
            "-DLEGACY=--max-steps|200000|--display=null|--kr232.transcript|--kr232.user|<PROGRAM>|--input|hey!"
            "-DCANONICAL=--max-steps|200000|--display=null|--kr232.transcript|--kr232.user|<PROGRAM>|--display-input|hey!"
            "-DEXPECT_EXIT=0"
            "-DSTDOUT_CONTAINS=hey!"
            "-DWARNING_FROM=--input" "-DWARNING_TO=--display-input"
            -P "${KR232_CHECK_VMCLI_ALIAS}")
    set_tests_properties(kr232_vmcli_alias_input PROPERTIES LABELS "unit")

    # The old --inputfile also fell back to stdin; the deprecated spelling keeps
    # that. The program reads the script and exits with the byte count without
    # writing anything, so the console echo the fallback adds cannot hide the
    # equality: both runs must queue the same bytes and stop with the same status.
    add_test(NAME kr232_vmcli_alias_inputfile
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DIMAGE=${KR232_KERNEL_IMAGE}"
            "-DPROGRAM=${KR232_FIXTURE_DIR}/user-readcount.kr232"
            "-DWORK=${PROJECT_BINARY_DIR}/vmcli-alias-inputfile"
            "-DINPUT_TEXT=hey!"
            "-DLEGACY=--max-steps|200000|--display=null|--kr232.user|<PROGRAM>|--inputfile|<INPUT>"
            "-DCANONICAL=--max-steps|200000|--display=null|--kr232.user|<PROGRAM>|--display-inputfile|<INPUT>"
            "-DEXPECT_EXIT=4"
            "-DSTDOUT_CONTAINS=halted status 4 after"
            "-DWARNING_FROM=--inputfile" "-DWARNING_TO=--display-inputfile"
            -P "${KR232_CHECK_VMCLI_ALIAS}")
    set_tests_properties(kr232_vmcli_alias_inputfile PROPERTIES LABELS "unit")

    # Options may precede the image: the image is the only positional argument, not
    # the first one.
    add_test(NAME kr232_vmcli_image_after_options
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|--base|0x08000000|--max-steps|10|${KR232_FIXTURE_DIR}/halt.bin|--display=null"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=halted status 0"
            -DSTDERR_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_vmcli_image_after_options PROPERTIES LABELS "unit")

    # `--` ends the options: a word that looks like one after it is the guest's.
    add_test(NAME kr232_vmcli_end_of_options
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|${KR232_FIXTURE_DIR}/halt.bin|--base|0x08000000|--max-steps|10|--display=null|--|--bogus"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=halted status 0"
            -DSTDERR_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_vmcli_end_of_options PROPERTIES LABELS "unit")

    # Budget, trap, clean halt and a guest status under both exit policies.
    add_test(NAME kr232_vmcli_exit_codes
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DHALT=${KR232_FIXTURE_DIR}/halt.bin"
            "-DTRAP=${KR232_FIXTURE_DIR}/trap-null.bin"
            "-DKERNEL=${KR232_KERNEL_IMAGE}"
            "-DPROGRAM=${KR232_FIXTURE_DIR}/user-exit42.kr232"
            -P "${KR232_CHECK_VMCLI_EXIT_CODES}")
    set_tests_properties(kr232_vmcli_exit_codes PROPERTIES LABELS "unit")

    # --stats prints the execution total when the run stops; kr232 counts
    # instructions, which is the unit the family table publishes for it.
    add_test(NAME kr232_vmcli_stats
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|${KR232_FIXTURE_DIR}/halt.bin|--base|0x08000000|--max-steps|10|--display=null|--stats"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=stats: 2 instructions"
            -DSTDERR_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_vmcli_stats PROPERTIES LABELS "unit")
    endif()

    # The surface-1 CLI rows that need no guest image: help, the version tuple, the
    # schema document and the diagnostics. They run in the default suite too, so the
    # contract is checked on a tree configured without krc.
    add_test(NAME kr232_vmcli_help
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|--help"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=usage: kr232 vm <image> [options] [-- guest args]|--kr232.frame-hash|--quiet|Aliases|surface: krvm surface 1|default: 0)|default: window)"
            -DSTDERR_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_vmcli_help PROPERTIES LABELS "unit")

    add_test(NAME kr232_vmcli_help_short
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|-h"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=usage: kr232 vm <image>"
            -DSTDERR_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_vmcli_help_short PROPERTIES LABELS "unit")

    # The version tuple begins with the surface token; the executable-level spelling
    # predates the `vm` word and prints the same tuple.
    add_test(NAME kr232_vmcli_version
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|--version"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=krvm surface 1 (schema 1)|kr232 0.1.0"
            -DSTDERR_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_vmcli_version PROPERTIES LABELS "unit")

    add_test(NAME kr232_vmcli_version_executable
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=--version"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=krvm surface 1 (schema 1)|kr232 0.1.0"
            -DSTDERR_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_vmcli_version_executable PROPERTIES LABELS "unit")

    # --dump-schema is the family document, byte-identical on every VM: compare it
    # with the checked-in golden in the compiler checkout, twice.
    add_test(NAME kr232_vmcli_dump_schema
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DWORK=${KR232_VMCLI_SCHEMA_WORK}/golden"
            -DMODE=golden
            "-DGOLDEN=${KR232_VMCLI_GOLDEN}"
            -P "${KR232_CHECK_VMCLI_SCHEMA}")
    set_tests_properties(kr232_vmcli_dump_schema PROPERTIES LABELS "unit")

    # The same document, parsed and checked against docs/vm-cli.schema.json. Node is
    # the repository's script runtime (the ISA lint uses it); the row exists only
    # where it can run, so the gate's row count names the skip.
    if(KR232_NODE_EXECUTABLE)
        add_test(NAME kr232_vmcli_schema_valid
            COMMAND ${CMAKE_COMMAND}
                "-DVM=$<TARGET_FILE:kr232>"
                "-DWORK=${KR232_VMCLI_SCHEMA_WORK}/validate"
                -DMODE=validate
                "-DNODE=${KR232_NODE_EXECUTABLE}"
                "-DSCHEMA=${KR232_VMCLI_SCHEMA}"
                "-DVALIDATOR=${CMAKE_CURRENT_SOURCE_DIR}/tools/check-vmcli-schema.mjs"
                -P "${KR232_CHECK_VMCLI_SCHEMA}")
        set_tests_properties(kr232_vmcli_schema_valid PROPERTIES LABELS "unit")
    else()
        message(STATUS "kr232: node not found; the --dump-schema schema-validation row is not registered")
    endif()

    add_test(NAME kr232_vmcli_diagnostics
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            -P "${KR232_CHECK_VMCLI_DIAGNOSTICS}")
    set_tests_properties(kr232_vmcli_diagnostics PROPERTIES LABELS "unit")

    add_test(NAME kr232_vmcli_strict_integer
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            -P "${KR232_CHECK_VMCLI_INTEGERS}")
    set_tests_properties(kr232_vmcli_strict_integer PROPERTIES LABELS "unit")

    add_test(NAME kr232_vmcli_exit_policy_host
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            -P "${KR232_CHECK_VMCLI_EXIT_POLICY}")
    set_tests_properties(kr232_vmcli_exit_policy_host PROPERTIES LABELS "unit")

    # The display modes are an enum, and an unknown word is rejected by the same
    # parser sentence as every other option. No guest image is read: the value is
    # checked before the image is opened, so this row runs without krc.
    add_test(NAME kr232_display_invalid_value
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|image.kr232|--display=wide"
            -DEXPECT_EXIT=2
            "-DSTDERR_CONTAINS=kr232: invalid value for '--display': 'wide' (expected one of auto|window|headless|null)"
            -DSTDOUT_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_display_invalid_value PROPERTIES LABELS "unit")

    # Presentation is on by default, so a renderer choice is a modifier of the
    # default window rather than a usage error. The run names a missing image on
    # purpose: the loader reports it before any presenter is created, so the row
    # proves the option is accepted without opening a window.
    add_test(NAME kr232_display_source_without_display
        COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr232>"
            "-DARGS=vm|image.kr232|--display-source=text"
            -DEXPECT_EXIT=2
            "-DSTDERR_CONTAINS=kr232: cannot read 'image.kr232'"
            -DSTDOUT_EMPTY=1
            -P "${KR232_CHECK_VMCLI}")
    set_tests_properties(kr232_display_source_without_display PROPERTIES LABELS "unit")

    add_test(NAME kr232_path_hygiene
        COMMAND ${CMAKE_COMMAND}
            "-DBINARY=$<TARGET_FILE:kr232>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckPathHygiene.cmake")
    set_tests_properties(kr232_path_hygiene PROPERTIES LABELS "hygiene")

    # The check is only worth having if it can fail: this one is fed a path on
    # purpose and passes only by failing.
    add_test(NAME kr232_path_hygiene_selftest
        COMMAND ${CMAKE_COMMAND} -DSELFTEST=ON
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckPathHygiene.cmake")
    set_tests_properties(kr232_path_hygiene_selftest PROPERTIES
        WILL_FAIL TRUE LABELS "hygiene")
endif()

# The kernel is guest code: it is built by krc from the prefix, never by the host
# compiler, and the option is OFF so M1-M3 need no compiler at all.
# The kernel target uses the toolchain resolved above by cmake/KrGuest.cmake;
# this block only registers it, so there is one place that decides where krc is.
if(KR232_BUILD_KERNEL)
    add_custom_target(kr232_kernel ALL
        # Compiled from the source root with a relative path: the assembler
        # records the path it is given in the debug section, so an absolute one
        # makes the image depend on the host that built it (E3).
        COMMAND "${KRG_KRC}" -c --target kr232
                "targets/kr232/kernel/kernel.s"
                -o "${PROJECT_BINARY_DIR}/kernel.o"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        # One tool: `krc image` links the object into the target's container, so
        # the kernel no longer needs krld as a second step (B5).
        COMMAND "${KRG_KRC}" image --target=kr232 --entry=_start
                --source-root=${CMAKE_CURRENT_SOURCE_DIR}
                "${PROJECT_BINARY_DIR}/kernel.o"
                -o "${KR232_KERNEL_IMAGE}"
        COMMENT "Building the kr232 kernel with krc from the prefix"
        VERBATIM)
endif()

# The fixtures are images of programs whose sources are in the tree; build them
# so a clean tree has every input the tests read.
if(KR232_BUILD_KERNEL)
    add_custom_command(
        OUTPUT "${KR232_FIXTURE_DIR}/.stamp"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${KR232_FIXTURE_DIR}"
        COMMAND ${CMAKE_COMMAND}
                "-DROOT=${CMAKE_CURRENT_SOURCE_DIR}"
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DRUNTIME=${KR232_RUNTIME_DIR}"
                "-DOUT=${KR232_FIXTURE_DIR}"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildKr232Fixtures.cmake"
        COMMAND ${CMAKE_COMMAND} -E touch "${KR232_FIXTURE_DIR}/.stamp"
        DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/cmake/BuildKr232Fixtures.cmake"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-exit42.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-echo.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-readcount.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-text.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/user-calls.c"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/blank-flip.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-gate.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/halt.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kernel-draw.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trap-null.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/trap-frameless.s"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/display-stdio.c"
            "${KR232_RUNTIME_DIR}/crt0_user.s"
            "${KR232_RUNTIME_DIR}/crt0.s"
            "${KR232_RUNTIME_DIR}/libc_full.c"
            "${KR232_RUNTIME_DIR}/fileio_full.s"
            "${KR232_RUNTIME_DIR}/syscall6.s"
        COMMENT "Building the kr232 test fixtures"
        VERBATIM)
    add_custom_target(kr232_fixtures ALL DEPENDS "${KR232_FIXTURE_DIR}/.stamp")
endif()