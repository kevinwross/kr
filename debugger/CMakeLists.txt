cmake_minimum_required(VERSION 3.28)
project(krdbg VERSION 0.2.0 LANGUAGES CXX)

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
    src/core/session.cpp
    src/core/debug_info.cpp
    src/core/settings_json.cpp
    src/core/settings_host.cpp
    src/core/tool_settings.cpp
    src/core/variables.cpp
    src/core/fake_target.cpp
    src/core/fake_debug_info.cpp
)
target_include_directories(krdbg_core
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/core"
)
target_link_libraries(krdbg_core PRIVATE krdbg_warnings)
# The adapter table lives in the compiler's headers, and every part of krdbg that
# names a target should read that table rather than carry its own copy.
target_link_libraries(krdbg_core PUBLIC krc::toolchain)

# Host-side process and build chain. It runs installed krc/krld; no compiler
# code is linked into krdbg.
add_library(krdbg_host STATIC
    src/host/process.cpp
    src/host/build_chain.cpp
)
target_include_directories(krdbg_host
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src/host"
)
target_link_libraries(krdbg_host PUBLIC krdbg_core krc::toolchain PRIVATE krdbg_warnings)

# KDBG translation. The decoder is the compiler's krc::debug target; only
# src/kdbg and tests/test_kdbg.cpp include krc/debug/kdbg.h, and only they see a
# KdbgImage (the test builds records no compiler path emits yet).
add_library(krdbg_kdbg STATIC src/kdbg/kdbg.cpp)
target_include_directories(krdbg_kdbg
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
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
    src/ui/canvas.cpp
    src/ui/embedded_fonts.cpp
    src/ui/surface.cpp
)
target_include_directories(krdbg_ui
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src/ui"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb"
)
target_link_libraries(krdbg_ui PUBLIC krdbg_core PRIVATE krdbg_warnings)

