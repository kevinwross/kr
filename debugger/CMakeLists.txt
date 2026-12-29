cmake_minimum_required(VERSION 3.28)
project(krdbg VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KRDBG_BUILD_TESTS "Build the unit tests" ON)

# The debugger surface (core, host, ui, window layer) is a component of its own,
# configured before the VMs so a VM executable can link it. A standalone debugger
# configure adds it here; the merged root has already added it.
if(NOT TARGET krdbg_core)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/surface")
endif()

# The project model (docs/project-manager-plan.md Phase 1A) belongs to the neutral
# core: it reads/writes `project.krproj`, validates paths and resolves artifacts
# without naming a VM, the host build chain or the UI. Registered here rather than
# in surface/CMakeLists.txt so the merged root's existing krdbg_core picks it up
# too.
target_sources(krdbg_core PRIVATE src/core/project.cpp)
# The target option catalog and the read-only linker-map parser (project workflow
# redesign). Both are neutral core data used by the host and the surface.
target_sources(krdbg_core PRIVATE src/core/target_catalog.cpp src/core/image_map.cpp
    src/core/instruction_help.cpp)
# The host-side project actions (Phase 2A): the user-settings-backed recent-root
# history, OPEN PROJECT's discovery action and the New Project folder validation.
# Registered here for the same reason as the model above.
target_sources(krdbg_core PRIVATE src/core/project_host.cpp)

# The project build engine (Phase 1B) is host code: it resolves one enabled
# target's sources/runtime and runs the installed krc/krld for the whole project.
# Registered here for the same reason as the model above, so the merged root's
# existing krdbg_host target picks it up.
target_sources(krdbg_host PRIVATE src/host/project_builder.cpp)

# The DAP front end (PLAN.md M6.6.1, docs/working-debugger-plan.md P3.1 and
# §6.6): Content-Length framing, the request/response mapping and the DebugSession
# translation. It lives in krdbg_host because that is the one library every
# embedded entry that compiles apps/demo/main.cpp links (the VM components add
# their own `krN_embed` from the same file and link krdbg_ui + krdbg_host only),
# so a single registration here keeps the `--dap` entry point working in the
# demo, the standalone debugger and every `<vm> dbg` host without a per-VM link
# list. The protocol code itself only includes krdbg headers.
target_sources(krdbg_host PRIVATE src/dap/dap_json.cpp src/dap/dap_server.cpp)

# Loopback HTTP front end (krdbg/http.h). Registered beside DAP for the same
# reason: every embedded entry that compiles apps/demo/main.cpp links
# krdbg_host. The transport uses plain sockets; Windows needs ws2_32.
target_sources(krdbg_host PRIVATE src/http/http_api.cpp src/http/http_server.cpp)
if(WIN32)
    target_link_libraries(krdbg_host PRIVATE ws2_32)
endif()

# Each adapter is built by its VM component (vm/krN/src/adapter) and links the VM
# core; the debugger component only consumes the libraries that exist, so a
# debugger-only configure still builds the demo and tests without adapters.
if(TARGET krdbg_kr32)
    set(KRDBG_KR32_ADAPTER ON)
endif()
if(TARGET krdbg_kr216)
    set(KRDBG_KR216_ADAPTER ON)
endif()
if(TARGET krdbg_kr232)
    set(KRDBG_KR232_ADAPTER ON)
endif()

