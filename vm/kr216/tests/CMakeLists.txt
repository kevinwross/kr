add_executable(length_map_test length_map_test.cpp)
target_link_libraries(length_map_test PRIVATE kr216_core kr216_warnings)
add_test(NAME length_map COMMAND length_map_test)

add_executable(vector_test vector_test.cpp)
target_link_libraries(vector_test PRIVATE kr216_core kr216_warnings)
add_test(NAME vectors COMMAND vector_test)

add_executable(machine_test machine_test.cpp)
target_link_libraries(machine_test PRIVATE kr216_core kr216_warnings)
add_test(NAME machine COMMAND machine_test)

add_executable(display_test display_test.cpp)
target_link_libraries(display_test PRIVATE kr216_core kr216_warnings)
add_test(NAME display COMMAND display_test)

add_executable(image_test image_test.cpp)
target_link_libraries(image_test PRIVATE kr216_core kr216_warnings)
add_test(NAME image COMMAND image_test)

add_executable(canonical_test canonical_test.cpp)
target_link_libraries(canonical_test PRIVATE kr216_core kr216_warnings)
add_test(NAME canonical COMMAND canonical_test)

add_executable(fuzz_test fuzz_test.cpp)
target_link_libraries(fuzz_test PRIVATE kr216_core kr216_warnings)
add_test(NAME fuzz COMMAND fuzz_test)
add_executable(modes_test modes_test.cpp)
target_link_libraries(modes_test PRIVATE kr216_core kr216_warnings)
add_test(NAME modes COMMAND modes_test)

add_executable(fp_test fp_test.cpp)
target_link_libraries(fp_test PRIVATE kr216_core kr216_warnings)
add_test(NAME fp COMMAND fp_test)
add_executable(frames_test frames_test.cpp)
target_link_libraries(frames_test PRIVATE kr216_core kr216_warnings)
add_test(NAME frames COMMAND frames_test)
add_executable(traps_test traps_test.cpp)
target_link_libraries(traps_test PRIVATE kr216_core kr216_warnings)
add_test(NAME traps COMMAND traps_test)

# kr216's row of the `krvm surface 1` CLI (ADR 0074): the VmSpec the executable
# parses against, every kr216 spelling, the strict-value rules and the
# diagnostics. The unit case reads tools/kr216-emu/cli.h, the same registration
# main.cpp uses.
add_executable(vmcli_test vmcli_test.cpp)
target_link_libraries(vmcli_test PRIVATE kr216_cli kr216_warnings)
add_test(NAME vmcli COMMAND vmcli_test)

# The executable-level CLI rows that need no guest image: the generated help and
# version tuple, the family schema document, the diagnostics, the strict-integer
# table and the exit policy's host stops. They run in a host-only configure too,
# so the context is checked on a tree without krc.
set(KR216_CHECK_VMCLI "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckVmcliCli.cmake")
set(KR216_CHECK_VMCLI_ALIAS "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckVmcliAlias.cmake")
set(KR216_CHECK_VMCLI_DIAGNOSTICS
    "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckVmcliDiagnostics.cmake")
set(KR216_CHECK_VMCLI_INTEGERS
    "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckVmcliIntegers.cmake")
set(KR216_CHECK_VMCLI_EXIT_POLICY
    "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckVmcliExitPolicy.cmake")
set(KR216_CHECK_VMCLI_EXIT_CODES
    "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckVmcliExitCodes.cmake")
set(KR216_CHECK_VMCLI_SCHEMA "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckVmcliSchema.cmake")
set(KR216_VMCLI_SCHEMA_WORK "${CMAKE_CURRENT_BINARY_DIR}/vmcli-schema")

add_test(NAME vmcli_help
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            "-DARGS=vm|--help"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=usage: kr216 vm <image>|--kr216.display-dump|--screenshot|--quiet|--max-instructions|Aliases|surface: krvm surface 1|unit: instructions; default: 0|(default: window)"
            -DSTDERR_EMPTY=1
            -P "${KR216_CHECK_VMCLI}")
add_test(NAME vmcli_help_short
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            "-DARGS=vm|-h"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=usage: kr216 vm <image>"
            -DSTDERR_EMPTY=1
            -P "${KR216_CHECK_VMCLI}")

