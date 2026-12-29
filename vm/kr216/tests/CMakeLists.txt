# kr216's suite: the machine's unit tests, the surface-2 application rows and the
# guest-program rows built by the tree's krc/krld.

add_executable(kr216_length_map_test length_map_test.cpp)
target_link_libraries(kr216_length_map_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_length_map COMMAND kr216_length_map_test)

add_executable(kr216_vector_test vector_test.cpp)
target_link_libraries(kr216_vector_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_vectors COMMAND kr216_vector_test)

# Address-aware disassembly: resolved branch targets and the structured operands the
# debugger's label resolver consumes.
add_executable(kr216_disasm_test disasm_test.cpp)
target_link_libraries(kr216_disasm_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_disasm COMMAND kr216_disasm_test)

add_executable(kr216_machine_test machine_test.cpp)
target_link_libraries(kr216_machine_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_machine COMMAND kr216_machine_test)

add_executable(kr216_display_test display_test.cpp)
target_link_libraries(kr216_display_test PRIVATE kr216_core kr216_warnings)
# The cross-VM display parity matrix header (display_parity_matrix.h) lives with the shared
# host library's tests; every VM suite compiles the one copy.
target_include_directories(kr216_display_test PRIVATE
    "${PROJECT_SOURCE_DIR}/../../krcm/tests/unit")
add_test(NAME kr216_display COMMAND kr216_display_test)

add_executable(kr216_image_test image_test.cpp)
target_link_libraries(kr216_image_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_image COMMAND kr216_image_test)

add_executable(kr216_canonical_test canonical_test.cpp)
target_link_libraries(kr216_canonical_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_canonical COMMAND kr216_canonical_test)

add_executable(kr216_fuzz_test fuzz_test.cpp)
target_link_libraries(kr216_fuzz_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_fuzz COMMAND kr216_fuzz_test)

add_executable(kr216_modes_test modes_test.cpp)
target_link_libraries(kr216_modes_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_modes COMMAND kr216_modes_test)

add_executable(kr216_fp_test fp_test.cpp)
target_link_libraries(kr216_fp_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_fp COMMAND kr216_fp_test)

add_executable(kr216_frames_test frames_test.cpp)
target_link_libraries(kr216_frames_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_frames COMMAND kr216_frames_test)

add_executable(kr216_traps_test traps_test.cpp)
target_link_libraries(kr216_traps_test PRIVATE kr216_core kr216_warnings)
add_test(NAME kr216_traps COMMAND kr216_traps_test)

# The application conformance rows: configure coverage (every declared option
# consumed) plus a run row per command, in process.
add_executable(kr216_app_test app_test.cpp)
target_link_libraries(kr216_app_test PRIVATE kr216_app kr216_warnings)
target_compile_definitions(kr216_app_test PRIVATE "KR216_ISA_PATH=\"${PROJECT_SOURCE_DIR}/kr216-isa.md\"")

