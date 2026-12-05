include(ProcessorCount)
ProcessorCount(KR32_TEST_JOBS)
if(KR32_TEST_JOBS EQUAL 0)
    set(KR32_TEST_JOBS 8)
endif()

set(KR32_TEST_SOURCES
    unit/test_main.cpp
    unit/test_encoding.cpp
    unit/test_golden_vectors.cpp
    unit/test_version.cpp
    unit/test_machine.cpp
    unit/test_privilege.cpp
    unit/test_fp.cpp
    unit/test_matrix.cpp
    unit/test_container.cpp
    unit/test_terminal.cpp
    unit/test_graphics.cpp
    unit/test_bulk_memory.cpp
    unit/test_guest_headers.cpp
    unit/test_text_display.cpp
    unit/test_adapter_display.cpp
    unit/test_embedded_os.cpp
    unit/test_fault_report.cpp)

add_executable(kr32_tests ${KR32_TEST_SOURCES})

# The keyboard input convention (gaps.md G-020) is a family contract; the row names
# it rather than hiding it inside the one whole-unit row.
add_test(NAME kr32_keyboard_encoding
    COMMAND kr32_tests "-tc=kr32: keyboard*")

# The cross-VM display parity matrix over the kr32 SYS 60 binding: the same case table
# runs on kr216 and kr232 and on krcm's reference service binding (display_parity_matrix.h).
add_test(NAME kr32_display_parity
    COMMAND kr32_tests "-tc=display parity:*")
set_tests_properties(kr32_display_parity PROPERTIES LABELS "unit")

target_link_libraries(kr32_tests PRIVATE
    kr32_core
    kr32_dis
    kr32_container
    kr32_debug
    kr32_vm
    kr32_os_images
    krdbg_kr32
    krc::toolchain
    kr32_warnings)
target_compile_definitions(kr32_tests PRIVATE
    KR32_HAS_EMBEDDED_OS=$<BOOL:${KR32_EMBED_OS}>
    KR32_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    KR32_TEST_IMAGE_DIR="${KR32_TEST_IMAGE_DIR}"
    KR32_TEST_KRC_SYSROOT="${KRC_SYSROOT}"
    KR32_TEST_KRC_RUNTIME_DIR="${KRC_KR32_RUNTIME_DIR}")