# The version tuple begins with the surface token; the executable-level spelling
# predates the `vm` word this VM gains and prints the same tuple.
add_test(NAME vmcli_version
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            "-DARGS=vm|--version"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=krvm surface 1 (schema 1)"
            -DSTDERR_EMPTY=1
            -P "${KR216_CHECK_VMCLI}")
add_test(NAME vmcli_version_bare
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            "-DARGS=--version"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=krvm surface 1 (schema 1)"
            -DSTDERR_EMPTY=1
            -P "${KR216_CHECK_VMCLI}")

# The compatibility spelling this VM has always documented: the bare `--display`
# selects the auto mode. This row needs the presenter: with display support off the
# emulator rejects any display request before it opens the image, so the row is
# registered beside the other display rows and proved there.
# Options may precede the image: the image is the only positional argument, not
# the first one.
add_test(NAME vmcli_image_after_options
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            "-DARGS=vm|--max-steps|10|--kr216.display-dump|missing.kr216"
            -DEXPECT_EXIT=2
            "-DSTDERR_EXACT=kr216: cannot open missing.kr216"
            -DSTDOUT_EMPTY=1
            -P "${KR216_CHECK_VMCLI}")

# `--` ends the options: a word that looks like one after it is the guest's, so
# `--help` there must not print the help and exit 0.
add_test(NAME vmcli_end_of_options
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            "-DARGS=vm|missing.kr216|--|--help|--bogus"
            -DEXPECT_EXIT=2
            "-DSTDERR_EXACT=kr216: cannot open missing.kr216"
            -DSTDOUT_EMPTY=1
            -P "${KR216_CHECK_VMCLI}")

# --dump-schema is the family document, byte-identical on every VM: compare it
# with the checked-in golden in the compiler checkout, twice.
add_test(NAME vmcli_dump_schema
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            "-DWORK=${KR216_VMCLI_SCHEMA_WORK}/golden"
            -DMODE=golden
            "-DGOLDEN=${KR216_VMCLI_GOLDEN}"
            -P "${KR216_CHECK_VMCLI_SCHEMA}")

# The same document, parsed and checked against docs/vm-cli.schema.json. Node is
# the family's script runtime (the ISA lint uses it too); the row exists only
# where a validator can run, so a host without Node shows the skip in its row
# count instead of passing silently.
if(KR216_NODE_EXECUTABLE)
    add_test(NAME vmcli_schema_valid
        COMMAND ${CMAKE_COMMAND}
                "-DVM=$<TARGET_FILE:kr216_emu>"
                "-DWORK=${KR216_VMCLI_SCHEMA_WORK}/validate"
                -DMODE=validate
                "-DNODE=${KR216_NODE_EXECUTABLE}"
                "-DSCHEMA=${KR216_VMCLI_SCHEMA}"
                "-DVALIDATOR=${CMAKE_CURRENT_SOURCE_DIR}/../tools/check-vmcli-schema.mjs"
                -P "${KR216_CHECK_VMCLI_SCHEMA}")
else()
    message(STATUS
        "kr216: node not found; the --dump-schema schema-validation row is not registered")
endif()

add_test(NAME vmcli_diagnostics
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            -P "${KR216_CHECK_VMCLI_DIAGNOSTICS}")
add_test(NAME vmcli_strict_integer
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            -P "${KR216_CHECK_VMCLI_INTEGERS}")
add_test(NAME vmcli_exit_policy_host
    COMMAND ${CMAKE_COMMAND}
            "-DVM=$<TARGET_FILE:kr216_emu>"
            -P "${KR216_CHECK_VMCLI_EXIT_POLICY}")

# The emulator's presenter-backed display over krcm::presenter's null backend: no OS window opens,
# so these rows run on every host. The unit case drives the session directly (rendering,
# determinism and input forwarding); the invalid-value case is the CLI's loud failure.
if(TARGET kr216_present)
    add_executable(presenter_test presenter_test.cpp)
    target_link_libraries(presenter_test PRIVATE kr216_present kr216_core kr216_warnings)
    add_test(NAME display_presenter COMMAND presenter_test)

    # The bare `--display` compatibility spelling: the run stops at the unreadable
    # image, which proves the expansion handed the parser a valid mode instead of
    # consuming the image path as the option's value. A build with display support
    # off rejects the option before the image is opened, so the row lives here.
    add_test(NAME vmcli_bare_display
        COMMAND ${CMAKE_COMMAND}
                "-DVM=$<TARGET_FILE:kr216_emu>"
                "-DARGS=vm|--display|missing.kr216"
                -DEXPECT_EXIT=2
                "-DSTDERR_EXACT=kr216: cannot open missing.kr216"
                -DSTDOUT_EMPTY=1
                -P "${KR216_CHECK_VMCLI}")

    add_test(NAME display_invalid_mode
        COMMAND ${CMAKE_COMMAND}
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/display_invalid_mode"
                "-DMODE=invalid"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckDisplayCli.cmake)