# gaps.md G-003/G-004/G-021: the trace and stats formats are asserted directly, and
# the host filesystem's sandbox semantics are exercised through the SYS numbers.
add_executable(kr216_host_fs_test host_fs_test.cpp)
target_link_libraries(kr216_host_fs_test PRIVATE kr216_app kr216_warnings)
target_include_directories(kr216_host_fs_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
foreach(fs_row IN ITEMS read write quota read_only sandbox_escape)
    # Every run uses capture files in its working directory: serialize the rows
    # so two concurrent runs cannot collide on the same file names.
    add_test(NAME kr216_fs_${fs_row} COMMAND kr216_host_fs_test)
    set_tests_properties(kr216_fs_${fs_row} PROPERTIES RESOURCE_LOCK kr216_host_fs)
endforeach()

add_executable(kr216_trace_test trace_stats_test.cpp)
target_link_libraries(kr216_trace_test PRIVATE kr216_app kr216_warnings)
target_include_directories(kr216_trace_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
add_test(NAME kr216_trace COMMAND kr216_trace_test)
add_test(NAME kr216_stats COMMAND kr216_trace_test)
set_tests_properties(kr216_trace kr216_stats PROPERTIES RESOURCE_LOCK kr216_trace_test)

if(TARGET kr216_app)
    add_executable(kr216_presenter_test presenter_test.cpp)
    target_link_libraries(kr216_presenter_test PRIVATE kr216_app kr216_warnings)
    target_include_directories(kr216_presenter_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
    add_test(NAME kr216_presenter COMMAND kr216_presenter_test)
endif()

# The surface-2 process and command rows, from the executable the driver owns.
set(KR216_CHECK_CLI "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr216Cli.cmake")

add_test(NAME kr216_version COMMAND $<TARGET_FILE:kr216> --version)
set_tests_properties(kr216_version PROPERTIES
    PASS_REGULAR_EXPRESSION "krvm surface 2 \\(schema 2\\)")
add_test(NAME kr216_help COMMAND $<TARGET_FILE:kr216> vm --help)
set_tests_properties(kr216_help PROPERTIES PASS_REGULAR_EXPRESSION "krvm surface 2")
add_test(NAME kr216_help_command COMMAND $<TARGET_FILE:kr216> help vm)
set_tests_properties(kr216_help_command PROPERTIES
    PASS_REGULAR_EXPRESSION "run an image")
add_test(NAME kr216_dump_schema COMMAND $<TARGET_FILE:kr216> --dump-schema)
set_tests_properties(kr216_dump_schema PROPERTIES
    PASS_REGULAR_EXPRESSION "schema_version.: 2")

add_test(NAME kr216_unknown_option
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr216>
            "-DARGS=vm|image.kr216|--bogus"
            -DEXPECT_EXIT=125
            "-DSTDERR_CONTAINS=kr216: unknown option '--bogus'"
            -P ${KR216_CHECK_CLI})
add_test(NAME kr216_na_option
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr216>
            "-DARGS=vm|image.kr216|--base|0x0100"
            -DEXPECT_EXIT=125
            "-DSTDERR_CONTAINS=kr216: '--base' is not applicable; kr216 images are self-addressed"
            -P ${KR216_CHECK_CLI})
add_test(NAME kr216_missing_image
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr216>
            "-DARGS=vm"
            -DEXPECT_EXIT=125
            "-DSTDERR_CONTAINS=kr216: 'vm' needs an image"
            -P ${KR216_CHECK_CLI})

if(KR216_BUILD_GUEST_TESTS)
    # R2: <limits.h> follows the KR216 profile (16-bit int, 32-bit long,
    # 64-bit long long); wrong values fail the fixture's preprocessor checks.
    if(KRG_KRC)
        add_test(NAME kr216_limits_header
            COMMAND ${KRG_KRC} --target=kr216 -fsyntax-only
                    --sysroot "${PROJECT_SOURCE_DIR}/../../krc/sysroot"
                    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/limits-kr216.c")
    endif()

    # One compiler-generated guest program: build it, run it headless and bounded,
    # then check the exit status, the screen text and (optionally) the trap report.
    function(add_guest_program_test name source expect_exit expect_display)
        set(extra_args)
        if(ARGC GREATER 4)
            list(APPEND extra_args ${ARGN})
        endif()
        add_test(NAME ${name}
            COMMAND ${CMAKE_COMMAND}
                    "-DKRC=${KRG_KRC}"
                    "-DKRLD=${KRG_KRLD}"
                    "-DEMU=$<TARGET_FILE:kr216>"
                    "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                    "-DSOURCE=${source}"
                    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/${name}"
                    "-DEXPECT_EXIT=${expect_exit}"
                    "-DEXPECT_DISPLAY=${expect_display}"
                    ${extra_args}
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    endfunction()

    # The default GC image drops unused runtime code; the explicit opt-out row
    # below keeps it. `malloc` is in the full runtime but unreachable from hello.
    add_guest_program_test(kr216_guest_hello
        "${PROJECT_SOURCE_DIR}/src216/hello.c" 0 "Hello, KR216!"
        "-DREJECT_SYMBOLS=function malloc")
    add_guest_program_test(kr216_guest_gc_opt_out
        "${PROJECT_SOURCE_DIR}/src216/hello.c" 0 "Hello, KR216!"
        "-DGC_SECTIONS=OFF" "-DEXPECT_SYMBOLS=function malloc")

    # RT-02: 16-bit size_t container growth must not wrap and hang; the fixed
    # headers abort (134) before an unrepresentable allocation.
    add_guest_program_test(kr216_runtime_string_wrap
        "${PROJECT_SOURCE_DIR}/tests/fixtures/runtime_string_wrap.cpp" 134 ""
        "-DMAX_INSTRUCTIONS=2000000")
    add_guest_program_test(kr216_runtime_vector_wrap
        "${PROJECT_SOURCE_DIR}/tests/fixtures/runtime_vector_wrap.cpp" 134 ""
        "-DMAX_INSTRUCTIONS=2000000")

    # RT-02: the KR216 runtime API that <stdlib.h>/<stdio.h> declared but the
    # library did not define: exit/abort/atexit/quick_exit, getline and the
    # dialog stub.
    add_guest_program_test(kr216_runtime_exit_atexit
        "${PROJECT_SOURCE_DIR}/tests/fixtures/runtime_exit_atexit.c" 7 "")
    add_guest_program_test(kr216_runtime_main_atexit
        "${PROJECT_SOURCE_DIR}/tests/fixtures/runtime_main_atexit.c" 7 "")
    add_guest_program_test(kr216_runtime_quick_exit
        "${PROJECT_SOURCE_DIR}/tests/fixtures/runtime_quick_exit.c" 7 "")
    add_guest_program_test(kr216_runtime_getline
        "${PROJECT_SOURCE_DIR}/tests/fixtures/runtime_getline.c" 0 ""
        "-DDISPLAY_INPUT=hello|" "-DMAX_INSTRUCTIONS=2000000")
    add_guest_program_test(kr216_runtime_dialog_stub
        "${PROJECT_SOURCE_DIR}/tests/fixtures/runtime_dialog_stub.c" 0 "")
    add_guest_program_test(kr216_runtime_sysroot_lows
        "${PROJECT_SOURCE_DIR}/tests/fixtures/runtime_sysroot_lows.c" 0
        "sysroot lows ok" "-DMAX_INSTRUCTIONS=2000000")

    # The hello image is the fixture for the command and display rows, so it runs
    # once and the later rows depend on it.
    set(hello_image "${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_hello/program.kr216")

# dbg hosts the krdbg surface inside the kr216 executable; headless drives it.
add_test(NAME kr216_dbg_headless
    COMMAND $<TARGET_FILE:kr216> dbg ${hello_image} --headless --frames 1)
set_tests_properties(kr216_dbg_headless PROPERTIES
    PASS_REGULAR_EXPRESSION "frame hash")

    add_test(NAME kr216_app COMMAND kr216_app_test "${hello_image}")
    set_tests_properties(kr216_app PROPERTIES DEPENDS kr216_guest_hello)

    add_test(NAME kr216_dis_command
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr216>
                "-DARGS=dis|${hello_image}"
                -DEXPECT_EXIT=0
                # The listing knows the load address, so crt0's `bcs +8` at 0x0208
                # renders its absolute target rather than the displacement.
                "-DSTDOUT_CONTAINS=bcs 0x0212"
                -P ${KR216_CHECK_CLI})
    set_tests_properties(kr216_dis_command PROPERTIES DEPENDS kr216_guest_hello)
    add_test(NAME kr216_size_command
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr216>
                "-DARGS=size|${hello_image}"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=container: entry="
                -P ${KR216_CHECK_CLI})
    set_tests_properties(kr216_size_command PROPERTIES DEPENDS kr216_guest_hello)
    add_test(NAME kr216_vm_transcript
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr216>
                "-DARGS=vm|--max-steps|1000000|--display|null|--dump|display|${hello_image}"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=Hello, KR216!"
                -P ${KR216_CHECK_CLI})
    set_tests_properties(kr216_vm_transcript PROPERTIES DEPENDS kr216_guest_hello)
    add_test(NAME kr216_vm_disassembly
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr216>
                "-DARGS=vm|--max-steps|1000000|--display|null|--dump|disassembly|${hello_image}"
                -DEXPECT_EXIT=0
                "-DSTDOUT_CONTAINS=0200 "
                -P ${KR216_CHECK_CLI})
    set_tests_properties(kr216_vm_disassembly PROPERTIES DEPENDS kr216_guest_hello)
    add_test(NAME kr216_budget_stop
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr216>
                "-DARGS=vm|--max-steps|1|--display|null|${hello_image}"
                -DEXPECT_EXIT=124
                "-DSTDERR_CONTAINS=instruction budget exhausted"
                -P ${KR216_CHECK_CLI})
    set_tests_properties(kr216_budget_stop PROPERTIES DEPENDS kr216_guest_hello)

        add_test(NAME kr216_guest_hello_unlimited
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/hello.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_hello_unlimited"
                "-DEXPECT_EXIT=0"
                "-DEXPECT_DISPLAY=Hello, KR216!"
                "-DMAX_INSTRUCTIONS=0"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
    add_test(NAME kr216_guest_hello_max_steps_alias
        COMMAND $<TARGET_FILE:kr216> vm --display null --dump display --max-steps 0
                "${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_hello_unlimited/program.kr216")
    set_tests_properties(kr216_guest_hello_max_steps_alias PROPERTIES
        DEPENDS kr216_guest_hello_unlimited
        PASS_REGULAR_EXPRESSION "Hello, KR216!")

    # The display rows: --display=null must leave stdout identical to the dump
    # form, the screenshot must match the committed PPM, and the presentation hash
    # is pinned (the image is host-independent: compiled glyphs, integer drawing).
    # The golden and its hash pin the native 8x16 cell, so those two rows name
    # --display-font-scale 100; the shipped presentation default (130%, 10x21
    # cells) and the option's limits have their own rows below.
    set(display_fixture "${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_hello/program.kr216")
    set(display_golden "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/presenter/hello-golden.ppm")
    set(display_hash "10255113219835817495")
    add_test(NAME kr216_display_null_matches_dump
        COMMAND ${CMAKE_COMMAND}
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DIMAGE=${display_fixture}"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_display_null_matches_dump"
                "-DMODE=equal-dump"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckDisplayCli.cmake)
    add_test(NAME kr216_display_screenshot_golden
        COMMAND ${CMAKE_COMMAND}
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DIMAGE=${display_fixture}"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_display_screenshot_golden"
                "-DMODE=screenshot"
                "-DFONT_SCALE=100"
                "-DEXPECT_GOLDEN=${display_golden}"
                "-DEXPECT_HASH=${display_hash}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckDisplayCli.cmake)
    add_test(NAME kr216_display_presentation_hash
        COMMAND ${CMAKE_COMMAND}
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DIMAGE=${display_fixture}"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_display_presentation_hash"
                "-DMODE=hash"
                "-DFONT_SCALE=100"
                "-DEXPECT_HASH=${display_hash}"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckDisplayCli.cmake)
    set_tests_properties(kr216_display_null_matches_dump kr216_display_screenshot_golden
                         kr216_display_presentation_hash PROPERTIES DEPENDS kr216_guest_hello)

    # The presentation font scale (--display-font-scale): the shipped default is
    # the debugger's DISPLAY default (130%), 100 is the committed native cell and
    # out-of-range values are a named usage error instead of a silent clamp.
    add_test(NAME kr216_display_font_scale_default
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr216>
                "-DARGS=vm|--display|null|--max-steps|1000000|${display_fixture}"
                -DEXPECT_EXIT=0
                "-DSTDERR_CONTAINS=null backend 800x630"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr216Cli.cmake)
    set_tests_properties(kr216_display_font_scale_default PROPERTIES
        DEPENDS kr216_guest_hello)
    add_test(NAME kr216_display_font_scale_native
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr216>
                "-DARGS=vm|--display|null|--display-font-scale|100|--max-steps|1000000|${display_fixture}"
                -DEXPECT_EXIT=0
                "-DSTDERR_CONTAINS=null backend 640x480"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr216Cli.cmake)
    set_tests_properties(kr216_display_font_scale_native PROPERTIES
        DEPENDS kr216_guest_hello)
    add_test(NAME kr216_display_font_scale_out_of_range
        COMMAND ${CMAKE_COMMAND}
                -DVM=$<TARGET_FILE:kr216>
                "-DARGS=vm|--display|null|--display-font-scale|10|${display_fixture}"
                -DEXPECT_EXIT=125
                "-DSTDERR_CONTAINS=kr216: invalid value for '--display-font-scale': '10' (out of range: 50..200)"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr216Cli.cmake)
    set_tests_properties(kr216_display_font_scale_out_of_range PROPERTIES
        DEPENDS kr216_guest_hello)

    # The trap report: the failing access, the labelled PC, the FP chain and the
    # scan above SP. EXPECT_TRAP entries are substrings of stderr; the exit status
    # under the one policy is 126.
        add_test(NAME kr216_guest_trap_report
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/trap_null.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_trap_report"
                "-DEXPECT_EXIT=126"
                "-DEXPECT_DISPLAY=before"
                "-DEXPECT_TRAP=trap 4 (address error) at 0x0000 while reading 2 bytes"
                "-DEXPECT_TRAP=boom+0x"
                "-DEXPECT_TRAP=main+0x"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
        add_test(NAME kr216_guest_trap_frameless
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/trap_frameless.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_trap_frameless"
                "-DEXPECT_EXIT=126"
                "-DEXPECT_DISPLAY=before"
                "-DEXTRA_SOURCE=${PROJECT_SOURCE_DIR}/src216/trap_frameless.s"
                "-DEXPECT_TRAP=trap 4 (address error) at 0x0000 while reading 2 bytes"
                "-DEXPECT_TRAP=scan from sp=0x"
                "-DEXPECT_TRAP=main+0x"
                "-DEXPECT_TRAP=(candidate)"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)

    add_guest_program_test(kr216_guest_abi
        "${PROJECT_SOURCE_DIR}/src216/abi.c" 42 "abi ok")
    add_guest_program_test(kr216_guest_long_literal
        "${PROJECT_SOURCE_DIR}/src216/long_literal.c" 42 "long ok")
    add_guest_program_test(kr216_guest_runtime
        "${PROJECT_SOURCE_DIR}/src216/runtime.c" 42 "aa")

    # SYS 6, the family memory hypercall (krcm/docs/memory-abi.md): the runtime's
    # memcpy/memmove/memset over small, large, zero-length and overlapping ranges, plus
    # the raw trampoline's malformed-request statuses and no-partial-write rule.
    add_guest_program_test(kr216_guest_memory
        "${PROJECT_SOURCE_DIR}/src216/memory.c" 42 "memory ok")
    add_guest_program_test(kr216_guest_printf
        "${PROJECT_SOURCE_DIR}/src216/printf.c" 42 "42 ok A ff")
    add_guest_program_test(kr216_guest_long_args
        "${PROJECT_SOURCE_DIR}/src216/long_args.c" 42 "")
    add_guest_program_test(kr216_guest_aggregate_param
        "${PROJECT_SOURCE_DIR}/src216/aggregate_param.c" 42 "")
    add_guest_program_test(kr216_guest_shift32
        "${PROJECT_SOURCE_DIR}/src216/shift32.c" 42 "")
    add_guest_program_test(kr216_guest_shift_dynamic
        "${PROJECT_SOURCE_DIR}/src216/shift_dynamic.c" 42 "")
    add_guest_program_test(kr216_guest_mul32
        "${PROJECT_SOURCE_DIR}/src216/mul32.c" 42 "")
    add_guest_program_test(kr216_guest_div32
        "${PROJECT_SOURCE_DIR}/src216/div32.c" 42 "")
    add_guest_program_test(kr216_guest_float_math
        "${PROJECT_SOURCE_DIR}/src216/float_math.c" 42 "")
    add_guest_program_test(kr216_guest_double_math
        "${PROJECT_SOURCE_DIR}/src216/double_math.c" 42 "")
    add_guest_program_test(kr216_guest_float_args
        "${PROJECT_SOURCE_DIR}/src216/float_args.c" 42 "")
    add_guest_program_test(kr216_guest_double_args
        "${PROJECT_SOURCE_DIR}/src216/double_args.c" 42 "")
    add_guest_program_test(kr216_guest_long_long_add
        "${PROJECT_SOURCE_DIR}/src216/long_long_add.c" 42 "")
    add_guest_program_test(kr216_guest_float_compare
        "${PROJECT_SOURCE_DIR}/src216/float_compare.c" 42 "")
    add_guest_program_test(kr216_guest_double_compare
        "${PROJECT_SOURCE_DIR}/src216/double_compare.c" 42 "")
    add_guest_program_test(kr216_guest_float_convert
        "${PROJECT_SOURCE_DIR}/src216/float_convert.c" 42 "")
    add_guest_program_test(kr216_guest_signed_mul
        "${PROJECT_SOURCE_DIR}/src216/signed_mul.c" 42 "")
    add_guest_program_test(kr216_guest_long_long_compare
        "${PROJECT_SOURCE_DIR}/src216/long_long_compare.c" 42 "")
    add_guest_program_test(kr216_guest_long_long_shift
        "${PROJECT_SOURCE_DIR}/src216/long_long_shift.c" 42 "")
    add_guest_program_test(kr216_guest_long_long_shift_dynamic
        "${PROJECT_SOURCE_DIR}/src216/long_long_shift_dynamic.c" 42 "")
    add_guest_program_test(kr216_guest_long_long_mul
        "${PROJECT_SOURCE_DIR}/src216/long_long_mul.c" 42 "")
    add_guest_program_test(kr216_guest_long_long_div
        "${PROJECT_SOURCE_DIR}/src216/long_long_div.c" 42 "")
    add_guest_program_test(kr216_guest_long_long_args
        "${PROJECT_SOURCE_DIR}/src216/long_long_args.c" 42 "")
    add_guest_program_test(kr216_guest_float_literal
        "${PROJECT_SOURCE_DIR}/src216/float_literal.c" 42 "")
    add_guest_program_test(kr216_guest_float_convert_wide
        "${PROJECT_SOURCE_DIR}/src216/float_convert_wide.c" 42 "")
    add_guest_program_test(kr216_guest_printf_long
        "${PROJECT_SOURCE_DIR}/src216/printf_long.c" 42 "")
    add_guest_program_test(kr216_guest_float_third_arg
        "${PROJECT_SOURCE_DIR}/src216/float_third_arg.c" 42 "")
    add_guest_program_test(kr216_guest_text_sections
        "${PROJECT_SOURCE_DIR}/src216/text_sections.s" 42 "")
    add_guest_program_test(kr216_guest_sub_immediate
        "${PROJECT_SOURCE_DIR}/src216/sub_immediate.s" 42 "")
    add_guest_program_test(kr216_guest_cpp_m4
        "${PROJECT_SOURCE_DIR}/src216/cpp_m4.cpp" 42 "")
    add_guest_program_test(kr216_guest_cpp_rtti
        "${PROJECT_SOURCE_DIR}/src216/cpp_rtti.cpp" 42 "")
    add_guest_program_test(kr216_guest_cpp_containers
        "${PROJECT_SOURCE_DIR}/src216/cpp_containers.cpp" 42 "")
    add_guest_program_test(kr216_guest_cpp_string_ops
        "${PROJECT_SOURCE_DIR}/src216/cpp_string_ops.cpp" 42 "")
    add_guest_program_test(kr216_guest_cpp_vector_objects
        "${PROJECT_SOURCE_DIR}/src216/cpp_vector_objects.cpp" 42 "")
    add_guest_program_test(kr216_guest_cpp_exceptions
        "${PROJECT_SOURCE_DIR}/src216/cpp_exceptions.cpp" 42 "")
    add_guest_program_test(kr216_guest_cpp_exceptions_frames
        "${PROJECT_SOURCE_DIR}/src216/cpp_exceptions_frames.cpp" 42 "")
    add_guest_program_test(kr216_guest_cpp_exception_object
        "${PROJECT_SOURCE_DIR}/src216/cpp_exception_object.cpp" 42 "")
    add_guest_program_test(kr216_guest_signed_div
        "${PROJECT_SOURCE_DIR}/src216/signed_div.c" 42 "")
    add_guest_program_test(kr216_guest_display
        "${PROJECT_SOURCE_DIR}/src216/display.c" 42 "display ok")

    # gaps.md G-021: the guest C file API. The fixture includes <unistd.h> and calls the
    # runtime's open/close/read/write/seek wrappers, so it cannot link without them; the
    # row runs it under a temporary --fs-root and checks the host file it wrote as well.
    # The FILE streams are heap allocated, so even the GC image must retain malloc.
    add_test(NAME kr216_guest_file_io
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/guest_file_io.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_file_io"
                "-DEXPECT_EXIT=42"
                "-DEXPECT_DISPLAY=file ok"
                "-DEXPECT_SYMBOLS=function malloc"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/RunGuestFileIo.cmake)
        add_test(NAME kr216_guest_file_io_nogc
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/guest_file_io.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_file_io_nogc"
                "-DEXPECT_EXIT=42"
                "-DEXPECT_DISPLAY=file ok"
                "-DGC_SECTIONS=OFF"
                "-DEXPECT_SYMBOLS=function malloc"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/RunGuestFileIo.cmake)

        add_test(NAME kr216_guest_stdio
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/stdio.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_stdio"
                "-DEXPECT_EXIT=42"
                "-DEXPECT_DISPLAY=name? ada;hello ada;rand 16838;second? b;got b (1);extra z;tail: eof;bye;putchar ok"
                "-DDISPLAY_INPUT=ada|b|z|"
                "-DEXPECT_OUTPUT=debug serial ok"
                "-DEXPECT_CONSOLE_ABSENT=hello"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
        add_test(NAME kr216_guest_tictactoe
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/../../krc/examples/tictactoe.cpp"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_tictactoe"
                "-DEXPECT_EXIT=0"
                "-DEXPECT_DISPLAY=The computer wins.;Input ended.;Thanks for playing."
                "-DDISPLAY_INPUT=1|9|7|2|"
                "-DMAX_INSTRUCTIONS=5000000"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
        add_test(NAME kr216_guest_init_array
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/init_array.s"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_init_array"
                "-DEXPECT_EXIT=42"
                "-DEXPECT_DISPLAY="
                "-DEXTRA_SOURCE=${PROJECT_SOURCE_DIR}/src216/init_main.c"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
        add_test(NAME kr216_guest_kdbg
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/hello.c"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_kdbg"
                "-DEXPECT_EXIT=0"
                "-DEXPECT_DISPLAY=Hello, KR216!"
                "-DCHECK_SYMBOLS=ON"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
        add_test(NAME kr216_guest_abi_callee_saved
        COMMAND ${CMAKE_COMMAND}
                "-DKRC=${KRG_KRC}"
                "-DKRLD=${KRG_KRLD}"
                "-DEMU=$<TARGET_FILE:kr216>"
                "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}"
                "-DSOURCE=${PROJECT_SOURCE_DIR}/src216/abi_callee.s"
                "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/kr216_guest_abi_callee_saved"
                "-DEXPECT_EXIT=42"
                "-DEXPECT_DISPLAY="
                "-DEXTRA_SOURCE=${PROJECT_SOURCE_DIR}/src216/abi_target.c"
                "-DNO_CRT0=ON"
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildGuestProgram.cmake)
else()
    message(STATUS "guest program tests are off: pass -DKR216_BUILD_GUEST_TESTS=ON to run them")
endif()

# Rows measured at >=60 s on the ARM64 sanitizer host (bitwhiz) at 0545a83,
# minus representative rows kept in the routine smoke run. The shared list is
# read here so the kr216 guest rows get the same ARM64-only routine label as
# the krc fixture rows; full/nightly gates include every row.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    set(KR_ARM64_EXTENDED_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../../../scripts/arm64-extended-tests.txt")
    if(EXISTS "${KR_ARM64_EXTENDED_FILE}")
        file(STRINGS "${KR_ARM64_EXTENDED_FILE}" KR_ARM64_EXTENDED_TESTS)
        foreach(_kr_arm64_extended_test IN LISTS KR_ARM64_EXTENDED_TESTS)
            if(_kr_arm64_extended_test MATCHES "^kr216_")
                if(TEST ${_kr_arm64_extended_test})
                    set_property(TEST ${_kr_arm64_extended_test} APPEND PROPERTY LABELS "arm64-extended")
                else()
                    message(WARNING "arm64-extended list names unknown kr216 test '${_kr_arm64_extended_test}'")
                endif()
            endif()
        endforeach()
    endif()
endif()