# The embedded debugger entry (krdbg/include/krdbg/embed.h). The demo binary and a
# VM's `dbg` command both go through it; a VM-specific build compiles the same source
# with only its own adapter enabled.
add_library(krdbg_embed STATIC apps/demo/main.cpp)
target_include_directories(krdbg_embed PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_link_libraries(krdbg_embed PRIVATE krc::toolchain)
target_link_libraries(krdbg_embed PRIVATE
    krdbg_ui krdbg_host ${KRDBG_PLATFORM_TARGET} krdbg_warnings)
if(KRDBG_KR32_ADAPTER)
    target_link_libraries(krdbg_embed PRIVATE krdbg_kr32)
    target_compile_definitions(krdbg_embed PRIVATE KRDBG_HAVE_KR32=1)
endif()
if(KRDBG_KR216_ADAPTER)
    target_link_libraries(krdbg_embed PRIVATE krdbg_kr216)
    target_compile_definitions(krdbg_embed PRIVATE KRDBG_HAVE_KR216=1)
endif()
if(KRDBG_KR232_ADAPTER)
    target_link_libraries(krdbg_embed PRIVATE krdbg_kr232)
    target_compile_definitions(krdbg_embed PRIVATE KRDBG_HAVE_KR232=1)
endif()

# The demo binary is the thin wrapper; its synthetic states, screenshots and
# --headless paths remain the debugger's test harness.
add_executable(krdbg_demo apps/demo/entry.cpp)
target_link_libraries(krdbg_demo PRIVATE krdbg_embed krdbg_warnings)

# External tool contract: schema and values as JSON without the UI.
add_executable(krdbg_settings apps/settings_cli/main.cpp)
target_link_libraries(krdbg_settings PRIVATE krdbg_core krdbg_warnings)

# Tiny helper the host-process tests spawn: it echoes argv, holds an inherited
# pipe open from a grandchild, sleeps, and reports a POSIX signal disposition.
add_executable(krdbg_process_helper tests/process_helper.cpp)
target_link_libraries(krdbg_process_helper PRIVATE krdbg_warnings)

enable_testing()

if(KRDBG_BUILD_TESTS)
    add_executable(krdbg_tests
        tests/test_main.cpp
        tests/test_canvas.cpp
        tests/test_fake_target.cpp
        tests/test_debug_info.cpp
        tests/test_disassembly.cpp
        tests/test_lookup.cpp
        tests/test_merge.cpp
        tests/test_variables.cpp
        tests/test_kdbg.cpp
        tests/test_session.cpp
        tests/test_settings_json.cpp
        tests/test_settings_host.cpp
        tests/test_project.cpp
        tests/test_project_builder.cpp
        tests/test_project_host.cpp
        tests/test_target_catalog.cpp
tests/test_image_map.cpp
tests/test_platform_picker.cpp
tests/test_instruction_help.cpp
        tests/test_dap.cpp
        tests/test_io_log.cpp
        tests/test_http_api.cpp
        tests/test_picker.cpp
        tests/test_scroll.cpp
        tests/test_surface.cpp
        tests/test_display_dirty.cpp
        tests/test_video_fit.cpp
        tests/test_golden.cpp
        tests/test_version.cpp
        tests/test_sleep_gate.cpp
        tests/test_process.cpp
    )
    target_link_libraries(krdbg_tests PRIVATE
        krdbg_ui krdbg_kdbg krdbg_host krdbg_platform_null krdbg_warnings)
    target_include_directories(krdbg_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ui")
    # The DAP wire JSON is a private implementation header (the server owns the
    # format); the protocol unit test reads it directly to cover parsing and
    # serialization.
    target_include_directories(krdbg_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/dap")
    # test_kdbg builds KdbgImage payloads to cover records no compiler path emits
    # yet (Track B Location records, the F display-name/symbol pair). The
    # decoder's headers stay out of the product targets: krdbg_kdbg is the only
    # library that carries a KdbgImage.
    target_link_libraries(krdbg_tests PRIVATE krc::debug)
    target_compile_definitions(krdbg_tests PRIVATE
        KRDBG_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/goldens"
        KRDBG_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kdbg"
        KRDBG_PROJECT_VERSION="${PROJECT_VERSION}"
        KRDBG_TEST_TEMP_DIR="${CMAKE_CURRENT_BINARY_DIR}/project-test-tmp"
        KRDBG_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
    add_dependencies(krdbg_tests krdbg_process_helper)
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

    # SDL2 ownership is exercised against the real platform library under the
    # dummy video driver. This path is Unix-only (KRDBG_PLATFORM=sdl2), so the
    # row exists only on the hosts that compile that backend.
    if(TARGET krdbg_platform_sdl2)
        add_executable(krdbg_sdl2_tests
            tests/test_main.cpp
            tests/test_sdl2_window.cpp
        )
        target_link_libraries(krdbg_sdl2_tests PRIVATE
            krdbg_platform_sdl2 krdbg_warnings)
        add_test(NAME krdbg_sdl2_ownership COMMAND krdbg_sdl2_tests)
        set_tests_properties(krdbg_sdl2_ownership PROPERTIES
            ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    endif()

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
        # render source text read at run time, so each platform keeps its own
        # file for path/rasterisation differences. The renderer folds CR to LF
        # (source_text.h), so both files hold the LF-state hash on an LF checkout
        # and on a legacily checked-out CRLF tree alike; the Linux breakpoint
        # value was derived from the Windows refresh and is confirmed by the
        # next Linux gate. The settings state has no path-bearing text and stays
        # cross-platform.
        #
        # The expected hash is read by `check_frame_hash.cmake` at test time, not
        # with `file(READ)` here: a configure-time read meant an edited `.hash`
        # kept comparing against the old number until the next configure.
        if(WIN32)
            set(_kr232_breakpoint_golden
                "${CMAKE_CURRENT_SOURCE_DIR}/goldens/kr232-breakpoint.hash")
            set(_kr232_variables_golden
                "${CMAKE_CURRENT_SOURCE_DIR}/goldens/kr232-variables.hash")
        else()
            set(_kr232_breakpoint_golden
                "${CMAKE_CURRENT_SOURCE_DIR}/goldens/kr232-breakpoint-linux.hash")
            set(_kr232_variables_golden
                "${CMAKE_CURRENT_SOURCE_DIR}/goldens/kr232-variables-linux.hash")
        endif()
        # The breakpoint and variables frames render resolved source paths and
        # font rasterisation differently on ARM64; they are x64-only visual
        # checks. ARM64 still runs them functionally through krdbg_unit.
        if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
            add_test(NAME krdbg_kr232_breakpoint_golden
                COMMAND ${CMAKE_COMMAND}
                    -DDEMO=$<TARGET_FILE:krdbg_demo>
                    -DHASH_FILE=${_kr232_breakpoint_golden}
                    "-DARGUMENTS=--headless|--kr232|${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/session.kr232|--break-line|5|--no-stop-at-main"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_frame_hash.cmake")
            set_tests_properties(krdbg_kr232_breakpoint_golden PROPERTIES
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
            # The same golden must hold from an LF and a CRLF checkout: the
            # source renderer folds the line ending, so the frame does not
            # depend on how the sources were checked out.
            add_test(NAME krdbg_kr232_source_eol
                COMMAND ${CMAKE_COMMAND}
                    -DDEMO=$<TARGET_FILE:krdbg_demo>
                    -DIMAGE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/session.kr232
                    -DHASH_FILE=${_kr232_breakpoint_golden}
                    -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
                    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/source-eol
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_source_eol.cmake)
            set_tests_properties(krdbg_kr232_source_eol PROPERTIES
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
        # This state renders the settings dialog, whose row pitch follows
        # ui.font_scale. Pass a nonexistent clean user document so the frame is
        # hermetic and cannot pick up the developer's %APPDATA%/krdbg settings
        # (for example a 120% font scale). The demo does not create the file.
        set(KRDBG_KR232_SETTINGS_GOLDEN_PROFILE
            "${CMAKE_CURRENT_BINARY_DIR}/kr232-settings-golden-profile.json")
        file(REMOVE "${KRDBG_KR232_SETTINGS_GOLDEN_PROFILE}")
        add_test(NAME krdbg_kr232_settings_golden
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:krdbg_demo>
                -DHASH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/goldens/kr232-settings.hash
                "-DARGUMENTS=--headless|--kr232|${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/loaded.kr232|--state|settings|--settings|${KRDBG_KR232_SETTINGS_GOLDEN_PROFILE}|--no-stop-at-main"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_frame_hash.cmake")
        set_tests_properties(krdbg_kr232_settings_golden PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
            add_test(NAME krdbg_kr232_variables_golden
                COMMAND ${CMAKE_COMMAND}
                    -DDEMO=$<TARGET_FILE:krdbg_demo>
                    -DHASH_FILE=${_kr232_variables_golden}
                    "-DARGUMENTS=--headless|--kr232|${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/aggregate.kr232|--no-stop-at-main|--click|8,753|--click|8,769"
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_frame_hash.cmake")
            set_tests_properties(krdbg_kr232_variables_golden PROPERTIES
                WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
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
    # DAP end-to-end rows (PLAN.md M6.6.1, docs/dap.md): the real krdbg_demo
    # binary speaks the protocol on its stdin/stdout, and a CMake script writes
    # one Content-Length framed transcript, runs the binary with it and asserts
    # the responses and events. The breakpoint line is found from a token in the
    # fixture source at test time, so a fixture regeneration that shifts lines
    # does not silently weaken the row.
    #
    # The two rows cover the two ways a session starts: kr232 is launched from
    # the DAP `launch` request (no image on the command line, so the load goes
    # through the demo's single load path) and runs to a clean halt after the
    # breakpoint; kr32 is attached to an image the command line loaded.
    if(KRDBG_KR232_ADAPTER)
        add_test(NAME krdbg_dap_kr232
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:krdbg_demo>
                -DMODE=launch
                -DIMAGE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/symbols_cpp.kr232
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/src/symbols_cpp.cpp
                -DSOURCE_PATH=debugger/tests/fixtures/kr232/src/symbols_cpp.cpp
                -DSOURCE_TAIL=debugger/tests/fixtures/kr232/src/symbols_cpp.cpp
                -DBREAK_TOKEN=counter.stored
                -DFUNCTION=main
                -DVARIABLE=counter
                -DEVAL_LITERAL=42
                -DSOURCE_TOKEN=Single-file C++ symbol fixture
                -DRUN_TO_EXIT=ON
                -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/dap-kr232
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_dap.cmake)
        set_tests_properties(krdbg_dap_kr232 PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
            PASS_REGULAR_EXPRESSION "dap: .* checks passed")
    endif()
    if(KRDBG_KR32_ADAPTER)
        add_test(NAME krdbg_dap_kr32
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:krdbg_demo>
                -DMODE=attach
                -DIMAGE_FLAG=--kr32
                -DIMAGE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/m3.kr32
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/m3.c
                -DSOURCE_PATH=debugger/tests/fixtures/kr32/m3.c
                -DSOURCE_TAIL=debugger/tests/fixtures/kr32/m3.c
                "-DBREAK_TOKEN=putchar('K')"
                -DFUNCTION=main
                -DVARIABLE=total
                -DEVAL_LITERAL=42
                -DSOURCE_TOKEN=KR32 integration fixture
                -DRUN_TO_EXIT=OFF
                -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/dap-kr32
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_dap.cmake)
        set_tests_properties(krdbg_dap_kr32 PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
            PASS_REGULAR_EXPRESSION "dap: .* checks passed")
    endif()
    # The shipped spelling: `<vm> dbg --dap` through the VM's own surface parser
    # and embedded debugger. One row per VM, matching the two krdbg_demo rows'
    # start modes: kr232 launches from the request, kr32 and kr216 attach to the
    # image on the command line.
    if(KRDBG_KR232_ADAPTER AND TARGET kr232)
        add_test(NAME krdbg_dap_kr232_vm
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:kr232>
                -DFRONTEND=kr232
                -DMODE=launch
                -DIMAGE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/symbols_cpp.kr232
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/src/symbols_cpp.cpp
                -DSOURCE_PATH=debugger/tests/fixtures/kr232/src/symbols_cpp.cpp
                -DSOURCE_TAIL=debugger/tests/fixtures/kr232/src/symbols_cpp.cpp
                -DBREAK_TOKEN=counter.stored
                -DFUNCTION=main
                -DVARIABLE=counter
                -DEVAL_LITERAL=42
                -DSOURCE_TOKEN=Single-file C++ symbol fixture
                -DRUN_TO_EXIT=ON
                -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/dap-kr232-vm
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_dap.cmake)
        set_tests_properties(krdbg_dap_kr232_vm PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
            PASS_REGULAR_EXPRESSION "dap: .* checks passed")
    endif()
    if(KRDBG_KR32_ADAPTER AND TARGET kr32)
        add_test(NAME krdbg_dap_kr32_vm
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:kr32>
                -DFRONTEND=kr32
                -DMODE=attach
                -DIMAGE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/m3.kr32
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/m3.c
                -DSOURCE_PATH=debugger/tests/fixtures/kr32/m3.c
                -DSOURCE_TAIL=debugger/tests/fixtures/kr32/m3.c
                "-DBREAK_TOKEN=putchar('K')"
                -DFUNCTION=main
                -DVARIABLE=total
                -DEVAL_LITERAL=42
                -DSOURCE_TOKEN=KR32 integration fixture
                -DRUN_TO_EXIT=OFF
                -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/dap-kr32-vm
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_dap.cmake)
        set_tests_properties(krdbg_dap_kr32_vm PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
            PASS_REGULAR_EXPRESSION "dap: .* checks passed")
    endif()
    if(KRDBG_KR216_ADAPTER AND TARGET kr216)
        add_test(NAME krdbg_dap_kr216_vm
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:kr216>
                -DFRONTEND=kr216
                -DMODE=attach
                -DIMAGE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216/symbols_cpp.kr216
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216/src/symbols_cpp.cpp
                -DSOURCE_PATH=debugger/tests/fixtures/kr216/src/symbols_cpp.cpp
                -DSOURCE_TAIL=debugger/tests/fixtures/kr216/src/symbols_cpp.cpp
                "-DBREAK_TOKEN=int next = current + amount;"
                -DFUNCTION=Counter::bump
                -DVARIABLE=amount
                -DEVAL_LITERAL=3
                "-DSOURCE_TOKEN=kr216 C++ fixture"
                -DRUN_TO_EXIT=ON
                -DREPO_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/..
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/dap-kr216-vm
                -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_dap.cmake)
        set_tests_properties(krdbg_dap_kr216_vm PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/.."
            PASS_REGULAR_EXPRESSION "dap: .* checks passed")
    endif()
    # Memory-usage phase 3: the real adapters' spans reach the State summary.
    # `--dump memory` prints the summary's exact text, and each golden records
    # the fixture's own section, stack-window and device values. The
    # zero-initialized storage differs by machine: the kr32 backend places
    # zero-initialized globals in `.data`, the kr232 assembler has no `.bss`
    # directive, and the current kr216 fixture's zero-initialized storage is part
    # of its data span. The fixtures report their data span rather than inventing
    # an empty section.
    if(KRDBG_KR32_ADAPTER AND KRDBG_KR216_ADAPTER AND KRDBG_KR232_ADAPTER)
        add_test(NAME krdbg_kr32_memory_dump
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:krdbg_demo>
                -DEXPECTED=${CMAKE_CURRENT_SOURCE_DIR}/goldens/memory-kr32.txt
                "-DARGUMENTS=--headless|--kr32|${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/m3.kr32|--dump|memory|--no-stop-at-main"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_memory_dump.cmake")
        add_test(NAME krdbg_kr216_memory_dump
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:krdbg_demo>
                -DEXPECTED=${CMAKE_CURRENT_SOURCE_DIR}/goldens/memory-kr216.txt
                "-DARGUMENTS=--headless|--kr216|${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr216/session.kr216|--dump|memory|--no-stop-at-main"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_memory_dump.cmake")
        add_test(NAME krdbg_kr232_memory_dump
            COMMAND ${CMAKE_COMMAND}
                -DDEMO=$<TARGET_FILE:krdbg_demo>
                -DEXPECTED=${CMAKE_CURRENT_SOURCE_DIR}/goldens/memory-kr232.txt
                "-DARGUMENTS=--headless|--kr232|${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr232/session.kr232|--dump|memory|--no-stop-at-main"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_memory_dump.cmake")
        set_tests_properties(
            krdbg_kr32_memory_dump krdbg_kr216_memory_dump
            krdbg_kr232_memory_dump PROPERTIES
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
    endif()
    # Project CLI rows (Phase 1B): `--project <folder>` , `--project <file>` and
    # working-directory auto-discovery load a project's selected target image
    # through the same adapter path as `--load`. The generated project root holds
    # a checked-in kr32 image, so these rows need no toolchain; the unit tests
    # cover the native multi-unit build when one is installed.
    if(KRDBG_KR32_ADAPTER)
        set(KRDBG_PROJECT_CLI_DIR "${CMAKE_CURRENT_BINARY_DIR}/project-cli")
        file(MAKE_DIRECTORY "${KRDBG_PROJECT_CLI_DIR}")
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/m3.kr32"
            "${KRDBG_PROJECT_CLI_DIR}/app.kr32" COPYONLY)
        file(WRITE "${KRDBG_PROJECT_CLI_DIR}/project.kr32proj"
"{
  \"format\": \"krproj\",
  \"version\": 2,
  \"target\": \"kr32\",
  \"name\": \"cli-project\",
  \"sources\": [\"main.c\"],
  \"optimization\": \"-O2\",
  \"listings\": false,
  \"selections\": {\"runtime\": \"standard\"},
  \"output\": \"app.kr32\"
}
")
        add_test(NAME krdbg_project_cli_folder
            COMMAND krdbg_demo --headless --no-stop-at-main
                --project "${KRDBG_PROJECT_CLI_DIR}")
        add_test(NAME krdbg_project_cli_file
            COMMAND krdbg_demo --headless --no-stop-at-main
                --project "${KRDBG_PROJECT_CLI_DIR}/project.kr32proj")
        add_test(NAME krdbg_project_cli_discovery
            COMMAND krdbg_demo --headless --no-stop-at-main)
        set_tests_properties(
            krdbg_project_cli_folder krdbg_project_cli_file
            krdbg_project_cli_discovery PROPERTIES
            WORKING_DIRECTORY "${KRDBG_PROJECT_CLI_DIR}"
            PASS_REGULAR_EXPRESSION "frame hash")
        # A --target that conflicts with the single-target project is a usage
        # error naming both targets, not a silent build for another machine.
        add_test(NAME krdbg_project_cli_target_not_enabled
            COMMAND krdbg_demo --headless --no-stop-at-main
                --project "${KRDBG_PROJECT_CLI_DIR}" --target kr232)
        set_tests_properties(krdbg_project_cli_target_not_enabled PROPERTIES
            WORKING_DIRECTORY "${KRDBG_PROJECT_CLI_DIR}"
            PASS_REGULAR_EXPRESSION "conflicts with the project's target")
        # A project with no built image says so and points at --build instead of
        # opening the demo's synthetic target.
        set(KRDBG_PROJECT_CLI_EMPTY_DIR
            "${CMAKE_CURRENT_BINARY_DIR}/project-cli-empty")
        file(MAKE_DIRECTORY "${KRDBG_PROJECT_CLI_EMPTY_DIR}")
        file(WRITE "${KRDBG_PROJECT_CLI_EMPTY_DIR}/project.kr32proj"
"{
  \"format\": \"krproj\",
  \"version\": 2,
  \"target\": \"kr32\",
  \"name\": \"empty-project\",
  \"sources\": [],
  \"optimization\": \"-O2\",
  \"listings\": false,
  \"selections\": {\"runtime\": \"standard\"}
}
")
        add_test(NAME krdbg_project_cli_no_image
            COMMAND krdbg_demo --headless --no-stop-at-main
                --project "${KRDBG_PROJECT_CLI_EMPTY_DIR}")
        set_tests_properties(krdbg_project_cli_no_image PROPERTIES
            WORKING_DIRECTORY "${KRDBG_PROJECT_CLI_EMPTY_DIR}"
            PASS_REGULAR_EXPRESSION "no image at .* pass --build")
        # LOAD (not --project) of a .krproj that declares an external build:
        # the command is a checked-in image copy, so the row needs no compiler.
        # A fake installed prefix satisfies the load path's toolchain discovery;
        # the external command never invokes it.
        set(KRDBG_PROJECT_LOAD_CLI_DIR
            "${CMAKE_CURRENT_BINARY_DIR}/project-load-cli")
        file(MAKE_DIRECTORY "${KRDBG_PROJECT_LOAD_CLI_DIR}")
        configure_file(
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/m3.kr32"
            "${KRDBG_PROJECT_LOAD_CLI_DIR}/app.kr32" COPYONLY)
        set(KRDBG_PROJECT_LOAD_FAKE_PREFIX
            "${KRDBG_PROJECT_LOAD_CLI_DIR}/toolchain")
        file(MAKE_DIRECTORY
            "${KRDBG_PROJECT_LOAD_FAKE_PREFIX}/bin"
            "${KRDBG_PROJECT_LOAD_FAKE_PREFIX}/share/krc/sysroot")
        file(COPY "${CMAKE_CURRENT_SOURCE_DIR}/../krc/targets"
            DESTINATION "${KRDBG_PROJECT_LOAD_FAKE_PREFIX}/share/krc")
        if(WIN32)
            set(KRDBG_EXE_SUFFIX ".exe")
        else()
            set(KRDBG_EXE_SUFFIX "")
        endif()
        configure_file("${CMAKE_COMMAND}"
            "${KRDBG_PROJECT_LOAD_FAKE_PREFIX}/bin/krc${KRDBG_EXE_SUFFIX}"
            COPYONLY)
        configure_file("${CMAKE_COMMAND}"
            "${KRDBG_PROJECT_LOAD_FAKE_PREFIX}/bin/krld${KRDBG_EXE_SUFFIX}"
            COPYONLY)
        file(TO_CMAKE_PATH "${CMAKE_COMMAND}" KRDBG_PROJECT_LOAD_CMAKE)
        file(WRITE "${KRDBG_PROJECT_LOAD_CLI_DIR}/project.kr32proj"
"{
  \"format\": \"krproj\",
  \"version\": 2,
  \"target\": \"kr32\",
  \"name\": \"load-external-project\",
  \"sources\": [],
  \"optimization\": \"-O2\",
  \"listings\": false,
  \"selections\": {\"runtime\": \"standard\"},
  \"build\": {
    \"kind\": \"external\",
    \"command\": [\"${KRDBG_PROJECT_LOAD_CMAKE}\", \"-E\", \"copy\", \"app.kr32\", \"built.kr32\"],
    \"image\": \"built.kr32\"
  }
}
")
        add_test(NAME krdbg_project_cli_load_project
            COMMAND krdbg_demo --headless --no-stop-at-main
                --load "${KRDBG_PROJECT_LOAD_CLI_DIR}/project.kr32proj"
                --toolchain "${KRDBG_PROJECT_LOAD_FAKE_PREFIX}"
                --trust-external-build)
        set_tests_properties(krdbg_project_cli_load_project PROPERTIES
            WORKING_DIRECTORY "${KRDBG_PROJECT_LOAD_CLI_DIR}"
            PASS_REGULAR_EXPRESSION "frame hash")
    endif()
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
        # ARM64 runs the functional checks and records its own hash separately
        # (PLAN.md M0.7.4); the x64 golden comparison stays an x64 check.
        add_test(NAME krdbg_unit COMMAND krdbg_tests --exclude golden)
    else()
        add_test(NAME krdbg_unit COMMAND krdbg_tests)
    endif()
    set_tests_properties(krdbg_unit PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        LABELS "extended")

# Canonical roots for the fixture-drift rows: a process working directory
# must not contain `..` segments.
file(REAL_PATH "${PROJECT_SOURCE_DIR}/../krc" KRDBG_KRC_SOURCE_ROOT)
# The drift checkers compile with the build's staged sysroot when the root
# configure exports it; a standalone debugger configure falls back to the
# in-tree target headers.
if(DEFINED KRC_SYSROOT)
    set(KRDBG_FIXTURE_SYSROOT "${KRC_SYSROOT}")
else()
    file(REAL_PATH "${PROJECT_SOURCE_DIR}/../krc/sysroot" KRDBG_FIXTURE_SYSROOT)
endif()

    # The committed fixtures are the compiler's output; when the in-tree compiler
    # is present the rows rebuild them and compare byte for byte.
    if(TARGET krc AND TARGET krld)
        add_test(NAME krdbg_kr32_fixtures_match_source
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSYSROOT=${KRDBG_FIXTURE_SYSROOT}
                    -DFIXTURE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32
                    -DWORK=${CMAKE_BINARY_DIR}/kr32-fixture-drift
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/kr32/CheckFixtureDrift.cmake)
        add_test(NAME krdbg_kr232_fixtures_match_source
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSYSROOT=${KRDBG_FIXTURE_SYSROOT}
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
    # Memory-usage phase 1: the State panel's MEMORY rows are readable without a
    # screenshot through the headless dump. The fallback classifies the fake
    # layout from SP, so the stack's used count is known while its peak is not.
    add_test(NAME krdbg_memory_dump
        COMMAND krdbg_demo --headless --state loaded --dump memory)
    set_tests_properties(krdbg_memory_dump PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        PASS_REGULAR_EXPRESSION "data  F00/1000 peak \\?")
    add_test(NAME krdbg_settings_persist
        COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krdbg_demo>
            -DWORK=${CMAKE_BINARY_DIR}/settings-persist
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/settings_persist.cmake)
    # G-226: the external stng build.cmake recipe and the native project builder
    # must both produce a loadable image. The native full-runtime fallback links
    # the far-call package copies in debug-runtime/far; the test row itself also
    # asserts that link command. A throwaway prefix is assembled from this
    # build's tools and staged sysroot so the rows run in a plain build tree.
    set(KRDBG_KR232_CONTRACT_SCRIPT
        "${PROJECT_SOURCE_DIR}/../krc/tests/CheckKr232StngPaths.cmake")
    if(TARGET krdbg_kr232_tests AND TARGET krc AND TARGET krld AND TARGET kr232
       AND EXISTS "${KRDBG_KR232_CONTRACT_SCRIPT}")
        foreach(_stng_mode IN ITEMS external native)
            if(_stng_mode STREQUAL "external")
                set(_stng_filter kr232_scenario_stng_project)
            else()
                set(_stng_filter kr232_scenario_stng_native_project)
            endif()
            add_test(NAME krdbg_kr232_stng_${_stng_mode}
                COMMAND ${CMAKE_COMMAND}
                        -DKRC=$<TARGET_FILE:krc>
                        -DKRLD=$<TARGET_FILE:krld>
                        -DSYSROOT=${KRDBG_FIXTURE_SYSROOT}
                        -DTEST_EXE=$<TARGET_FILE:krdbg_kr232_tests>
                        -DFILTER=${_stng_filter}
                        -DDEBUGGER_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                        -DWORK=${CMAKE_BINARY_DIR}/kr232-stng-${_stng_mode}
                        -P "${KRDBG_KR232_CONTRACT_SCRIPT}")
            # CheckKr232StngPaths.cmake rejects a nonzero child status and
            # checks for the PASS line itself. A PASS_REGULAR_EXPRESSION here
            # would let a partial PASS match override that failing exit code.
            set_tests_properties(krdbg_kr232_stng_${_stng_mode} PROPERTIES
                TIMEOUT 600)
        endforeach()
        # The opt-out and far-required contract rows run through the normal
        # debugger binaries with the same throwaway prefix. Without this row the
        # executed host-build tests would skip in a gate that sets no
        # KRDBG_KRC_PREFIX, leaving only the plan-level assertions.
        add_test(NAME krdbg_kr232_build_chain_gc
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSYSROOT=${KRDBG_FIXTURE_SYSROOT}
                    -DTEST_EXE=$<TARGET_FILE:krdbg_kr232_tests>
                    -DFILTER=host_build_chain_
                    -DDEBUGGER_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                    -DWORK=${CMAKE_BINARY_DIR}/kr232-build-chain-gc
                    -P "${KRDBG_KR232_CONTRACT_SCRIPT}")
        set_tests_properties(krdbg_kr232_build_chain_gc PROPERTIES
            TIMEOUT 3600 LABELS "extended")
        if(TARGET krdbg_tests)
            add_test(NAME krdbg_kr232_project_gc
                COMMAND ${CMAKE_COMMAND}
                        -DKRC=$<TARGET_FILE:krc>
                        -DKRLD=$<TARGET_FILE:krld>
                        -DSYSROOT=${KRDBG_FIXTURE_SYSROOT}
                        -DTEST_EXE=$<TARGET_FILE:krdbg_tests>
                        -DFILTER=project_builder_kr2
                        -DDEBUGGER_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                        -DWORK=${CMAKE_BINARY_DIR}/kr232-project-gc
                        -P "${KRDBG_KR232_CONTRACT_SCRIPT}")
            set_tests_properties(krdbg_kr232_project_gc PROPERTIES
                TIMEOUT 1800 LABELS "extended")
        endif()
    endif()
endif()

# Members.cpp review #1: the real members.cpp build carries frame variables and
# struct types under the runtime's overlapping weak/strong function ranges; run
# the KR32 adapter row with a throwaway prefix so it does not skip in a plain
# build tree.
if(TARGET krdbg_tests AND TARGET krc AND TARGET krld AND TARGET kr32)
    set(_kr32_members_contract
        "${PROJECT_SOURCE_DIR}/../krc/tests/CheckKr232StngPaths.cmake")
    if(EXISTS "${_kr32_members_contract}")
        add_test(NAME krdbg_kr32_members
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSYSROOT=${KRDBG_FIXTURE_SYSROOT}
                    -DTEST_EXE=$<TARGET_FILE:krdbg_tests>
                    -DFILTER=kr32_adapter_decorates_members_source_when_toolchain_is_configured
                    -DDEBUGGER_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                    -DWORK=${CMAKE_BINARY_DIR}/kr32-members
                    -P "${_kr32_members_contract}")
        set_tests_properties(krdbg_kr32_members PROPERTIES
            TIMEOUT 600 LABELS "extended")
    endif()
endif()

# KR232 sleep/display interaction: a real printf+sleep program must yield to the
# debugger at each sleep so the line printed before it is visible. The row builds
# a throwaway prefix and runs the host-build test on the actual sleep-print sample.
if(TARGET krdbg_kr232_tests AND TARGET krc AND TARGET krld AND TARGET kr232)
    set(_kr232_sleep_contract
        "${PROJECT_SOURCE_DIR}/../krc/tests/CheckKr232StngPaths.cmake")
    if(EXISTS "${_kr232_sleep_contract}")
        add_test(NAME krdbg_kr232_sleep
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSYSROOT=${KRDBG_FIXTURE_SYSROOT}
                    -DTEST_EXE=$<TARGET_FILE:krdbg_kr232_tests>
                    -DFILTER=kr232_adapter_sleep_yields_to_the_debugger
                    -DDEBUGGER_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                    -DWORK=${CMAKE_BINARY_DIR}/kr232-sleep
                    -P "${_kr232_sleep_contract}")
        set_tests_properties(krdbg_kr232_sleep PROPERTIES
            TIMEOUT 600 LABELS "extended")
    endif()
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