endif()


if(KR216_BUILD_GUEST_TESTS)
    function(add_guest_program_test name source expect_exit expect_display)
        add_test(NAME ${name}
            COMMAND ${CMAKE_COMMAND}
                    "-DKRC=${KRG_KRC}"
                    "-DKRLD=${KRG_KRLD}"
                    "-DEMU=$<TARGET_FILE:kr216_emu>"
                    "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                    "-DSOURCE=${source}"
                    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/${name}"
                    "-DEXPECT_EXIT=${expect_exit}"
                    "-DEXPECT_DISPLAY=${expect_display}"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    endfunction()

    add_guest_program_test(guest_hello
        "${PROJECT_SOURCE_DIR}/src216/hello.c" 0 "Hello, KR216!")
    add_test(NAME guest_hello_unlimited
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/hello.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_hello_unlimited"
                "-DEXPECT_EXIT=0"
                "-DEXPECT_DISPLAY=Hello, KR216!"
                "-DMAX_INSTRUCTIONS=0"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    # The display is on and the budget unlimited by default, so this row opts out of the
    # window explicitly; it keeps --max-steps 0 because it is the end-to-end row for the
    # no-limit spelling the alias maps to.
    add_test(NAME guest_hello_max_steps_alias
        COMMAND $<TARGET_FILE:kr216_emu> --display=null --display-dump --max-steps 0
                "${CMAKE_CURRENT_BINARY_DIR}/guest_hello_unlimited/program.kr216")
    set_tests_properties(guest_hello_max_steps_alias PROPERTIES
        DEPENDS guest_hello_unlimited
        PASS_REGULAR_EXPRESSION "Hello, KR216!")

    # The display CLI over the same guest image. --display=null is the headless backend, so it
    # must leave the run's stdout exactly as --display-dump produced it. The screenshot and the
    # presentation hash are pinned to a committed golden: the image is host-independent (compiled
    # glyph data, integer drawing), so a mismatch is a real renderer or fixture change.
    if(TARGET kr216_present)
        set(display_fixture "${CMAKE_CURRENT_BINARY_DIR}/guest_hello/program.kr216")
        set(display_golden "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/presenter/hello-golden.ppm")
        # The presentation hash of the final 640x480 screen (FNV-1a in krcm::presenter::FrameView).
        set(display_hash "10255113219835817495")

        add_test(NAME display_null_matches_dump
            COMMAND ${CMAKE_COMMAND}
                    "-DEMU=$<TARGET_FILE:kr216_emu>"
                    "-DIMAGE=${display_fixture}"
                    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/display_null_matches_dump"
                    "-DMODE=equal-dump"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckDisplayCli.cmake)
        add_test(NAME display_screenshot_golden
            COMMAND ${CMAKE_COMMAND}
                    "-DEMU=$<TARGET_FILE:kr216_emu>"
                    "-DIMAGE=${display_fixture}"
                    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/display_screenshot_golden"
                    "-DMODE=screenshot"
                    "-DEXPECT_GOLDEN=${display_golden}"
                    "-DEXPECT_HASH=${display_hash}"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckDisplayCli.cmake)
        add_test(NAME display_presentation_hash
            COMMAND ${CMAKE_COMMAND}
                    "-DEMU=$<TARGET_FILE:kr216_emu>"
                    "-DIMAGE=${display_fixture}"
                    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/display_presentation_hash"
                    "-DMODE=hash"
                    "-DEXPECT_HASH=${display_hash}"
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckDisplayCli.cmake)
        set_tests_properties(display_null_matches_dump display_screenshot_golden
                             display_presentation_hash PROPERTIES DEPENDS guest_hello)
    endif()

    # The trap report: the failing access (address, width, direction), the labelled
    # faulting PC, the FP chain, and — when the chain cannot name the caller — the
    # scan of the words above SP. EXPECT_TRAP entries are substrings of stderr.
    add_test(NAME guest_trap_report
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/trap_null.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_trap_report"
                "-DEXPECT_EXIT=4"
                "-DEXPECT_DISPLAY=before"
                "-DEXPECT_TRAP=trap 4 (address error) at 0x0000 while reading 2 bytes;pc 0x;boom+0x;main+0x"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    add_test(NAME guest_trap_frameless
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/trap_frameless.c"
                "-DEXTRA_SOURCE=${PROJECT_SOURCE_DIR}/src216/trap_frameless.s"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_trap_frameless"
                "-DEXPECT_EXIT=4"
                "-DEXPECT_DISPLAY=before"
                "-DEXPECT_TRAP=trap 4 (address error) at 0x0000 while reading 2 bytes;scan from sp=0x;main+0x;(candidate)"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    add_guest_program_test(guest_abi
        "${PROJECT_SOURCE_DIR}/src216/abi.c" 42 "abi ok")
    add_guest_program_test(guest_long_literal
        "${PROJECT_SOURCE_DIR}/src216/long_literal.c" 42 "long ok")
    add_guest_program_test(guest_runtime
        "${PROJECT_SOURCE_DIR}/src216/runtime.c" 42 "aa")
    add_guest_program_test(guest_printf
        "${PROJECT_SOURCE_DIR}/src216/printf.c" 42 "42 ok A ff")
    add_guest_program_test(guest_long_args
        "${PROJECT_SOURCE_DIR}/src216/long_args.c" 42 "")
    add_guest_program_test(guest_aggregate_param
        "${PROJECT_SOURCE_DIR}/src216/aggregate_param.c" 42 "")
    add_guest_program_test(guest_shift32
        "${PROJECT_SOURCE_DIR}/src216/shift32.c" 42 "")
    add_guest_program_test(guest_shift_dynamic
        "${PROJECT_SOURCE_DIR}/src216/shift_dynamic.c" 42 "")
    add_guest_program_test(guest_mul32
        "${PROJECT_SOURCE_DIR}/src216/mul32.c" 42 "")
    add_guest_program_test(guest_div32
        "${PROJECT_SOURCE_DIR}/src216/div32.c" 42 "")
    add_guest_program_test(guest_float_math
        "${PROJECT_SOURCE_DIR}/src216/float_math.c" 42 "")
    add_guest_program_test(guest_double_math
        "${PROJECT_SOURCE_DIR}/src216/double_math.c" 42 "")
    add_guest_program_test(guest_float_args
        "${PROJECT_SOURCE_DIR}/src216/float_args.c" 42 "")
    add_guest_program_test(guest_double_args
        "${PROJECT_SOURCE_DIR}/src216/double_args.c" 42 "")
    add_guest_program_test(guest_long_long_add
        "${PROJECT_SOURCE_DIR}/src216/long_long_add.c" 42 "")
    add_guest_program_test(guest_float_compare
        "${PROJECT_SOURCE_DIR}/src216/float_compare.c" 42 "")
    add_guest_program_test(guest_double_compare
        "${PROJECT_SOURCE_DIR}/src216/double_compare.c" 42 "")
    add_guest_program_test(guest_float_convert
        "${PROJECT_SOURCE_DIR}/src216/float_convert.c" 42 "")
    add_guest_program_test(guest_signed_mul
        "${PROJECT_SOURCE_DIR}/src216/signed_mul.c" 42 "")
    add_guest_program_test(guest_long_long_compare
        "${PROJECT_SOURCE_DIR}/src216/long_long_compare.c" 42 "")
    add_guest_program_test(guest_long_long_shift
        "${PROJECT_SOURCE_DIR}/src216/long_long_shift.c" 42 "")
    add_guest_program_test(guest_long_long_shift_dynamic
        "${PROJECT_SOURCE_DIR}/src216/long_long_shift_dynamic.c" 42 "")
    add_guest_program_test(guest_long_long_mul
        "${PROJECT_SOURCE_DIR}/src216/long_long_mul.c" 42 "")
    add_guest_program_test(guest_long_long_div
        "${PROJECT_SOURCE_DIR}/src216/long_long_div.c" 42 "")
    add_guest_program_test(guest_long_long_args
        "${PROJECT_SOURCE_DIR}/src216/long_long_args.c" 42 "")
    add_guest_program_test(guest_float_literal
        "${PROJECT_SOURCE_DIR}/src216/float_literal.c" 42 "")
    add_guest_program_test(guest_float_convert_wide
        "${PROJECT_SOURCE_DIR}/src216/float_convert_wide.c" 42 "")
    add_guest_program_test(guest_printf_long
        "${PROJECT_SOURCE_DIR}/src216/printf_long.c" 42 "")
    add_guest_program_test(guest_float_third_arg
        "${PROJECT_SOURCE_DIR}/src216/float_third_arg.c" 42 "")
    add_guest_program_test(guest_text_sections
        "${PROJECT_SOURCE_DIR}/src216/text_sections.s" 42 "")
    add_guest_program_test(guest_sub_immediate
        "${PROJECT_SOURCE_DIR}/src216/sub_immediate.s" 42 "")
    add_guest_program_test(guest_cpp_m4
        "${PROJECT_SOURCE_DIR}/src216/cpp_m4.cpp" 42 "")
    add_guest_program_test(guest_cpp_rtti
        "${PROJECT_SOURCE_DIR}/src216/cpp_rtti.cpp" 42 "")
    add_guest_program_test(guest_cpp_containers
        "${PROJECT_SOURCE_DIR}/src216/cpp_containers.cpp" 42 "")
    add_guest_program_test(guest_cpp_string_ops
        "${PROJECT_SOURCE_DIR}/src216/cpp_string_ops.cpp" 42 "")
    add_guest_program_test(guest_cpp_vector_objects
        "${PROJECT_SOURCE_DIR}/src216/cpp_vector_objects.cpp" 42 "")
    add_guest_program_test(guest_cpp_exceptions
        "${PROJECT_SOURCE_DIR}/src216/cpp_exceptions.cpp" 42 "")
    add_guest_program_test(guest_cpp_exceptions_frames
        "${PROJECT_SOURCE_DIR}/src216/cpp_exceptions_frames.cpp" 42 "")
    add_guest_program_test(guest_cpp_exception_object
        "${PROJECT_SOURCE_DIR}/src216/cpp_exception_object.cpp" 42 "")
    add_guest_program_test(guest_signed_div
        "${PROJECT_SOURCE_DIR}/src216/signed_div.c" 42 "")
    add_test(NAME guest_display
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/display.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_display"
                "-DEXPECT_EXIT=42"
                "-DEXPECT_DISPLAY=display ok"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    # stdio end to end: printf writes the screen, getchar/getc read the display line editor,
    # the guest observes EOF when the host closes the input script, and the console keeps only
    # the explicit debug-serial write.
    add_test(NAME guest_stdio
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/stdio.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_stdio"
                "-DEXPECT_EXIT=42"
                "-DDISPLAY_INPUT=ada|b|z|"
                "-DEXPECT_DISPLAY=name? ada;hello ada;rand 16838;second? b;got b (1);extra z;tail: eof;bye;putchar ok"
                "-DEXPECT_OUTPUT=debug serial ok"
                "-DEXPECT_CONSOLE_ABSENT=hello"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    # The KRCompiler tictactoe example, linked with the kr216 runtime and no getchar/rand shim.
    # Four moves finish the round (the computer wins) and the closing 'Play again?' read gets
    # EOF from the exhausted display input, so the program exits 0.
    add_test(NAME guest_tictactoe
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/../../krc/examples/tictactoe.cpp"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_tictactoe"
                "-DEXPECT_EXIT=0"
                "-DDISPLAY_INPUT=1|9|7|2|"
                "-DEXPECT_DISPLAY=The computer wins.;Input ended.;Thanks for playing."
                "-DMAX_INSTRUCTIONS=5000000"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    add_test(NAME guest_init_array
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/init_array.s"
                "-DEXTRA_SOURCE=${PROJECT_SOURCE_DIR}/src216/init_main.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_init_array"
                "-DEXPECT_EXIT=42"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    add_test(NAME guest_kdbg
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216_emu>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/hello.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_kdbg"
                "-DEXPECT_EXIT=0"
                "-DEXPECT_DISPLAY=Hello, KR216!"
                "-DCHECK_SYMBOLS=ON"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    add_test(NAME guest_abi_callee_saved
        COMMAND ${CMAKE_COMMAND}
                -DKRC=${KRG_KRC}
                -DKRLD=${KRG_KRLD}
                -DEMU=$<TARGET_FILE:kr216_emu>
                -DSOURCE_ROOT=${PROJECT_SOURCE_DIR}
                -DSOURCE=${PROJECT_SOURCE_DIR}/src216/abi_callee.s
                -DEXTRA_SOURCE=${PROJECT_SOURCE_DIR}/src216/abi_target.c
                -DNO_CRT0=ON
                -DWORK=${CMAKE_CURRENT_BINARY_DIR}/guest_abi_callee_saved
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)

    # The deprecated spellings must be pure aliases: the same image, the same
    # stdout, the same exit status as their canonical names, and exactly the one
    # warning the contract fixes on stderr. The images come from the guest rows
    # above, so these rows depend on them.
    set(vmcli_hello "${CMAKE_CURRENT_BINARY_DIR}/guest_hello/program.kr216")

    add_test(NAME vmcli_alias_max_steps
        COMMAND ${CMAKE_COMMAND}
                "-DVM=$<TARGET_FILE:kr216_emu>"
                -DVM_NAME=kr216
                "-DIMAGE=${vmcli_hello}"
                "-DLEGACY=--kr216.display-dump|--display=null|--max-instructions|1000000"
                "-DCANONICAL=--kr216.display-dump|--display=null|--max-steps|1000000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=Hello, KR216!"
                "-DWARNING_FROM=--max-instructions" "-DWARNING_TO=--max-steps"
                -P "${KR216_CHECK_VMCLI_ALIAS}")

    add_test(NAME vmcli_alias_display_dump
        COMMAND ${CMAKE_COMMAND}
                "-DVM=$<TARGET_FILE:kr216_emu>"
                -DVM_NAME=kr216
                "-DIMAGE=${vmcli_hello}"
                "-DLEGACY=--display-dump|--display=null|--max-steps|1000000"
                "-DCANONICAL=--kr216.display-dump|--display=null|--max-steps|1000000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=Hello, KR216!"
                "-DWARNING_FROM=--display-dump" "-DWARNING_TO=--kr216.display-dump"
                -P "${KR216_CHECK_VMCLI_ALIAS}")

    add_test(NAME vmcli_alias_dump_disassembly
        COMMAND ${CMAKE_COMMAND}
                "-DVM=$<TARGET_FILE:kr216_emu>"
                -DVM_NAME=kr216
                "-DIMAGE=${vmcli_hello}"
                "-DLEGACY=--dump-disassembly|--display=null|--max-steps|1000000"
                "-DCANONICAL=--kr216.dump-disassembly|--display=null|--max-steps|1000000"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=0200"
                "-DWARNING_FROM=--dump-disassembly" "-DWARNING_TO=--kr216.dump-disassembly"
                -P "${KR216_CHECK_VMCLI_ALIAS}")
    set_tests_properties(vmcli_alias_max_steps vmcli_alias_display_dump
                         vmcli_alias_dump_disassembly PROPERTIES DEPENDS guest_hello)

    # Budget, trap, guest status and clean halt under both policies. Everything
    # after the first fixture comes from the guest rows, so this row depends on
    # them.
    add_test(NAME vmcli_exit_policy_codes
        COMMAND ${CMAKE_COMMAND}
                "-DVM=$<TARGET_FILE:kr216_emu>"
                "-DHELLO=${vmcli_hello}"
                "-DTRAP=${CMAKE_CURRENT_BINARY_DIR}/guest_trap_report/program.kr216"
                "-DABI=${CMAKE_CURRENT_BINARY_DIR}/guest_abi/program.kr216"
                -P "${KR216_CHECK_VMCLI_EXIT_CODES}")
    set_tests_properties(vmcli_exit_policy_codes PROPERTIES
        DEPENDS "guest_hello;guest_abi;guest_trap_report")
else()
    message(STATUS "guest program tests skipped: KRC_EXECUTABLE/KRLD_EXECUTABLE not found")
endif()