target_include_directories(kr32_tests SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party")
target_include_directories(kr32_tests PRIVATE
    "${PROJECT_SOURCE_DIR}/src"
    "${PROJECT_SOURCE_DIR}/src/adapter"
    "${PROJECT_SOURCE_DIR}/../../krcm/tests/unit")
target_compile_features(kr32_tests PRIVATE cxx_std_20)

# doctest 2.4.11 includes <ciso646>, which libstdc++ 15 flags with #warning.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(kr32_tests PRIVATE "-Wno-#warnings")
endif()

# Register each test translation unit separately so `ctest -j` can run the
# independent suites in parallel; doctest's --source-file filter selects them.
foreach(test_source IN LISTS KR32_TEST_SOURCES)
    if(test_source STREQUAL "unit/test_main.cpp")
        continue()
    endif()
    get_filename_component(test_name "${test_source}" NAME_WE)
    add_test(NAME "kr32_unit_${test_name}"
        COMMAND kr32_tests "--source-file=*${test_name}.cpp")
    set_tests_properties("kr32_unit_${test_name}" PROPERTIES
        LABELS "unit"
        TIMEOUT 600)
endforeach()

# krc-built images for the examples. No test invokes `kr32 build`; the image is
# produced once at build time by the in-tree compiler.
kr32_add_test_image(hello_c ${PROJECT_SOURCE_DIR}/examples/hello.c FALSE)
kr32_add_test_image(hello_cxx ${PROJECT_SOURCE_DIR}/examples/hello.cpp TRUE)
kr32_add_test_image(cxx_libc ${PROJECT_SOURCE_DIR}/examples/cxx_libc.cpp TRUE)
kr32_add_test_image(matrix_cxx ${PROJECT_SOURCE_DIR}/examples/matrix.cpp TRUE)
kr32_add_test_image(balanced_tree_cxx ${PROJECT_SOURCE_DIR}/examples/balanced-tree.cpp TRUE)
kr32_add_test_image(cxx_tls ${PROJECT_SOURCE_DIR}/examples/cxx_tls.cpp TRUE)
kr32_add_test_image(types_c ${PROJECT_SOURCE_DIR}/examples/types.c FALSE)
kr32_add_test_image(floats_c ${PROJECT_SOURCE_DIR}/examples/floats.c FALSE)
kr32_add_test_image(varargs_c ${PROJECT_SOURCE_DIR}/examples/varargs.c FALSE)
kr32_add_test_image(libc_c ${PROJECT_SOURCE_DIR}/examples/libc-test.c FALSE)
kr32_add_test_image(strings_c ${PROJECT_SOURCE_DIR}/examples/strings.c FALSE)
kr32_add_test_image(binarytree_c ${PROJECT_SOURCE_DIR}/examples/binarytree.c FALSE)
kr32_add_test_image(fileio_c ${PROJECT_SOURCE_DIR}/examples/fileio.c FALSE)
kr32_add_test_image(bulk_memory_c ${PROJECT_SOURCE_DIR}/tests/fixtures/bulk_memory.c FALSE)
kr32_add_test_image(display_guest ${PROJECT_SOURCE_DIR}/tests/fixtures/display_guest.c FALSE)
kr32_add_test_image(display_input ${PROJECT_SOURCE_DIR}/tests/fixtures/display_input.c FALSE)
kr32_add_test_image(display_keys ${PROJECT_SOURCE_DIR}/tests/fixtures/display_keys.c FALSE)
kr32_add_test_image(display_debug_errors ${PROJECT_SOURCE_DIR}/tests/fixtures/display_debug_errors.c FALSE)
kr32_add_test_image(display_debug_input ${PROJECT_SOURCE_DIR}/tests/fixtures/display_debug_input.c FALSE)
kr32_add_test_image(trap_null ${PROJECT_SOURCE_DIR}/tests/fixtures/trap_null.c FALSE)
kr32_add_mixed_test_image(trap_frameless ${PROJECT_SOURCE_DIR}/tests/fixtures/trap_frameless.c
    ${PROJECT_SOURCE_DIR}/tests/fixtures/trap_frameless.s)

add_test(NAME kr32_version COMMAND $<TARGET_FILE:kr32> --version)
set_tests_properties(kr32_version PROPERTIES
    PASS_REGULAR_EXPRESSION "krvm surface 2 \\(schema 2\\)")
add_test(NAME kr32_help COMMAND $<TARGET_FILE:kr32> --help)
set_tests_properties(kr32_help PROPERTIES PASS_REGULAR_EXPRESSION "krvm surface 2")
add_test(NAME kr32_help_command COMMAND $<TARGET_FILE:kr32> help vm)
set_tests_properties(kr32_help_command PROPERTIES PASS_REGULAR_EXPRESSION "run an image")
add_test(NAME kr32_dump_schema COMMAND $<TARGET_FILE:kr32> --dump-schema)
set_tests_properties(kr32_dump_schema PROPERTIES
    PASS_REGULAR_EXPRESSION "schema_version.: 2")

# The application conformance row: configure coverage plus a run row per command.
add_executable(kr32_app_test app_test.cpp)
target_link_libraries(kr32_app_test PRIVATE kr32_app kr32_warnings)
target_compile_definitions(kr32_app_test PRIVATE
    "KR32_DOC_PATH=\"${PROJECT_SOURCE_DIR}/docs/isa-v1.md\"")

add_test(NAME kr32_run_c_hello
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/hello_c.kr32 --display null)
set_tests_properties(kr32_run_c_hello PROPERTIES
    PASS_REGULAR_EXPRESSION "Hello, KR32!")


# G-002 presentation rows. The embedded KR32OS kernel sets up the device mapping,
# so its committed 800x600 surface is the display the presenter renders; the null
# backend keeps these rows headless and deterministic. The OS is stopped by the
# step budget (124). A screenshot needs a presented frame, so it requests enough
# steps for the first FLIP.
set(KR32_DISPLAY_WORK "${CMAKE_CURRENT_BINARY_DIR}/display")
file(MAKE_DIRECTORY "${KR32_DISPLAY_WORK}")
file(REMOVE "${KR32_DISPLAY_WORK}/frame.ppm")
add_test(NAME kr32_display_screenshot
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=os|--display|null|--max-steps|200000|--screenshot|${KR32_DISPLAY_WORK}/frame.ppm"
        -DEXPECT_EXIT=124
        "-DSTDOUT_CONTAINS=display: framebuffer 800x600"
        "-DSCREENSHOT=${KR32_DISPLAY_WORK}/frame.ppm"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_dump_frame_hash
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=os|--display|null|--max-steps|200000|--dump|frame-hash"
        -DEXPECT_EXIT=124
        "-DSTDOUT_REGEX=frame [0-9a-f]+"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_display_window_smoke
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=os|--display|null|--display-font-scale|200|--max-steps|200000"
        -DEXPECT_EXIT=124
        "-DSTDOUT_CONTAINS=display: framebuffer 800x600 hash "
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)

# The presentation font scale (--display-font-scale): the standalone presenter
# ships the krdbg DISPLAY default (130%); 100 is the native cell, and a frame is
# presented at its own size whatever the scale (the row above pins that).
add_test(NAME kr32_display_font_scale_default
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=vm|${KR32_TEST_IMAGE_DIR}/hello_c.kr32|--display|null"
        -DEXPECT_EXIT=0
        "-DSTDOUT_CONTAINS=display: text 800x630"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_display_font_scale_native
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=vm|${KR32_TEST_IMAGE_DIR}/hello_c.kr32|--display|null|--display-font-scale|100"
        -DEXPECT_EXIT=0
        "-DSTDOUT_CONTAINS=display: text 640x480"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_display_font_scale_out_of_range
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=vm|${KR32_TEST_IMAGE_DIR}/hello_c.kr32|--display|null|--display-font-scale|10"
        -DEXPECT_EXIT=125
        "-DSTDERR_CONTAINS=kr32: invalid value for '--display-font-scale': '10' (out of range: 50..200)"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)

# G-020: the uniform text->event convention is unit-tested in
# unit/test_input_encoding.cpp; these rows prove the two CLI spellings are accepted
# and reach the engine without an error. The guest-level delivery row needs a
# kernel-mode fixture (user-mode MMIO faults by design) and is reported open.
add_test(NAME kr32_keyboard_input
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=os|--display|null|--max-steps|5000|--keyboard-input|A"
        -DEXPECT_EXIT=124
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_keyboard_input_file
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=os|--display|null|--max-steps|5000|--keyboard-inputfile|${CMAKE_CURRENT_SOURCE_DIR}/../docs/isa-v1.md"
        -DEXPECT_EXIT=124
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)

# The common display device (SYS 60, docs/display-abi.md). The guest program
# checks every command's answer and writes a known screen; --dump display reads
# that screen as host state, and the exit status is the guest's failure count.
add_test(NAME kr32_display_device
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=vm|${KR32_TEST_IMAGE_DIR}/display_guest.kr32|--display|null|--max-steps|5000000|--dump|display"
        -DEXPECT_EXIT=0
        "-DSTDOUT_CONTAINS=kr32 display ok"
        "-DSTDOUT_REGEX=colors 00112233 00445566"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_display_line_editor
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=vm|${KR32_TEST_IMAGE_DIR}/display_input.kr32|--display|null|--max-steps|5000000|--display-inputfile|${CMAKE_CURRENT_SOURCE_DIR}/fixtures/display-input.txt|--dump|display"
        -DEXPECT_EXIT=0
        "-DSTDOUT_CONTAINS=line1=abcd"
        "-DSTDOUT_REGEX=line2=hello"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
# The same script through --display-input prints as a series of Enter-completed
# lines on the display: GET_KEY is the raw-key path and must see end of input
# once the script is exhausted, which is what makes the guest decide to stop.
add_test(NAME kr32_display_input_keys
    COMMAND ${CMAKE_COMMAND}
        -DVM=$<TARGET_FILE:kr32>
        "-DARGS=vm|${KR32_TEST_IMAGE_DIR}/display_keys.kr32|--display|null|--max-steps|5000000|--display-input|AB|--dump|display"
        -DEXPECT_EXIT=0
        "-DSTDOUT_CONTAINS=keys ok"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)

set(KR32_CHECK_CLI "${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake")
add_test(NAME kr32_unknown_option
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr32>
            "-DARGS=vm|image.kr32|--bogus"
            -DEXPECT_EXIT=125
            "-DSTDERR_CONTAINS=kr32: unknown option '--bogus'"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
# G-002 landed: --display is implemented, so the old gap row is gone; the
# presentation rows below are its replacement.
add_test(NAME kr32_na_option
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr32>
            "-DARGS=vm|image.kr32|--user|user.kr32"
            -DEXPECT_EXIT=125
            "-DSTDERR_CONTAINS=kr32: '--user' is not applicable; kr32 has no user image"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_missing_image
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr32>
            "-DARGS=vm"
            -DEXPECT_EXIT=125
            "-DSTDERR_CONTAINS=kr32: 'vm' needs an image"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)

set(hello_image "${KR32_TEST_IMAGE_DIR}/hello_c.kr32")
add_test(NAME kr32_app COMMAND kr32_app_test "${hello_image}")
add_test(NAME kr32_dis_command
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr32>
            "-DARGS=dis|${hello_image}"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=0x0001"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_size_command
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr32>
            "-DARGS=size|${hello_image}"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=entry=0x"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)
add_test(NAME kr32_vm_disassembly
    COMMAND ${CMAKE_COMMAND}
            -DVM=$<TARGET_FILE:kr32>
            "-DARGS=vm|--dump|disassembly|--max-steps|10|${hello_image}"
            -DEXPECT_EXIT=0
            "-DSTDOUT_CONTAINS=0x0001"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckKr32Cli.cmake)

add_test(NAME kr32_run_c_hello_zero_budget
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/hello_c.kr32 --max-steps 0 --display null)
set_tests_properties(kr32_run_c_hello_zero_budget PROPERTIES
    PASS_REGULAR_EXPRESSION "HALTED exit=0")

# The fault report: the access shape, the faulting instruction named from the
# container's own debug info, and the caller chain.
add_test(NAME kr32_trap_address
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/trap_null.kr32 --display null)
set_tests_properties(kr32_trap_address PROPERTIES
    PASS_REGULAR_EXPRESSION "FAULT general-protection vector=5 PC=0x[0-9A-F]+ address=0x00000000 code=0x0 \\(reading 4 bytes\\)")

add_test(NAME kr32_trap_label
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/trap_null.kr32 --display null)
set_tests_properties(kr32_trap_label PROPERTIES PASS_REGULAR_EXPRESSION "boom\\+0x")

add_test(NAME kr32_trap_stack
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/trap_null.kr32 --display null)
set_tests_properties(kr32_trap_stack PROPERTIES
    PASS_REGULAR_EXPRESSION "#1 0x[0-9A-F]+  main\\+0x")

add_test(NAME kr32_trap_scan
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/trap_frameless.kr32 --display null)
set_tests_properties(kr32_trap_scan PROPERTIES
    PASS_REGULAR_EXPRESSION "scan from sp=0x[0-9A-F]+")

add_test(NAME kr32_trap_scan_candidate
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/trap_frameless.kr32 --display null)
set_tests_properties(kr32_trap_scan_candidate PROPERTIES
    PASS_REGULAR_EXPRESSION "main\\+0x[0-9A-F]+  \\(candidate\\)")

add_test(NAME kr32_run_cxx_demo
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/hello_cxx.kr32 --display null)

# The in-VM debugger: the VM executable hosts the krdbg surface itself. Headless
# mode drives the same host the window uses, so the row is a real debug session.
add_test(NAME kr32_dbg_headless_image
    COMMAND $<TARGET_FILE:kr32> dbg ${KR32_TEST_IMAGE_DIR}/hello_c.kr32 --headless --frames 1)
set_tests_properties(kr32_dbg_headless_image PROPERTIES
    PASS_REGULAR_EXPRESSION "frame hash")
add_test(NAME kr32_dbg_headless_os
    COMMAND $<TARGET_FILE:kr32> dbg os --headless --frames 1)
set_tests_properties(kr32_dbg_headless_os PROPERTIES
    PASS_REGULAR_EXPRESSION "frame hash")
set_tests_properties(kr32_run_cxx_demo PROPERTIES PASS_REGULAR_EXPRESSION "HALTED exit=42")

add_test(NAME kr32_run_cxx_libc
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/cxx_libc.kr32 --display null)
set_tests_properties(kr32_run_cxx_libc PROPERTIES
    PASS_REGULAR_EXPRESSION "C\\+\\+ via C libc: shared libc")

add_test(NAME kr32_run_cxx_matrix
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/matrix_cxx.kr32 --display null)
set_tests_properties(kr32_run_cxx_matrix PROPERTIES
    PASS_REGULAR_EXPRESSION "HALTED exit=42")

add_test(NAME kr32_run_cxx_balanced_tree
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/balanced_tree_cxx.kr32 --display null)
set_tests_properties(kr32_run_cxx_balanced_tree PROPERTIES
    PASS_REGULAR_EXPRESSION "Engineers in sorted order \\(30\\)")

add_test(NAME kr32_run_cxx_tls
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/cxx_tls.kr32 --display null)
set_tests_properties(kr32_run_cxx_tls PROPERTIES PASS_REGULAR_EXPRESSION "HALTED exit=42")

add_test(NAME kr32_build_c_hello
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/hello_c.kr32 --display null)
set_tests_properties(kr32_build_c_hello PROPERTIES PASS_REGULAR_EXPRESSION "Hello, KR32!")

add_test(NAME kr32_build_c_types
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/types_c.kr32 --display null)
set_tests_properties(kr32_build_c_types PROPERTIES
    PASS_REGULAR_EXPRESSION "unsigned int 10 squared = 100")

add_test(NAME kr32_run_c_floats_variadic
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/floats_c.kr32 --display null)
set_tests_properties(kr32_run_c_floats_variadic PROPERTIES
    PASS_REGULAR_EXPRESSION "fpCrazyTown result = -20.142857")

add_test(NAME kr32_build_c_varargs
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/varargs_c.kr32 --display null)
set_tests_properties(kr32_build_c_varargs PROPERTIES
    PASS_REGULAR_EXPRESSION "mixed varargs 4 \\+ 2.5 \\+ 1.25 = 7")

add_test(NAME kr32_build_c_libc
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/libc_c.kr32 --display null)
set_tests_properties(kr32_build_c_libc PROPERTIES PASS_REGULAR_EXPRESSION "heap walk=0")

add_test(NAME kr32_build_c_strings
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/strings_c.kr32 --display null)
set_tests_properties(kr32_build_c_strings PROPERTIES
    PASS_REGULAR_EXPRESSION "memmove: ababcd")

add_test(NAME kr32_build_c_binarytree
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/binarytree_c.kr32 --display null)
set_tests_properties(kr32_build_c_binarytree PROPERTIES
    PASS_REGULAR_EXPRESSION "AVL tree of engineers \\(height 6, 30 names\\)")

# G-218: a frame-sized buffer is moved by the host, and a rejected range leaves
# memory unchanged. The step cap is far below the roughly ten million
# instructions an 800x600 byte loop needs, so the row fails if the runtime falls
# back to the guest loop.
add_test(NAME kr32_run_c_bulk_memory
    COMMAND $<TARGET_FILE:kr32> vm ${KR32_TEST_IMAGE_DIR}/bulk_memory_c.kr32
            --display null --max-steps 300000)
set_tests_properties(kr32_run_c_bulk_memory PROPERTIES
    PASS_REGULAR_EXPRESSION "bulk: ok")

add_test(NAME kr32_host_smoke
    COMMAND ${CMAKE_COMMAND}
        -DKR32=$<TARGET_FILE:kr32>
        -DIMAGE=${KR32_TEST_IMAGE_DIR}/fileio_c.kr32
        -DBINARY_DIR=${PROJECT_BINARY_DIR}
        -P ${PROJECT_SOURCE_DIR}/cmake/RunHostSmoke.cmake)

if(KR32_EMBED_OS)
    add_test(NAME kr32_run_os_embedded
        COMMAND ${CMAKE_COMMAND}
            -DKR32=$<TARGET_FILE:kr32>
            -DBINARY_DIR=${PROJECT_BINARY_DIR} -DSKIP_BUILD=1
            -P ${PROJECT_SOURCE_DIR}/cmake/RunOsEmbedded.cmake)
endif()

add_test(NAME kr32_run_os_fixture
    COMMAND $<TARGET_FILE:kr32> os
            "${KR32_OS_IMAGE_DIR}/kernel.kr32" --display null
            --bios "${KR32_OS_IMAGE_DIR}/bios.kr32"
            --max-steps 12000000 --serial-input "exit 0\n")
set_tests_properties(kr32_run_os_fixture PROPERTIES
    LABELS "integration"
    PASS_REGULAR_EXPRESSION "HALTED exit=0")

# G-218 under KR32OS: a user program moves, fills and overlaps buffers through
# the host bulk-memory syscalls, and an unmapped page in either range returns
# -EFAULT with no partial effect.
add_test(NAME kr32_os_bulk_memory
    COMMAND $<TARGET_FILE:kr32> os
            "${KR32_OS_IMAGE_DIR}/kernel.kr32" --display null
            --bios "${KR32_OS_IMAGE_DIR}/bios.kr32"
            --max-steps 4000000 --serial-input "run bulkcheck\nexit 0\n")
set_tests_properties(kr32_os_bulk_memory PROPERTIES
    LABELS "integration"
    PASS_REGULAR_EXPRESSION "bulkcheck: ok")

# The common display ABI from a KR32OS user process (kernel syscall 79): the
# kernel validates the canonical block and every guest buffer against the user
# page tables, then issues the host hypercall SYS 60 from kernel mode. The
# program checks INFO, colours, cursor and text commands, a prefilled line from
# --display-input, the raw key queue, and the statuses for a bad block and a
# kernel address. Rows: the serial marker (the program returns its failure
# count) and the screen the host device rendered (--dump display).
add_test(NAME kr32_os_display_syscall
    COMMAND $<TARGET_FILE:kr32> os
            "${KR32_OS_IMAGE_DIR}/kernel.kr32" --display null
            --bios "${KR32_OS_IMAGE_DIR}/bios.kr32"
            --max-steps 8000000 --serial-input "run displaycheck\nexit 0\n"
            --display-input "d\nAB\n")
set_tests_properties(kr32_os_display_syscall PROPERTIES
    LABELS "integration"
    PASS_REGULAR_EXPRESSION "displaycheck: ok")

add_test(NAME kr32_os_display_screen
    COMMAND $<TARGET_FILE:kr32> os
            "${KR32_OS_IMAGE_DIR}/kernel.kr32" --display null --dump display
            --bios "${KR32_OS_IMAGE_DIR}/bios.kr32"
            --max-steps 8000000 --serial-input "run displaycheck\nexit 0\n"
            --display-input "d\nAB\n")
set_tests_properties(kr32_os_display_screen PROPERTIES
    LABELS "integration"
    PASS_REGULAR_EXPRESSION "kr32OS display ok")

# The embedded OS images are build output. This row rebuilds them twice from the
# same sources and requires both builds, and the copy the VM embedded, to be
# identical: a nondeterministic OS build fails here.
if(KR32_CHECK_OS_IMAGES AND KR32_EMBED_OS)
    add_test(NAME kr32_os_images_match_source
        COMMAND ${CMAKE_COMMAND}
            -DKRC=${KRG_KRC}
            -DROOT=${PROJECT_SOURCE_DIR}
            -DSCRATCH=${PROJECT_BINARY_DIR}/os-repro
            -DOS_DIR=${KR32_OS_IMAGE_DIR}
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckOsImages.cmake)

    # G-108: the builders pass --source-root, so the images are identical under
    # any checkout path; this row refuses the absolute checkout path in them.
    add_test(NAME kr32_os_images_no_build_paths
        COMMAND ${CMAKE_COMMAND}
            -DROOT=${CMAKE_CURRENT_SOURCE_DIR}/../..
            "-DBINARIES=${KR32_OS_IMAGE_DIR}/bios.kr32;${KR32_OS_IMAGE_DIR}/kernel.kr32"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckOsPathHygiene.cmake)
endif()