# The null presenter always exists: tests link it regardless of the presenter
# the application uses.
add_library(krdbg_platform_null STATIC src/platform/null/window.cpp)
target_include_directories(krdbg_platform_null
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(krdbg_platform_null
    PUBLIC krdbg_ui PRIVATE krdbg_warnings)

if(KRDBG_PLATFORM STREQUAL "win32")
    add_library(krdbg_platform_win32 STATIC src/platform/win32/window.cpp)
    target_include_directories(krdbg_platform_win32
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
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
    add_library(krdbg_platform_sdl2 STATIC src/platform/sdl2/window.cpp)
    target_include_directories(krdbg_platform_sdl2
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
    target_link_libraries(krdbg_platform_sdl2
        PUBLIC krdbg_ui PRIVATE krdbg_warnings ${KRDBG_SDL2_TARGET})
    set(KRDBG_PLATFORM_TARGET krdbg_platform_sdl2)
else()
    set(KRDBG_PLATFORM_TARGET krdbg_platform_null)
endif()

add_executable(krdbg_demo apps/demo/main.cpp)
# The adapter table is the compiler's; the demo reads it rather than its own list.
target_link_libraries(krdbg_demo PRIVATE krc::toolchain)
target_link_libraries(krdbg_demo PRIVATE
    krdbg_ui krdbg_host ${KRDBG_PLATFORM_TARGET} krdbg_warnings)
if(KRDBG_KR32_ADAPTER)
    target_link_libraries(krdbg_demo PRIVATE krdbg_kr32)
    target_compile_definitions(krdbg_demo PRIVATE KRDBG_HAVE_KR32=1)
endif()
if(KRDBG_KR216_ADAPTER)
    target_link_libraries(krdbg_demo PRIVATE krdbg_kr216)
    target_compile_definitions(krdbg_demo PRIVATE KRDBG_HAVE_KR216=1)
endif()
if(KRDBG_KR232_ADAPTER)
    target_link_libraries(krdbg_demo PRIVATE krdbg_kr232)
    target_compile_definitions(krdbg_demo PRIVATE KRDBG_HAVE_KR232=1)
endif()

# External tool contract: schema and values as JSON without the UI.
add_executable(krdbg_settings apps/settings_cli/main.cpp)
target_link_libraries(krdbg_settings PRIVATE krdbg_core krdbg_warnings)

enable_testing()

if(KRDBG_BUILD_TESTS)
    add_executable(krdbg_tests
        tests/test_main.cpp
        tests/test_canvas.cpp
        tests/test_fake_target.cpp
        tests/test_debug_info.cpp
        tests/test_lookup.cpp
        tests/test_merge.cpp
        tests/test_variables.cpp
        tests/test_kdbg.cpp
        tests/test_session.cpp
        tests/test_settings_json.cpp
        tests/test_settings_host.cpp
        tests/test_scroll.cpp
        tests/test_surface.cpp
        tests/test_display_dirty.cpp
        tests/test_video_fit.cpp
        tests/test_golden.cpp
        tests/test_version.cpp
    )
    target_link_libraries(krdbg_tests PRIVATE
        krdbg_ui krdbg_kdbg krdbg_host krdbg_platform_null krdbg_warnings)
    target_include_directories(krdbg_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
    # test_kdbg builds KdbgImage payloads to cover records no compiler path emits
    # yet (Track B Location records, the F display-name/symbol pair). The
    # decoder's headers stay out of the product targets: krdbg_kdbg is the only
    # library that carries a KdbgImage.
    target_link_libraries(krdbg_tests PRIVATE krc::debug)
    target_compile_definitions(krdbg_tests PRIVATE
        KRDBG_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/goldens"
        KRDBG_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kdbg"
        KRDBG_PROJECT_VERSION="${PROJECT_VERSION}"
        KRDBG_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    # Popped-out window input has its own binary because the presenter factory
    # may have exactly one definition per executable: krdbg_tests links the null
    # presenter, whose IVideoWindow::poll never yields an event, so the surface's
    # forward_video_key() route is unreachable there. This target links
    # tests/test_presenter.cpp instead — a null presenter clone that a test can
    # feed events through — which is the only way to type into a window the
    # surface owns.
    add_executable(krdbg_video_input_tests
        tests/test_main.cpp
        tests/test_surface_video_input.cpp
        tests/test_presenter.cpp
    )
    target_link_libraries(krdbg_video_input_tests PRIVATE krdbg_ui krdbg_warnings)
    add_test(NAME krdbg_video_input COMMAND krdbg_video_input_tests)

    if(KRDBG_KR32_ADAPTER OR KRDBG_KR216_ADAPTER OR KRDBG_KR232_ADAPTER)
        target_sources(krdbg_tests PRIVATE tests/test_host_build.cpp)
    endif()
    if(KRDBG_KR32_ADAPTER)
        target_sources(krdbg_tests PRIVATE tests/test_kr32_adapter.cpp)
        target_link_libraries(krdbg_tests PRIVATE krdbg_kr32)
        target_compile_definitions(krdbg_tests PRIVATE
            KRDBG_HAVE_KR32=1
            KRDBG_KR32_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/m3.kr32")
    endif()
    if(KRDBG_KR232_ADAPTER)
        # The kr232 adapter's tests are their own binary on purpose: linking any
        # adapter into krdbg_tests shifts the surface render hashes, which is a
        # property of the golden scheme rather than of this adapter (the kr216
        # adapter breaks the same thirteen). Keeping the UI goldens measured
        # without an adapter linked is the part that can be fixed here.
        add_executable(krdbg_kr232_tests
            tests/test_main.cpp
            tests/test_kr232_adapter.cpp
            tests/test_kr232_scenarios.cpp
            tests/test_kr232_symbols.cpp
            tests/test_host_build.cpp
            tests/test_app_smoke.cpp
        )
        target_link_libraries(krdbg_kr232_tests PRIVATE
            krdbg_core krdbg_kdbg krdbg_kr232 krdbg_host krdbg_warnings)
        target_compile_definitions(krdbg_kr232_tests PRIVATE
            KRDBG_HAVE_KR232=1
            KRDBG_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            KRDBG_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/goldens"
            KRDBG_KR232_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/loaded.kr232")
        add_test(NAME krdbg_kr232_unit COMMAND krdbg_kr232_tests)
        set_tests_properties(krdbg_kr232_unit PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        # Symbol fidelity: source lines, locals/kinds, globals, call stacks and
        # the -O1 home-slot guarantee, all through the session API on the
        # fixtures tests/fixtures/kr232/src/. The phase2_* cases in that file
        # assert the internal-linkage records (an F record for every function,
        # G records for file-scope statics); they stayed red until the producer
        # and the regenerated fixtures provided them, and they remain as the
        # regression for that contract.
        add_test(NAME krdbg_kr232_symbols
            COMMAND krdbg_kr232_tests --filter kr232_symbols)
        set_tests_properties(krdbg_kr232_symbols PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            # Guards against a misnamed filter passing with no test run.
            PASS_REGULAR_EXPRESSION "kr232_symbols_")
        # The M7.10 smoke: the gate fails if loading loaded.kr232 through the
        # adapter or one instruction step regresses.
        add_test(NAME krdbg_kr232_app_smoke
            COMMAND krdbg_kr232_tests --filter kr232_app_smoke)
        set_tests_properties(krdbg_kr232_app_smoke PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        # The M7.12 kernel+user path: load the kernel and the user program, run
        # to the user entry, render one frame, then RESET the pair.
        add_test(NAME krdbg_kr232_kernel_pair
            COMMAND krdbg_demo --headless
                --kr232-kernel "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/kernel.kr232"
                --kr232-program "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/userprint.kr232"
                --source-root "${PROJECT_SOURCE_DIR}/../krc"
                --reset)
        set_tests_properties(krdbg_kr232_kernel_pair PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        # Headless surface rows for A2/A3/A12/A14: a scripted run reaches a halt
        # through the surface tick path, RESET keeps the image loadable, and a
        # line breakpoint renders without a window.
        add_test(NAME krdbg_kr232_running_row
            COMMAND krdbg_demo --headless
                --kr232 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/session.kr232"
                --state running --ticks 3)
        add_test(NAME krdbg_kr232_reset_row
            COMMAND krdbg_demo --headless
                --kr232 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/loaded.kr232"
                --reset)
        add_test(NAME krdbg_kr232_breakpoint_row
            COMMAND krdbg_demo --headless
                --kr232 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/session.kr232"
                --break-line 5)
        # A17: the status bar names the stop reason. `session.kr232` exits 7, so
        # the halted text is fixed even though the frame header's instruction
        # rate varies.
        add_test(NAME krdbg_kr232_status_row
            COMMAND krdbg_demo --headless
                --kr232 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/session.kr232"
                --state running --ticks 3 --print-status)
        set_tests_properties(krdbg_kr232_status_row PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            PASS_REGULAR_EXPRESSION "status: halted: halted with status 7")
        set_tests_properties(
            krdbg_kr232_running_row krdbg_kr232_reset_row
            krdbg_kr232_breakpoint_row PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        # M7.25: the multi-file startrekng scenario. The image is built by
        # scripts/build-startrekng-kr232.ps1 into the transient build tree; when
        # it is absent (a clean checkout that has not run the script) the row is
        # not registered rather than failing on a missing fixture.
        set(KRDBG_STARTREKNG_IMAGE
            "${CMAKE_CURRENT_SOURCE_DIR}/build/startrekng-kr232/startrekng_script.kr232")
        if(EXISTS "${KRDBG_STARTREKNG_IMAGE}")
            # The image is compiler-built, so its debug payload can differ by
            # host toolchain; record the rendered hash each platform's build
            # produces for the same scripted image. Re-recorded 2026-11-27 after
            # the display split moved the scripted session's output to the
            # DISPLAY tab. The image is rebuilt from the current runtime by
            # scripts/build-startrekng-kr232.ps1 (Windows) and .sh (Linux).
            if(WIN32)
                set(KRDBG_STARTREKNG_HASH "ABD6FCE50FF64EC3")
            else()
                set(KRDBG_STARTREKNG_HASH "61489E50CDD8D9E6")
            endif()
            add_test(NAME krdbg_kr232_startrekng_golden
                COMMAND krdbg_demo --headless
                    --kr232 "${KRDBG_STARTREKNG_IMAGE}"
                    --source-root "${PROJECT_SOURCE_DIR}/../krc"
                    --no-stop-at-main)
            set_tests_properties(krdbg_kr232_startrekng_golden PROPERTIES
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                PASS_REGULAR_EXPRESSION "frame hash ${KRDBG_STARTREKNG_HASH}")
        endif()
        # P2 kr232 state goldens: a breakpoint set without executing and the
        # settings dialog over a real image. The breakpoint/variables states
        # render the resolved source path, so the frame hash differs between
        # Windows and Linux; each platform records its own value (the settings
        # state has no path-bearing text and stays cross-platform).
        if(WIN32)
            set(_kr232_breakpoint_golden goldens/kr232-breakpoint.hash)
            set(_kr232_variables_golden goldens/kr232-variables.hash)
        else()
            set(_kr232_breakpoint_golden goldens/kr232-breakpoint-linux.hash)
            set(_kr232_variables_golden goldens/kr232-variables-linux.hash)
        endif()
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${_kr232_breakpoint_golden}"
             KRDBG_KR232_BREAKPOINT_HASH)
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/goldens/kr232-settings.hash"
             KRDBG_KR232_SETTINGS_HASH)
        string(STRIP "${KRDBG_KR232_BREAKPOINT_HASH}" KRDBG_KR232_BREAKPOINT_HASH)
        string(STRIP "${KRDBG_KR232_SETTINGS_HASH}" KRDBG_KR232_SETTINGS_HASH)
        add_test(NAME krdbg_kr232_breakpoint_golden
            COMMAND krdbg_demo --headless
                --kr232 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/session.kr232"
                --break-line 5 --no-stop-at-main)
        set_tests_properties(krdbg_kr232_breakpoint_golden PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            PASS_REGULAR_EXPRESSION "frame hash ${KRDBG_KR232_BREAKPOINT_HASH}")
        add_test(NAME krdbg_kr232_settings_golden
            COMMAND krdbg_demo --headless
                --kr232 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/loaded.kr232"
                --state settings --no-stop-at-main)
        set_tests_properties(krdbg_kr232_settings_golden PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            PASS_REGULAR_EXPRESSION "frame hash ${KRDBG_KR232_SETTINGS_HASH}")
        file(READ "${CMAKE_CURRENT_SOURCE_DIR}/${_kr232_variables_golden}"
             KRDBG_KR232_VARIABLES_HASH)
        string(STRIP "${KRDBG_KR232_VARIABLES_HASH}" KRDBG_KR232_VARIABLES_HASH)
        add_test(NAME krdbg_kr232_variables_golden
            COMMAND krdbg_demo --headless
                --kr232 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/aggregate.kr232"
                --no-stop-at-main --click 8,753 --click 8,769)
        set_tests_properties(krdbg_kr232_variables_golden PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            PASS_REGULAR_EXPRESSION "frame hash ${KRDBG_KR232_VARIABLES_HASH}")
    endif()
    if(KRDBG_KR216_ADAPTER)
        # The kr216 adapter's tests are their own binary for the same reason as
        # kr232's below: linking an adapter into krdbg_tests shifts the surface
        # render hashes, and the UI goldens must be measured without one linked.
        add_executable(krdbg_kr216_tests
            tests/test_main.cpp
            tests/test_kr216_adapter.cpp
            tests/test_kr216_scenarios.cpp
        )
        target_link_libraries(krdbg_kr216_tests PRIVATE
            krdbg_core krdbg_kdbg krdbg_kr216 krdbg_warnings)
        target_compile_definitions(krdbg_kr216_tests PRIVATE
            KRDBG_HAVE_KR216=1
            KRDBG_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}"
            KRDBG_KR216_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216")
        add_test(NAME krdbg_kr216_unit COMMAND krdbg_kr216_tests)
        set_tests_properties(krdbg_kr216_unit PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        # The M7.10-shaped smoke: an adapter-enabled build loads a committed
        # image, names its source and steps one instruction.
        add_test(NAME krdbg_kr216_app_smoke
            COMMAND krdbg_kr216_tests --filter kr216_app_smoke)
        set_tests_properties(krdbg_kr216_app_smoke PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            # Guards against a misnamed filter passing with no test run.
            PASS_REGULAR_EXPRESSION "kr216_app_smoke_")
        # Headless surface rows: a scripted run reaches the halt through the
        # surface tick path, RESET keeps the image loadable, and a line
        # breakpoint renders without a window.
        add_test(NAME krdbg_kr216_running_row
            COMMAND krdbg_demo --headless
                --kr216 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216/session.kr216"
                --state running --ticks 3)
        add_test(NAME krdbg_kr216_reset_row
            COMMAND krdbg_demo --headless
                --kr216 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216/loaded.kr216"
                --reset)
        add_test(NAME krdbg_kr216_breakpoint_row
            COMMAND krdbg_demo --headless
                --kr216 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216/session.kr216"
                --break-line 20)
        set_tests_properties(
            krdbg_kr216_running_row krdbg_kr216_reset_row
            krdbg_kr216_breakpoint_row PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        # The status bar names the stop reason: the session fixture exits 7, so
        # the halted text is fixed even though the frame header varies.
        add_test(NAME krdbg_kr216_status_row
            COMMAND krdbg_demo --headless
                --kr216 "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216/session.kr216"
                --state running --ticks 3 --print-status)
        set_tests_properties(krdbg_kr216_status_row PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            PASS_REGULAR_EXPRESSION "status: halted: target exited with code 7")
        # The real tictactoe example on the DISPLAY, built by
        # scripts/build-tictactoe-kr216.ps1 (.sh on Linux) into the transient build
        # tree. Like startrekng, the row is registered only when the image exists.
        set(KRDBG_KR216_TICTACTOE
            "${CMAKE_CURRENT_SOURCE_DIR}/build/tictactoe-kr216/tictactoe.kr216")
        if(EXISTS "${KRDBG_KR216_TICTACTOE}")
            target_compile_definitions(krdbg_kr216_tests PRIVATE
                KRDBG_KR216_TICTACTOE="${KRDBG_KR216_TICTACTOE}")
            add_test(NAME krdbg_kr216_tictactoe
                COMMAND krdbg_kr216_tests --filter kr216_scenario_tictactoe_display)
            set_tests_properties(krdbg_kr216_tictactoe PROPERTIES
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                # Guards against a misnamed filter passing with no test run.
                PASS_REGULAR_EXPRESSION "kr216_scenario_tictactoe_display")
        endif()
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        # ARM64 runs the functional checks and records its own hash separately
        # (PLAN.md M0.7.4); the x64 golden comparison stays an x64 check.
        add_test(NAME krdbg_unit COMMAND krdbg_tests --exclude golden)
    else()
        add_test(NAME krdbg_unit COMMAND krdbg_tests)
    endif()
    set_tests_properties(krdbg_unit PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")

# Canonical roots for the fixture-drift rows: a process working directory
# must not contain `..` segments.
file(REAL_PATH "${PROJECT_SOURCE_DIR}/../krc" KRDBG_KRC_SOURCE_ROOT)
file(REAL_PATH "${PROJECT_SOURCE_DIR}/../vm/kr232" KRDBG_KR232_SOURCE_ROOT)
file(REAL_PATH "${PROJECT_SOURCE_DIR}/../vm/kr216" KRDBG_KR216_SOURCE_ROOT)

    # The committed fixtures are the compiler's output; when the in-tree compiler
    # is present the rows rebuild them and compare byte for byte.
    if(TARGET krc AND TARGET krld)
        add_test(NAME krdbg_kr232_fixtures_match_source
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCES=${KRDBG_KRC_SOURCE_ROOT}
                    -DKR232=${KRDBG_KR232_SOURCE_ROOT}
                    -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232
                    -DWORK=${CMAKE_BINARY_DIR}/fixture-drift
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/CheckFixtureDrift.cmake)
        add_test(NAME krdbg_kr216_fixtures_match_source
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCES=${KRDBG_KRC_SOURCE_ROOT}
                    -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216
                    -DWORK=${CMAKE_BINARY_DIR}/kr216-fixture-drift
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216/CheckFixtureDrift.cmake)
    endif()
    add_test(NAME krdbg_version COMMAND krdbg_demo --version)
    set_tests_properties(krdbg_version PROPERTIES
        PASS_REGULAR_EXPRESSION "krdbg ${PROJECT_VERSION}")
    add_test(NAME krdbg_settings_persist
        COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krdbg_demo>
            -DWORK=${CMAKE_BINARY_DIR}/settings-persist
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/settings_persist.cmake)
endif()

# The boundary check runs on every build and as its own CTest entry, so G0.8 can
# cite a real result.
add_custom_target(krdbg_platform_boundary ALL
    COMMAND ${CMAKE_COMMAND}
        -DROOT=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check-platform-boundary.cmake
    COMMENT "Checking the platform boundary")
add_dependencies(krdbg_ui krdbg_platform_boundary)
add_test(NAME platform_boundary
    COMMAND ${CMAKE_COMMAND}
        -DROOT=${CMAKE_CURRENT_SOURCE_DIR}
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/check-platform-boundary.cmake)
