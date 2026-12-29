if(NOT KRC_BUILD_TARGET_RUNTIME)
    message(FATAL_ERROR
        "KRC_BUILD_TESTS=ON requires KRC_BUILD_TARGET_RUNTIME=ON: the test rows "
        "run the staged per-target runtime and sysroot. Re-run with "
        "-DKRC_BUILD_TARGET_RUNTIME=ON (the default), or set -DKRC_BUILD_TESTS=OFF.")
endif()

# Executed-row accounting (T3/M-38): every VM guard below is wrapped so a
# missing VM cannot silently shrink the suite. See cmake/ExecutedRows.cmake.
include(${PROJECT_SOURCE_DIR}/cmake/ExecutedRows.cmake)

add_executable(krc_tests
    unit/main.cpp
    unit/test_source_manager.cpp
    unit/test_diagnostics.cpp
    unit/test_ir.cpp
    unit/test_irgen.cpp
    unit/test_machine_ir.cpp
    unit/test_machine_liveness.cpp
    unit/test_machine_cfg.cpp
    unit/test_kr232_cfg.cpp
    unit/test_kr232_backend.cpp
    unit/test_mem2reg.cpp
    unit/test_inline.cpp
    unit/test_kr32_encoder.cpp
    unit/test_assembler.cpp
    unit/test_register_allocator.cpp
    unit/test_kro_object.cpp
    unit/test_linker.cpp
    unit/test_kdbg.cpp
    unit/test_kdbg_v11.cpp
    unit/test_archive.cpp
    unit/test_lexer.cpp
    unit/test_parser.cpp
    unit/test_preprocessor.cpp
    unit/test_sema.cpp
    unit/test_sysroot_bits.cpp
    unit/test_kr232_encoder.cpp
    unit/test_kr232_parser.cpp
    unit/test_kr232_assembler.cpp
    unit/test_kr232_debug.cpp
    unit/test_kr232_image.cpp
    unit/test_kr232_object.cpp
    unit/test_kr232_roundtrip.cpp
    unit/test_kr232_descriptor.cpp
    unit/test_target.cpp
    unit/test_listing.cpp
    unit/test_kr216_encoder.cpp
    unit/test_kr216_object.cpp
    unit/test_kr216_image.cpp
    unit/test_kr216_debug.cpp
    unit/test_kr32_debug.cpp
    unit/test_kr216_backend.cpp
    unit/test_fixture_extractor.cpp
    unit/test_toolchain.cpp
)
target_link_libraries(krc_tests PRIVATE
    krc::toolchain krc_fixture_extractor)
target_include_directories(krc_tests PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_include_directories(krc_tests SYSTEM PRIVATE "${PROJECT_SOURCE_DIR}/third_party/doctest")
target_compile_definitions(krc_tests PRIVATE KRC_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_compile_features(krc_tests PRIVATE cxx_std_20)
krc_apply_warnings(krc_tests)

# Recorded-path options the cross-host gate rows pass to the build's link recipe
# (ADR 0020). They mirror the ones the staged-runtime targets use, so a row can
# prove the same image bytes the build ships are host-independent.
set(KRC_TEST_REMAP_ARGS ${KRC_BUILD_PATH_REMAP_ARGS})

# The VM file-service tests need a writable host directory. The default is a
# dedicated directory under the test output; a sandboxed runner can point this
# at a writable location instead of weakening the test.
set(KRC_TEST_FS_ROOT "" CACHE PATH "Writable root for VM filesystem tests")
function(krc_configure_fs_root name)
    if(KRC_TEST_FS_ROOT)
        set(root "${KRC_TEST_FS_ROOT}/${name}")
    else()
        set(root "${KRC_TEST_OUTPUT_DIR}/${name}")
    endif()
    file(MAKE_DIRECTORY "${root}")
    set(KRC_FS_ROOT "${root}" PARENT_SCOPE)
endfunction()
# doctest 2.4.11 unconditionally includes <ciso646> when the compiler is Clang
# (doctest.h:498), to detect libc++ through _LIBCPP_VERSION. libstdc++ 15 answers that
# include with a #warning -- "<ciso646> is not a standard header since C++20" -- and
# Clang routes #warning through -W#warnings, which -Werror makes fatal. The diagnostic is
# not ours and cannot be fixed from our code, so it is demoted rather than silenced: the
# warning still prints, and every project source stays under -Werror.
#
# Measured, because "demoted" sounds like it could hide one of ours: a #warning written in
# a test file still fails the build. -Wpedantic reports it as a C++23 extension, and that
# error is untouched by -Wno-error=#warnings. Only a #warning from a *system* header is
# demoted, which is exactly the ciso646 case and nothing else. Upstream tracks the include
# as doctest issue #900, and a doctest upgrade that drops it retires this line.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(krc_tests PRIVATE "-Wno-error=#warnings")
endif()
krc_apply_sanitizers(krc_tests)

# The archive-input linker row needs an `ar` archive; the toolchain ships no
# archiver and the host platforms do not agree on an `ar` on PATH, so this test
# target writes the fixture's archive (tests/tools/make_archive.cpp).
add_executable(krc_make_archive tools/make_archive.cpp)
target_compile_features(krc_make_archive PRIVATE cxx_std_20)
krc_apply_warnings(krc_make_archive)

add_test(NAME krc_tests COMMAND krc_tests)
add_test(NAME krc_install_version_header
    COMMAND ${CMAKE_COMMAND}
            -DBUILD_DIR=${PROJECT_BINARY_DIR}
            -DWORK=${KRC_TEST_OUTPUT_DIR}/install-version-header
            "-DCONFIG=$<CONFIG>"
            -DCXX=${CMAKE_CXX_COMPILER}
            -DCXX_ID=${CMAKE_CXX_COMPILER_ID}
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckInstalledVersionHeader.cmake)

# The vmcli surface is also runnable on its own, so a failing contract row names
# itself in the log instead of hiding inside the one whole-unit row.

# The presenter's headless rows. Each writes a unique output path: the unit cases
# run inside krc_tests, the assets row only reads the source tree, and the
# screenshot row writes into its own work directory.

# A fixed scene through the null backend, compared byte for byte with the
# committed PPM. The driver is host-independent: the glyph bitmap is compiled data
# and the renderer is integer arithmetic.
add_test(NAME krc_tree_boundary
    COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${PROJECT_SOURCE_DIR}
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckTreeBoundary.cmake)

if(TARGET krc)
    add_test(NAME krc_version COMMAND $<TARGET_FILE:krc> --version)
    set_tests_properties(krc_version PROPERTIES PASS_REGULAR_EXPRESSION
    "krc 0\\.2\\.0\nbuild (Debug|Release|RelWithDebInfo|MinSizeRel|unspecified|multi-config [^,]*), revision ([0-9a-f]+|unknown), [A-Za-z]")


    # Assert the whole profile table (and the absence of removed kr16), not only
    # that "kr32" appears somewhere in the output.
    add_test(NAME krc_list_targets
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckListTargets.cmake)

    add_test(NAME krc_unknown_target COMMAND $<TARGET_FILE:krc> --target=unknown)
    set_tests_properties(krc_unknown_target PROPERTIES WILL_FAIL TRUE)

    # kr232 (plan §5, M0): the target is named and has no backend. The expected
    # message is the one M2's profile row produces; at M0 the tool still answers
    # "unknown target", so this test is red until that row lands. It is the
    # failing test the guide's step 1 asks for, and M2 turns it green without
    # editing it.
    # The M0 refusal test asked for "has no code generator yet"; that premise is
    # obsolete now that the backend exists, so it is replaced by the two checks M3
    # promises: the profile reports a backend, and -S reaches it with a prologue.
    add_test(NAME krc_kr232_has_backend
        COMMAND $<TARGET_FILE:krc> --list-targets)
    set_tests_properties(krc_kr232_has_backend PROPERTIES
        PASS_REGULAR_EXPRESSION "kr232  register  pointer=32  data=ilp32  backend=yes")

    add_test(NAME krc_kr232_prologue
        COMMAND ${CMAKE_COMMAND} "-DKRC=$<TARGET_FILE:krc>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_min.c"
                -DTARGET=kr232 -P "${CMAKE_CURRENT_SOURCE_DIR}/emit_asm.cmake")
    set_tests_properties(krc_kr232_prologue PROPERTIES
        PASS_REGULAR_EXPRESSION "enter #0, #0")

    # The kr232 sysroot's widths against the profile: 8, 16 and 32-bit integers,
    # a 32-bit pointer, and no 64-bit integer type at all, because the ABI records
    # long_long_bits as zero.
    add_test(NAME krc_kr232_sysroot_widths
        COMMAND $<TARGET_FILE:krc> --target=kr232 -fsyntax-only
                --sysroot ${PROJECT_SOURCE_DIR}/sysroot
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_stdint.c")

    # A frame-size check at the boundary: one int local is one 4-byte slot, so the
    # prologue's ENTER immediate must be 4.
    add_test(NAME krc_kr232_frame
        COMMAND ${CMAKE_COMMAND} "-DKRC=$<TARGET_FILE:krc>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_frame.c"
                -DTARGET=kr232 -P "${CMAKE_CURRENT_SOURCE_DIR}/emit_asm.cmake")
    set_tests_properties(krc_kr232_frame PROPERTIES
        PASS_REGULAR_EXPRESSION "enter #0, #0")

    # A translation unit with no function emits no instruction block. The kr232
    # backend's cross-block text passes indexed the CFG's first block
    # unconditionally, so `-S` and `-c` stopped at a debug assertion (a modal
    # dialog, which never exits) before writing anything; the other targets have
    # no block-indexing pass and completed. Both inputs must emit for every
    # target: the -S rows assert the file exists and is non-empty, and a failed
    # object write makes krc exit non-zero, so the -c rows' exit status covers
    # the output as well.
    foreach(no_function_target IN ITEMS kr32  kr216 kr232)
        add_test(NAME krc_empty_translation_unit_asm_${no_function_target}
            COMMAND ${CMAKE_COMMAND}
                    -DEXE=$<TARGET_FILE:krc>
                    -DTARGET=${no_function_target}
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/empty_translation_unit.c
                    -DOUT=${KRC_TEST_OUTPUT_DIR}/empty_translation_unit.${no_function_target}.s
                    "-DEXPECT=target ${no_function_target}"
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckAssemblyOutput.cmake)
        add_test(NAME krc_global_only_asm_${no_function_target}
            COMMAND ${CMAKE_COMMAND}
                    -DEXE=$<TARGET_FILE:krc>
                    -DTARGET=${no_function_target}
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_only.c
                    -DOUT=${KRC_TEST_OUTPUT_DIR}/global_only.${no_function_target}.s
                    "-DEXPECT=target ${no_function_target}"
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckAssemblyOutput.cmake)
        add_test(NAME krc_empty_translation_unit_object_${no_function_target}
            COMMAND $<TARGET_FILE:krc> -c
                    "--target=${no_function_target}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/empty_translation_unit.c"
                    -o "${KRC_TEST_OUTPUT_DIR}/empty_translation_unit.${no_function_target}.kro")
        add_test(NAME krc_global_only_object_${no_function_target}
            COMMAND $<TARGET_FILE:krc> -c
                    "--target=${no_function_target}"
                    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_only.c"
                    -o "${KRC_TEST_OUTPUT_DIR}/global_only.${no_function_target}.kro")
    endforeach()

    # The six kr232 cross-block text passes each appended a phantom empty final
    # line, so the emitted -O1 assembly ended with seven newlines where -O0's
    # ended with one; the assembler hashes the whole text, so the extra lines
    # leaked into the object's debug-label prefix and build ID. One row holds
    # every level to a single trailing newline and requires the levels to agree.
    add_test(NAME krc_kr232_assembly_trailing_newline
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DTARGET=kr232
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_min.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/kr232_assembly_trailing_newline
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_assembly_trailing_newline.cmake)

    # The two kr232 containers the dump and executed rows read are build output:
    # they are compiled and linked here from their sources, with the source root
    # named so the debug data carries a relative path.
    set(KRC_KR232_IMAGE_DIR "${PROJECT_BINARY_DIR}/kr232-images")
    function(krc_build_kr232_test_image name entry)
        add_custom_command(
            OUTPUT "${KRC_KR232_IMAGE_DIR}/${name}.kr232"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${KRC_KR232_IMAGE_DIR}"
            COMMAND $<TARGET_FILE:krc> -c --target kr232
                    "tests/fixtures/${name}.s"
                    -o "${KRC_KR232_IMAGE_DIR}/${name}.o"
            COMMAND $<TARGET_FILE:krld> "--entry=${entry}" --base=0x200
                    "${KRC_KR232_IMAGE_DIR}/${name}.o"
                    -o "${KRC_KR232_IMAGE_DIR}/${name}.kr232"
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            DEPENDS "${PROJECT_SOURCE_DIR}/tests/fixtures/${name}.s" krc krld
            COMMENT "Building the kr232 test image ${name}.kr232"
            VERBATIM)
    endfunction()
    krc_build_kr232_test_image(kr232-fixture main)
    krc_build_kr232_test_image(kr232-draw main)
    add_custom_target(krc_kr232_images ALL
        DEPENDS "${KRC_KR232_IMAGE_DIR}/kr232-fixture.kr232"
                "${KRC_KR232_IMAGE_DIR}/kr232-draw.kr232")
    # A real .kr232 produced by `krc -c` and `krld --entry=main --base=0x200` from a
    # two-instruction .s file, built above. The decode says the container carries a .kdbg with
    # the fixture's source, both lines and the main function.
    add_test(NAME krc_kr232_dump_symbols
        COMMAND $<TARGET_FILE:krc> --dump-symbols
                "${KRC_KR232_IMAGE_DIR}/kr232-fixture.kr232")
    set_tests_properties(krc_kr232_dump_symbols PROPERTIES
        PASS_REGULAR_EXPRESSION "KDBG target=5[^\n]*lines=2 functions=1")

    # The same container executed under the kr232 emulator: it pushes R2, asks to
    # exit with R7 = 0 and the emulator returns that as its process status. The
    # second test asks for the wrong status on purpose, so the runner's message is
    # exercised rather than assumed.
    if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_kr232_run_fixture
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_KR232_IMAGE_DIR}/kr232-fixture.kr232
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        add_test(NAME krc_kr232_run_wrong_exit
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_KR232_IMAGE_DIR}/kr232-fixture.kr232
                    -DEXPECT_EXIT=7
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_kr232_run_wrong_exit PROPERTIES WILL_FAIL TRUE)

        # The drawing fixture: one pixel into the back surface, a flip, a clean
        # exit. The hash pins the rendered screen, and the wrong-hash test proves
        # the comparison runs.
        add_test(NAME krc_kr232_run_draw
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_KR232_IMAGE_DIR}/kr232-draw.kr232
                    -DEXPECT_EXIT=0
                    -DFRAME_HASH=e8bda242f061f369
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        add_test(NAME krc_kr232_wrong_frame
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_KR232_IMAGE_DIR}/kr232-draw.kr232
                    -DEXPECT_EXIT=0
                    -DFRAME_HASH=0000000000000000
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_kr232_wrong_frame PROPERTIES WILL_FAIL TRUE)

        # The cross-VM display ABI edge rules (krcm/docs/display-abi.md §5.2, §6, §8.1): the
        # same fixture is built for kr32, kr216 and kr232 and returns its failed-check
        # count, so a status that drifts on one machine fails that machine's row.
        add_test(NAME krc_run_display_errata_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/display_errata.c
                    "-DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/display.c;${PROJECT_SOURCE_DIR}/targets/kr232/runtime/display_call.s"
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_display_errata_kr232
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The first compiled programs: a byte stored to a frame slot and loaded
        # back, and a constant return. Both go through crt0 so the status `main`
        # returns is the status the process exits with.
        add_test(NAME krc_kr232_run_charload
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_charload.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_charload
                    -DEXPECT_EXIT=65
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
                    # Every frame object must end at or below FP: read the compiler's own
        # frame record for a function holding an array, a double and a struct.
        add_test(NAME krc_kr232_frame_layout
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_frame_objects.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_frame_layout
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckKr232FrameLayout.cmake)
        # A frame whose objects sit deeper than a signed-byte displacement: the
        # address has to be formed in R8, and every object must still end below FP.
        add_test(NAME krc_kr232_deep_frame
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_deep_frame.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_deep_frame
                    -DEXPECT_EXIT=3
                    -DEXPECT_PARAM=seed
                    -DMIN_DEPTH=128
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckKr232FrameLayout.cmake)
        # Windows reports a 32-bit process status, POSIX only the low eight bits.
        if(WIN32)
            set(KR232_EXIT300_PROCESS_ARG -DEXPECT_EXIT=300)
        else()
            set(KR232_EXIT300_PROCESS_ARG)
        endif()
        # The C runtime: printf, malloc/free, strcpy, strlen and atoi, built from
        # the ported library and its host layer. Every call is emitted in the wide
        # form because the runtime object is far larger than rel16 can reach.
        add_test(NAME krc_kr232_runtime
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_runtime.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_runtime
                    -DEXPECT_CONSOLE=total=55 float=8
                    -DEXPECT_STATUS=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Sub-word casts: one shared fixture runs on KR216 and KR232, with KR32
        # as the control. It prints the reproducer line and one varargs
        # promotion line; any failed semantic check exits nonzero. The full
        # runtime supplies printf, and the wide call form reaches it.
        add_test(NAME krc_run_kr232_narrow_cast_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/narrow_cast_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_narrow_cast_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=a=255 b=0 c=1.*promote sc=-1 uc=255 ss=-1 us=65535 bool=1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_bool_conversion_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_conversion_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_bool_conversion_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=boolvals 1 0 1 1 1.*boolpromote 1 1 1 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_subword_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/subword_compound_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_subword_compound_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=compound ok"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_bool_conversion_semantics_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_conversion_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_bool_conversion_semantics_cpp
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=cppbool 1 0 1 1 1.*cppboolpromote 1 1 1 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Sema float constant assertions and C++ scalar functional casts. These
        # fixtures print nothing; exit 0 proves the compile-time/runtime checks.
        add_test(NAME krc_run_kr232_float_constant_assertions
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_constant_assertions.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_float_constant_assertions
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_float_constant_assertions_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_constant_assertions.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_float_constant_assertions_cpp
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_functional_cast_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/functional_cast.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_functional_cast_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # One-byte i1 storage: compile-time bool aggregates in a data image.
        add_test(NAME krc_run_kr232_bool_data_image
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_data_image.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_data_image_data.c;${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s"
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_bool_data_image
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=boolimage ok"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Unary sub-word promotions; the run row checks the promoted results.
        add_test(NAME krc_run_kr232_unary_subword_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_subword_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_unary_subword_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=unary -1 -129 -128 128 127 -1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The cross-block CSE shape: both optimiser levels must compile without
        # leaving a use of the erased duplicate behind.
        add_test(NAME krc_compile_kr232_cross_block_cse_o1
            COMMAND $<TARGET_FILE:krc> -c --target=kr232 -O1
                    --sysroot ${KRC_STAGE_SYSROOT}
                    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cross_block_cse.c"
                    -o "${KRC_TEST_OUTPUT_DIR}/krc_compile_kr232_cross_block_cse_o1.kro")
        add_test(NAME krc_compile_kr232_cross_block_cse_o2
            COMMAND $<TARGET_FILE:krc> -c --target=kr232 -O2
                    --sysroot ${KRC_STAGE_SYSROOT}
                    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cross_block_cse.c"
                    -o "${KRC_TEST_OUTPUT_DIR}/krc_compile_kr232_cross_block_cse_o2.kro")

        add_test(NAME krc_run_kr232_bitfield_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_compound_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_bitfield_compound_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=bitfield 5 -1 12 3 -2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Batch 1 IRGen: ++/-- on bit-fields and C _Bool, width-based unary
        # promotion on bit-fields, and compound assignments with a floating RHS.
        add_test(NAME krc_run_kr232_bitfield_unary_inc_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_unary_inc_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_bitfield_unary_inc_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=bitunary -6 -5 4 5 3 5"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_float_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_compound_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_float_compound_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=floatcompound 2 2 3"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Task-177 Sema unary-promotion fixtures: compile-time constant matrix
        # and argument/overload type resolution. They need no libc or headers.
        add_test(NAME krc_run_kr232_unary_promotion_constants
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_promotion_constants.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_unary_promotion_constants
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_unary_promotion_arguments
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_promotion_arguments.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_unary_promotion_arguments
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The same full-runtime image with the installed far-call packages, the
        # package set the debugger/project full-runtime fallback links. GC is the
        # default and drops the unreferenced package objects; the explicit
        # opt-out keeps them. The map proves which side of the switch ran. The
        # narrow packages stay with the package-only and fileio-first rows.
        add_test(NAME krc_run_kr232_gc_full
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_runtime.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DPACKAGES=${KRC_STAGE_RUNTIME_KR232}
                    -DFAR_PACKAGES=ON
                    -DFAR_CALLS=ON
                    -DREJECT_MAP=cons_puts
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_gc_full
                    -DEXPECT_CONSOLE=total=55 float=8
                    -DEXPECT_STATUS=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_nogc_full
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_runtime.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DPACKAGES=${KRC_STAGE_RUNTIME_KR232}
                    -DFAR_PACKAGES=ON
                    -DFAR_CALLS=ON
                    -DGC_SECTIONS=OFF
                    -DEXPECT_MAP=cons_puts
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_nogc_full
                    -DEXPECT_CONSOLE=total=55 float=8
                    -DEXPECT_STATUS=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Per-function sections inside one translation unit: KR232 emits
        # `.text.<function>`, so GC drops an unreachable function and keeps main.
        # The no-GC control retains both sections.
        add_test(NAME krc_run_kr232_gc_function_drop
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_function.c
                    -DREJECT_MAP=unused_library_function
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_gc_function_drop
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_nogc_function_drop
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_function.c
                    -DGC_SECTIONS=OFF
                    -DEXPECT_MAP=unused_library_function
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_nogc_function_drop
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        # The collected function's V/W records go with its section; main's local
        # stays. The no-GC control keeps both variables.
        add_test(NAME krc_dump_kr232_gc_function_drop
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_gc_function_drop/kr232_program.kr232)
        set_tests_properties(krc_dump_kr232_gc_function_drop PROPERTIES
            DEPENDS krc_run_kr232_gc_function_drop
            PASS_REGULAR_EXPRESSION "variable main.visible"
            FAIL_REGULAR_EXPRESSION "unused_library_function")
        add_test(NAME krc_dump_kr232_nogc_function_drop
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_nogc_function_drop/kr232_program.kr232)
        set_tests_properties(krc_dump_kr232_nogc_function_drop PROPERTIES
            DEPENDS krc_run_kr232_nogc_function_drop
            PASS_REGULAR_EXPRESSION "variable unused_library_function.hidden")

        # Retained type/line/static debug weight: the unused helper, its local
        # static data and its private type are collected; main's records stay and
        # the per-instruction line records on one source line coalesce. The
        # checker measures file/KDBG/loaded bytes and the KDBG counts.
        add_test(NAME krc_run_kr232_gc_debug_trim
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_gc_debug_trim.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DPACKAGES=${KRC_STAGE_RUNTIME_KR232}
                    -DFAR_PACKAGES=ON
                    -DFAR_CALLS=ON
                    -DREJECT_MAP=unused_helper
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_gc_debug_trim
                    -DEXPECT_CONSOLE=trim ok 13
                    -DEXPECT_STATUS=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_nogc_debug_trim
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_gc_debug_trim.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DPACKAGES=${KRC_STAGE_RUNTIME_KR232}
                    -DFAR_PACKAGES=ON
                    -DFAR_CALLS=ON
                    -DGC_SECTIONS=OFF
                    -DEXPECT_MAP=unused_helper
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_nogc_debug_trim
                    -DEXPECT_CONSOLE=trim ok 13
                    -DEXPECT_STATUS=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_dump_kr232_gc_debug_trim
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_gc_debug_trim/kr232_program.kr232)
        set_tests_properties(krc_dump_kr232_gc_debug_trim PROPERTIES
            DEPENDS krc_run_kr232_gc_debug_trim
            PASS_REGULAR_EXPRESSION "used_data"
            FAIL_REGULAR_EXPRESSION "unused_helper")
        add_test(NAME krc_dump_kr232_nogc_debug_trim
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_nogc_debug_trim/kr232_program.kr232)
        set_tests_properties(krc_dump_kr232_nogc_debug_trim PROPERTIES
            DEPENDS krc_run_kr232_nogc_debug_trim
            PASS_REGULAR_EXPRESSION "unused_helper")
        add_test(NAME krc_check_kr232_gc_debug_trim
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DVM=${KRC_KR232_VM}
                    -DGC_IMAGE=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_gc_debug_trim/kr232_program.kr232
                    -DNOGC_IMAGE=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_nogc_debug_trim/kr232_program.kr232
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckKr232GcDebugTrim.cmake)
        set_tests_properties(krc_check_kr232_gc_debug_trim PROPERTIES
            DEPENDS "krc_run_kr232_gc_debug_trim;krc_run_kr232_nogc_debug_trim"
            PASS_REGULAR_EXPRESSION "KR232 debug trim:")

        # A program built against the installed packages: the header declares
        # cons_puts and the staged object defines it. Without the package objects
        # this links to an undefined symbol, which is how the package runtime went
        # missing from the prefix in the first place.
        add_test(NAME krc_kr232_packages
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_console.c
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DPACKAGES=${KRC_STAGE_SYSROOT}/kr232/lib
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_packages
                    -DEXPECT_CONSOLE=packages
                    -DEXPECT_STATUS=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # An old prefix with narrow packages and full-runtime sources but no
        # far-call copies must fail the full-runtime build with that directory
        # named, as the debugger/project fallbacks do, instead of overflowing.
        add_test(NAME krc_kr232_old_prefix_fails_explicitly
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_runtime.c
                    -DNARROW_PACKAGES=${KRC_STAGE_RUNTIME_KR232}
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_old_prefix_fails_explicitly
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckKr232OldPrefix.cmake)
        set_tests_properties(krc_kr232_old_prefix_fails_explicitly PROPERTIES
            PASS_REGULAR_EXPRESSION "old prefix without debug-runtime/far fails explicitly")

        # The shared display API end to end: examples/ttt.c drives the cursor,
        # colours and key queue through SYS 5. The scripted keys end the game and
        # answer the replay prompt; the transcript is the kr232 display grid.
        add_test(NAME krc_kr232_run_ttt
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${PROJECT_SOURCE_DIR}/examples/ttt.c
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/include
                    -DPACKAGES=${KRC_STAGE_RUNTIME_KR232}
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_ttt
                    -DINPUT=19283n
                    -DEXPECT_TRANSCRIPT=Score: you
                    -DEXPECT_STATUS=0
                    -DMAX_STEPS=5000000
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)


        # The common cycle counter (krc/cycles.h): two readings around a loop
        # must differ, so the row asserts that the counter advanced rather than
        # a value, which is not reproducible.
        add_test(NAME krc_kr232_run_cycles
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${PROJECT_SOURCE_DIR}/tests/fixtures/c/cycles.c
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/include
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DFAR_CALLS=1
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_cycles
                    -DMAX_STEPS=5000000
                    -DEXPECT_TRANSCRIPT=cycles elapsed
                    -DEXPECT_STATUS=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A status above 2^31: the machine keeps the whole word, and only the
        # printed status can carry it because a POSIX process status cannot.
        add_test(NAME krc_kr232_status_high
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/status-high.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_status_high
                    -DEXPECT_STATUS=2147483653
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        # An array global must not overlap the globals after it.
        add_test(NAME krc_kr232_globals
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_globals.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_globals
                    -DEXPECT_EXIT=12
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_kr232_three_functions
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_three_functions.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_three_functions
                    -DEXPECT_EXIT=131
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_kr232_run_varargs
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_varargs.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_varargs
                    -DEXPECT_EXIT=45
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    add_test(NAME krc_kr232_varargs_function
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_varargs_fn.c
                -DINCLUDE=${PROJECT_SOURCE_DIR}/sysroot/kr232/include
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_varargs_function
                -DEXPECT_EXIT=0
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_kr232_encoding_roundtrip
                COMMAND ${CMAKE_COMMAND}
                        -DKRC=$<TARGET_FILE:krc>
                        -DKRLD=$<TARGET_FILE:krld>
                        -DDIS=${KRC_KR232_VM}
                        -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_encoding_roundtrip/roundtrip
                        -P ${PROJECT_SOURCE_DIR}/cmake/CheckKr232EncodingRoundTrip.cmake)
        # ADR 0062, executed: a base formed 128 bytes below a .data word, loaded
        # through [r3+128]. The fixture cannot assemble before the fix, so this row
        # shows the new form runs and not merely that it decodes.
        add_test(NAME krc_kr232_run_offset_form
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/kr232_offset_form.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_offset_form
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_kr232_run_exit300
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_exit300.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_exit300
                    -DEXPECT_STATUS=300
                    ${KR232_EXIT300_PROCESS_ARG}
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_kr232_run_fp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_fp.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_fp
                    -DEXPECT_EXIT=4
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_kr232_run_return42
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_return42.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_return42
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_kr232_run_add
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_add.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_add
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        # Both sides of one branch: the false path falls through to 42, the true
        # path takes the early return. A single test would not show the branch is
        # decided rather than always taken.
        add_test(NAME krc_kr232_run_branch_false
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_branch.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_branch_false
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_kr232_run_branch_true
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_branch_true.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_branch_true
                    -DEXPECT_EXIT=1
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        # By-value parameters: a char and a short arrive in R2 and R3 and the sum
        # comes back in R2, so 65 + 0 proves the call and both narrow loads.
        add_test(NAME krc_kr232_run_params
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_params.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_params
                    -DEXPECT_EXIT=65
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        # The runtime's console path: putchar_ writes the terminal page and the
        # transcript is what a reader would see.
        add_test(NAME krc_kr232_run_transcript
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc.c
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_hello.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_transcript
                    -DEXPECT_EXIT=0
                    -DEXPECT_TRANSCRIPT=Hi!
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The drawing packages: gfx_fill_rect into the back surface, then a flip.
        # The hash differs from a flip-only program's, which is what makes this
        # evidence that the pixels land rather than that the program halted.
        add_test(NAME krc_kr232_run_gfx_draw
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/gfx.c
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_draw.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_gfx_draw
                    -DINCLUDE=${PROJECT_SOURCE_DIR}/sysroot/kr232/include
                    -DEXPECT_EXIT=0
                    -DEXPECT_FRAME=438710e84aa0bd25
                    -DBLANK_IMAGE=${KRC_KR232_BLANK_IMAGE}
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The console package writes the console page, and the emulator's
        # transcript prints those bytes, so the text a program wrote is readable.
        add_test(NAME krc_kr232_run_cons
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/cons.c
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_cons.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_cons
                    -DINCLUDE=${PROJECT_SOURCE_DIR}/sysroot/kr232/include
                    -DEXPECT_EXIT=0
                    -DEXPECT_TRANSCRIPT=cons!
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The three-char record by value: the copy must be size-exact, so 1 + 2 + 3
        # is 6 only if each member landed at its own byte.
        add_test(NAME krc_kr232_run_struct
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_struct.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_struct
                    -DEXPECT_EXIT=6
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A record returned by value: the callee copies into the destination the
        # caller names in R6, and 4 + 5 + 6 is 15 only if all three bytes arrived.
        add_test(NAME krc_kr232_run_sret
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_sret.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_sret
                    -DEXPECT_EXIT=15
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A call whose result is a record argument: the inner call returns into a
        # temporary and the outer takes it as a memory-class parameter.
        add_test(NAME krc_kr232_run_nested
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_nested.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_nested
                    -DEXPECT_EXIT=15
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A virtual call through a base pointer reaches the override: 2, not 4.
        # Now that kKr232.has_eh is true (ADR 0065), the destructor-bearing C++
        # units below emit cleanup landing pads that reference _Unwind_Resume.
        # These three programs never throw, so they link fileio_full.s, whose
        # weak _Unwind_Resume and __krc_current_exception definitions are the
        # documented non-throwing-program runtime and keep the program
        # unwinder-free.
        add_test(NAME krc_kr232_run_virtual
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_virtual.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_virtual
                    -DEXPECT_EXIT=2
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Batch 2 regressions: KR32 variadic outgoing-area overlap (Invoke)
        # and KR232 indirect calls returning a double from F0.
        add_test(NAME krc_run_kr232_containers_example_regression
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/containers_example_regression.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_containers_example_regression
                    -DEXPECT_EXIT=42
                    "-DEXPECT_TRANSCRIPT=kr216 ready: 4 values, last=9"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_virtual_double_return_regression
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_double_return_regression.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_virtual_double_return_regression
                    -DEXPECT_EXIT=42
                    "-DEXPECT_TRANSCRIPT=area_x100=625"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Batch 3 compiler correctness on KR232: conditional bit-field width,
        # non-atomic floating increments, and IRGen/Sema literal typing.
        add_test(NAME krc_run_kr232_conditional_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conditional_bitfield_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_conditional_bitfield_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=condbit -3 -2 4 0 -2 1 -3"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_floating_increment_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/floating_increment_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_floating_increment_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=floatinc 3 7 7"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_integer_literal_runtime_typing
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/integer_literal_runtime_typing.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_integer_literal_runtime_typing
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=lit 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_binary_typing_promotion
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/binary_typing_promotion.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_binary_typing_promotion
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_argument_type_expression_gaps
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/argument_type_expression_gaps.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_argument_type_expression_gaps
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_huge_integer_literals
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/huge_integer_literals.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_huge_integer_literals
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_wide_shift_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_shift_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_wide_shift_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=shift 133621204 -62038417 32622"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_long_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/long_bitfield_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_long_bitfield_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=lb 5 2 2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_wide_multiply_frame_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_multiply_frame_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_wide_multiply_frame_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=mul 239313645 239313645 -26505"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_negative_zero_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/negative_zero_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_negative_zero_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=nzb 1 1 1 1 1 0 0 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_unsigned_shift_folding
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unsigned_shift_folding.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_unsigned_shift_folding
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_constexpr_float_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_float_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_constexpr_float_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_functional_cast_typedefs
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/functional_cast_typedefs.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_functional_cast_typedefs
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_address_constants
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/address_constants.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_address_constants
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_bitfield_layout_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_layout_initializer_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_bitfield_layout_initializer_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=bfl 42 6 77 22 7 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_bitfield_method_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_method_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_bitfield_method_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=bfm 64 6 12 2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_narrow_global_layout_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/narrow_global_layout_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_narrow_global_layout_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=narrow 90 107 1 2 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_nonfoldable_float_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nonfoldable_float_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nonfoldable_float_data.c;${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s"
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_nonfoldable_float_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=fexpr 1 1 2 5 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_function_address_runtime_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_address_runtime_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_function_address_runtime_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=fnaddr 2 3 2 13 1 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_aggregate_global_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_data.c;${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s"
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_aggregate_global_initializer_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_aggregate_global_initializer_semantics_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_data.cpp;${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s"
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_aggregate_global_initializer_semantics_cpp
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_legacy_bitfield_layout_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_layout_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_legacy_bitfield_layout_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=legacy bitfield"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_legacy_bitfield_pointer_atomic_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_pointer_atomic_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_legacy_bitfield_pointer_atomic_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=legacy bitfield c"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_wide_far_frame_carry
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_far_frame_carry.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_wide_far_frame_carry
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_negative_zero_printf
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/negative_zero_printf.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_negative_zero_printf
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=nzf=.*nzw="
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_float_ebg_negative_zero
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_ebg_negative_zero.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_float_ebg_negative_zero
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=nze=.*nzg="
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_pointer_identity_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_pointer_identity_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_pointer_identity_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_constexpr_class_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_class_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_constexpr_class_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_member_pointer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_member_pointer_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_overload_constexpr_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_overload_constexpr_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_overload_constexpr_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_default_argument_shadow_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_default_argument_shadow_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_default_argument_shadow_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_constructor_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constructor_default_argument_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_constructor_default_argument_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_braced_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_braced_default_argument_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_braced_default_argument_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A global with a user constructor in a translation unit without main.
        # The unit's per-TU initializer is in `.init_array`, so startup must run
        # it even though only the main unit's wrapper runs its own initializer.
        add_test(NAME krc_run_kr232_cross_tu_global_ctor
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_ctor/main.cpp
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_ctor/globals.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cross_tu_global_ctor
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cross_tu_global_order
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/main.cpp
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_a.cpp;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_b.cpp;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_common.cpp;${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s"
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cross_tu_global_order
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_member_pointer_residual_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_residual_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_member_pointer_residual_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_overload_free_address_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_overload_free_address_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_overload_free_address_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_catch_parameter_shadow_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_catch_parameter_shadow_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DEXTRA_FAR=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/eh.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_catch_parameter_shadow_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_scalar_new_oom_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_scalar_new_oom_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_scalar_new_oom_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_overload_free_cross_tu
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cxx_overload_free_cross_tu/main.cpp
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cxx_overload_free_cross_tu/defs.cpp"
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_overload_free_cross_tu
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_dmi_explicit_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_dmi_explicit_initializer_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_dmi_explicit_initializer_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_dmi_pointer_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_dmi_pointer_bitfield_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_dmi_pointer_bitfield_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_base_aggregate_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_base_aggregate_initializer_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_base_aggregate_initializer_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_base_aggregate_dmi_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_base_aggregate_dmi_bitfield_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_base_aggregate_dmi_bitfield_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_new_array_value_init_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_new_array_value_init_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_new_array_value_init_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_runtime_new_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_runtime_new_array_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_runtime_new_array_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_array_record_cleanup_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/array_record_cleanup_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_array_record_cleanup_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=arr 2 4 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_legacy_bitfield_large_frame_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_large_frame_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_legacy_bitfield_large_frame_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=dbg align 7 99 5"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_local_array_destructor
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_array_destructor.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_local_array_destructor
                    -DEXPECT_EXIT=2
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_early_return_array
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/early_return_array.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_early_return_array
                    -DEXPECT_EXIT=2
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_printf_integer_large
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_integer_large.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_printf_integer_large
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=zero=.*radix=.*widthstar="
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_printf_integer_parity
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_integer_parity.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_printf_integer_parity
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=zero=.*neg=.*limits=.*widthstar="
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_spilled_pointer_store_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/spilled_pointer_store_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_spilled_pointer_store_semantics
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_printf_zero_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_zero_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_printf_zero_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=0"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_conversion_operator
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conversion_operator.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_conversion_operator
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_conversion_operator_debug
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conversion_operator_debug.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_conversion_operator_debug
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_global_record_aggregate_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_aggregate_semantics.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_aggregate_data.c;${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s"
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_global_record_aggregate_semantics
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_global_record_brace_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_brace_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_brace_data.cpp;${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s"
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_global_record_brace_semantics
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_printf_return_count
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_return_count.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_printf_return_count
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=d=-42 u=65535.*l=-2147483648,4294967295,ffffffff"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_constexpr_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_array_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_constexpr_array_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_constexpr_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_default_argument_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_constexpr_default_argument_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_member_pointer_extensions
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_extensions.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_member_pointer_extensions
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_array_record_lifetime_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/array_record_lifetime_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_array_record_lifetime_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=static 54.*global 54"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_array_lifetime_guard_order_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_array_lifetime_guard_order_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_array_lifetime_guard_order_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=C1 C2 C3 C4 C5.*C6 C7 C8 C9 D9 D8 D7 D6.*C10 C11 C12 C13.*A4 A3 A2 A1 D13 D12 D11 D10 D5 D4 D3 D2 D1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_kr232_cxx_nested_record_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_nested_record_array_semantics.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_cxx_nested_record_array_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=nested 70 78"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)



        # The reserved typeinfo word below the vptr must be present and zero: this
        # program reads it and returns it, so 0 is the assertion.
        add_test(NAME krc_kr232_run_typeinfo
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_typeinfo.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_typeinfo
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The keyboard package has no way to be exercised without input injection,
        # so its check is that it compiles against the profile's headers.
        add_test(NAME krc_kr232_input_compiles
            COMMAND $<TARGET_FILE:krc> -c --target kr232
                    -I ${PROJECT_SOURCE_DIR}/sysroot/kr232/include
                    ${PROJECT_SOURCE_DIR}/targets/kr232/runtime/input.c
                    -o "${KRC_TEST_OUTPUT_DIR}/kr232_input.o")

        # The KDBG invariants a debugger relies on, on a compiled image: target 5,
        # a line and a function present, and every line inside a function span.
        add_test(NAME krc_kr232_kdbg_invariants
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_add.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_kdbg_invariants
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckKr232Kdbg.cmake)


        # The gate's C++ program: a class with a virtual call, a record by value, a
        # record returned, and an array. 2 + 15 + 0 is 17 only if all four work.
        add_test(NAME krc_kr232_run_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_cpp.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_run_cpp
                    -DEXPECT_EXIT=17
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # --- C++ exception handling, KR232 (ADR 0065; kr232-plan §15) --------
        # Every row in this group links libc_full, fileio_full and eh.s.
        # libc_full's __cxa_* helpers reference _Unwind_Resume and
        # __krc_current_exception; fileio_full defines both weakly and eh.s
        # defines both strongly, so the linker gives a throwing program the
        # unwinder and leaves a program that never throws on the two-instruction
        # trap stub (ADR 0065 §Runtime).
        #
        # far-call relaxation uses R7, while eh.s keeps its walk state in R8/R9,
        # so these rows assemble eh.s with wide calls through EXTRA_FAR.
        set(KR232_EH_RUNTIME ${PROJECT_SOURCE_DIR}/targets/kr232/runtime/eh.s)
        set(KR232_EH_FILEIO ${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s)
        set(KR232_EH_LIBC ${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c)
        set(KR232_EH_INCLUDE ${KRC_STAGE_SYSROOT}/kr232/include)

        # The plan's exceptions pair: the link row writes the image and the run
        # row executes exactly that image, so a link-only result cannot be
        # mistaken for a semantic pass. 42 is the shared fixture's outcome on
        # KR32 (krc_run_exceptions).
        add_test(NAME krc_link_exceptions_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/exceptions.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_exceptions_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_exceptions_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_exceptions_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_exceptions_kr232 PROPERTIES
            DEPENDS krc_link_exceptions_kr232)

        # The cleanup pair: a destructor runs while the exception propagates and
        # the handler observes the value (42 is the shared fixture's outcome on
        # KR32, krc_run_exception_cleanup).
        add_test(NAME krc_link_exception_cleanup_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/exception_cleanup.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_exception_cleanup_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_exception_cleanup_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_exception_cleanup_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_exception_cleanup_kr232 PROPERTIES
            DEPENDS krc_link_exception_cleanup_kr232)

        # The cleanup-pad base errata: an object declared outside the try stays
        # alive through the handler, and a by-value handler parameter survives a
        # nested try. 42 only if both hold (ADR 0027 errata).
        add_test(NAME krc_link_exception_cleanup_base_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/exception_cleanup_base.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_exception_cleanup_base_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_exception_cleanup_base_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_exception_cleanup_base_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_exception_cleanup_base_kr232 PROPERTIES
            DEPENDS krc_link_exception_cleanup_base_kr232)

        # Minimal implicit noexcept (ADR 0068) on KR232: both escapees must
        # terminate with 134, not return the catch-all's value.
        add_test(NAME krc_link_noexcept_destructor_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_destructor_terminate.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_noexcept_destructor_terminate_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_noexcept_destructor_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_noexcept_destructor_terminate_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_noexcept_destructor_terminate_kr232 PROPERTIES
            DEPENDS krc_link_noexcept_destructor_terminate_kr232)
        add_test(NAME krc_link_noexcept_copy_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_copy_terminate.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_noexcept_copy_terminate_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_noexcept_copy_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_noexcept_copy_terminate_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_noexcept_copy_terminate_kr232 PROPERTIES
            DEPENDS krc_link_noexcept_copy_terminate_kr232)

        # ADR 0066 copy detection on KR232: the caller copy, the nested copy,
        # the untouched source and the once-destroyed callee object must hold.
        add_test(NAME krc_run_copy_constructor_only_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_constructor_only.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_copy_constructor_only_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Copy-assignment selection on KR232: an in-class and an out-of-line
        # operator=, a base subobject, a member and array elements, self
        # assignment and a by-value operand all run the user operator.
        add_test(NAME krc_run_copy_assignment_selection_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_assignment_selection.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_copy_assignment_selection_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Copy versus move assignment and element-wise array assignment on KR232:
        # 42 only if every selection and count holds.
        add_test(NAME krc_run_move_assignment_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/move_assignment.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_move_assignment_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Same-name member overloads on KR232: argument count and argument type
        # select the overload, a const receiver reaches the const one, and a
        # declaration in the class body shares its identity with the out-of-line
        # definition. 42 only if every call selected what it named.
        add_test(NAME krc_run_member_overloads_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_overloads.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_member_overloads_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # `std::string = "text"` on KR232: the declared operator=(const char*)
        # is reached and the literal is assigned. libc_full supplies malloc;
        # far calls because libc_full is larger than rel16 reaches.
        add_test(NAME krc_run_string_assignment_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/string_assignment.cpp
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_string_assignment_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # An explicit member copy-initialiser copy-constructs the member through
        # the hidden-pointer boundary on KR232; 42 only if every count holds.
        add_test(NAME krc_run_member_copy_initializer_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_copy_initializer.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_member_copy_initializer_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The same direct-construction principle on KR232: the elided member
        # initialiser runs one constructor and no copy.
        add_test(NAME krc_run_member_direct_initializer_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_direct_initializer.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_member_direct_initializer_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A prvalue returned by a call is elided into the member on KR232 too:
        # one construction, zero copies.
        add_test(NAME krc_run_member_call_initializer_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_call_initializer.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_member_call_initializer_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A file-scope copy initialiser runs the copy constructor on KR232: one
        # copy construction, one default construction for the source.
        add_test(NAME krc_run_global_copy_initializer_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_copy_initializer.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_global_copy_initializer_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A file-scope direct-initialisation with an argument calls the
        # constructor that matches it: `S by_value(5)` runs `S(int)`, and
        # `S braced{7}` does the same. The counters in the fixture fail the row
        # if the default constructor ran instead.
        add_test(NAME krc_run_global_value_initializer_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_value_initializer.cpp
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_global_value_initializer_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # A floating-point global is data in the object, not a zero fill plus a
        # run-time store: the probe translation unit defines no `main`, so its
        # globals are never initialised at run time. KR232 stores `float` as
        # binary64, which the cast-to-int assertions cover without assuming a
        # width.
        add_test(NAME krc_run_global_float_initializer_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_float_initializer.c
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_float_initializer_data.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_global_float_initializer_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The ADR 0068 dated amendment's indirect paths, now exercised on KR232
        # too: deleting through the vtable's destructor slot runs the derived
        # destructor, and a no-capture lambda called through its function pointer
        # reaches the emitted body. Each pair links the image once and runs that
        # image, so a link-only result cannot be mistaken for a semantic pass.
        add_test(NAME krc_run_virtual_destructor_delete_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_destructor_delete.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_virtual_destructor_delete_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_lambda_function_pointer_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda_function_pointer.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_lambda_function_pointer_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        # The terminate contract through the same two indirect paths: 134 is the
        # uncaught-exception status, not the handler's value.
        add_test(NAME krc_link_noexcept_virtual_destructor_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_virtual_destructor_terminate.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_noexcept_virtual_destructor_terminate_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_noexcept_virtual_destructor_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_noexcept_virtual_destructor_terminate_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_noexcept_virtual_destructor_terminate_kr232 PROPERTIES
            DEPENDS krc_link_noexcept_virtual_destructor_terminate_kr232)
        add_test(NAME krc_link_noexcept_function_pointer_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_function_pointer_terminate.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_noexcept_function_pointer_terminate_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_noexcept_function_pointer_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_noexcept_function_pointer_terminate_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_noexcept_function_pointer_terminate_kr232 PROPERTIES
            DEPENDS krc_link_noexcept_function_pointer_terminate_kr232)

        # A statically known `noexcept` target reached through a cast pointer
        # terminates on KR232 too (ADR 0068 amendment).
        add_test(NAME krc_link_function_pointer_noexcept_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_noexcept_terminate.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_noexcept_terminate_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_function_pointer_noexcept_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_noexcept_terminate_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_function_pointer_noexcept_terminate_kr232 PROPERTIES
            DEPENDS krc_link_function_pointer_noexcept_terminate_kr232)

        # A constant file-scope function pointer is a statically known target on
        # KR232 too: the `noexcept` call through it terminates.
        add_test(NAME krc_link_function_pointer_global_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_global_terminate.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_global_terminate_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_function_pointer_global_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_global_terminate_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_function_pointer_global_terminate_kr232 PROPERTIES
            DEPENDS krc_link_function_pointer_global_terminate_kr232)

        # The documented not-enforced cases stay propagating on KR232: 42 only
        # if all three exceptions were caught.
        add_test(NAME krc_link_function_pointer_not_enforced_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_not_enforced.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_not_enforced_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_function_pointer_not_enforced_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_not_enforced_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_function_pointer_not_enforced_kr232 PROPERTIES
            DEPENDS krc_link_function_pointer_not_enforced_kr232)

        # A pointer whose declared type is `noexcept` is non-throwing on KR232
        # too: the reassigned pointer's call terminates with 134.
        add_test(NAME krc_link_function_pointer_type_noexcept_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_type_noexcept_terminate.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_type_noexcept_terminate_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_function_pointer_type_noexcept_terminate_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_type_noexcept_terminate_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_function_pointer_type_noexcept_terminate_kr232 PROPERTIES
            DEPENDS krc_link_function_pointer_type_noexcept_terminate_kr232)

        # A `noexcept(false)` or unannotated pointer type stays potentially
        # throwing on KR232: both exceptions reach their handlers (42).
        add_test(NAME krc_link_function_pointer_type_not_enforced_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_type_not_enforced.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_type_not_enforced_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_function_pointer_type_not_enforced_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_function_pointer_type_not_enforced_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_function_pointer_type_not_enforced_kr232 PROPERTIES
            DEPENDS krc_link_function_pointer_type_not_enforced_kr232)

        # A goto out of a destructor scope or a catch handler runs those
        # cleanups on KR232 too; 42 only if every one happened.
        add_test(NAME krc_link_goto_cleanup_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/goto_cleanup.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DLINK_ONLY=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_goto_cleanup_kr232
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_goto_cleanup_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR232_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/krc_link_goto_cleanup_kr232/kr232_program.kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr232Image.cmake)
        set_tests_properties(krc_run_goto_cleanup_kr232 PROPERTIES
            DEPENDS krc_link_goto_cleanup_kr232)

        # An exception that no frame catches terminates with status 134, the
        # value KR32 uses (ADR 0065 Q4-A).
        add_test(NAME krc_run_uncaught_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_uncaught.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_uncaught_kr232
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

# A by-value handler parameter whose copy constructor throws while entering the
# handler must terminate: the old code caught that new exception in the
# enclosing catch-all and returned 8, so 134 discriminates.
add_test(NAME krc_run_catch_copy_terminate_kr232
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DVM=${KRC_KR232_VM}
            -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_catch_copy_terminate.cpp
            -DLIBC=${KR232_EH_LIBC}
            -DEXTRA=${KR232_EH_FILEIO}
            -DEXTRA_FAR=${KR232_EH_RUNTIME}
            -DINCLUDE=${KR232_EH_INCLUDE}
            -DFAR_CALLS=ON
            -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_catch_copy_terminate_kr232
            -DEXPECT_EXIT=134
            -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The positive half of the weak-stub split: both fileio_full.s and eh.s
        # are linked, the throw crosses a cleanup pad (so _Unwind_Resume runs),
        # and the handler must observe 7 + 9 * 10 = 97. The weak trap stub exits
        # 1, so this row fails if the linker does not prefer eh.s's strong
        # definition. This is the explicit no-GC control; the row below runs
        # the same shape under GC.
        add_test(NAME krc_run_weak_override_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_weak_override.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DGC_SECTIONS=OFF
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_weak_override_kr232
                    -DEXPECT_EXIT=97
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The same throw/cleanup shape under --gc-sections. fileio_full.s's
        # weak `_Unwind_Resume`, `__krc_current_exception` and
        # `__krc_eh_terminate` stubs appear before eh.s's and libc_full's
        # strong definitions in this link, so GC must resolve strong-over-weak
        # the same way the final definitions table does; the weak trap stub
        # would exit 1 instead of reaching the handler with 97.
        add_test(NAME krc_run_weak_override_kr232_gc
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_weak_override.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DGC_SECTIONS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_weak_override_kr232_gc
                    -DEXPECT_EXIT=97
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The KR232 counterpart of the KR216 unused-operator descriptor row:
        # std::string's inline operator+ has a `.cpp_except` descriptor but is
        # unreachable. With per-function sections GC drops `.text._op_add` and
        # prunes its descriptor record; the no-GC control keeps both.
        add_test(NAME krc_run_kr232_gc_unused_descriptor
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_descriptor.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DREJECT_MAP=_op_add
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_gc_unused_descriptor
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        add_test(NAME krc_run_kr232_nogc_unused_descriptor
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_descriptor.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DGC_SECTIONS=OFF
                    -DEXPECT_MAP=_op_add
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_nogc_unused_descriptor
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The pad-entry SP restore (ADR 0065 §Backend): a cleanup pad whose
        # destructor calls a function, and a handler that calls one. 26 is
        # unreachable if the pad prologue does not restore SP before the call,
        # because the call would build its frame over the frames being unwound.
        add_test(NAME krc_run_stack_restore_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_stack_restore.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_stack_restore_kr232
                    -DEXPECT_EXIT=26
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # An exception caught in a different translation unit: the throwing
        # function is a second source object, so the catch has to match a
        # typeinfo defined there and the merged table has to cover both units.
        add_test(NAME krc_run_cross_tu_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_cross_tu_main.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    "-DEXTRA=${KR232_EH_FILEIO};${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_cross_tu_throw.cpp"
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_cross_tu_kr232
                    -DEXPECT_EXIT=37
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # Catch selection by value, by reference and by const reference, the
        # three forms ADR 0065 §Capability names (ADR 0026 §Landing pads says
        # `catch (T e)` copies the object). Returns 42 when all three matched
        # and observed the thrown value.
        add_test(NAME krc_run_catch_forms_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_catch_forms.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DEXTRA=${KR232_EH_FILEIO}
                    -DEXTRA_FAR=${KR232_EH_RUNTIME}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_catch_forms_kr232
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        # The negative half of the weak-stub split: a throwing program linked
        # without eh.s must fail at link time with undefined symbol
        # '__cxa_throw', not stop silently at run time.
        add_test(NAME krc_link_without_eh_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_uncaught.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DIO=${KR232_EH_FILEIO}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_link_without_eh_kr232
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckKr232MissingEhLink.cmake)

        # -fno-exceptions: the KR232 no-section claim. The program is compiled
        # with the flag and its assembly must contain no .cpp_except; the same
        # source without the flag must contain one, so the check is not vacuous.
        # It then links against libc_full and fileio_full only -- no eh.s -- and
        # runs, proving the flag takes the program off the unwinder entirely.
        add_test(NAME krc_run_no_exceptions_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/no_exceptions_clean.cpp
                    -DLIBC=${KR232_EH_LIBC}
                    -DIO=${KR232_EH_FILEIO}
                    -DINCLUDE=${KR232_EH_INCLUDE}
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_no_exceptions_kr232
                    -DEXPECT_EXIT=42
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckKr232NoExceptions.cmake)

        # Two builds of one program must be byte-identical: a frame hash or an
        # image hash is only meaningful if the image is reproducible.
        add_test(NAME krc_kr232_determinism
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_add.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr232_determinism
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckKr232Determinism.cmake)
        krc_executed_rows_end(KR232)
    endif()



    # A call target is an address, not a sixteen-bit immediate: the assembler
    # cannot resolve a symbol to one, so the call materialises it with LEA.


    # `.bss` reserves a zero-filled section with no file bytes. The image test
    # proves it assembles and links; the gated run proves the loader zero-fills it.










    add_test(NAME krc_kr216_asm_object
        COMMAND $<TARGET_FILE:krc> -c --target=kr216
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/kr216/hello.s"
                -o "${KRC_TEST_OUTPUT_DIR}/kr216_hello.kro")
    add_test(NAME krc_kr216_object_header
        COMMAND ${CMAKE_COMMAND}
                -DOBJECT=${KRC_TEST_OUTPUT_DIR}/kr216_hello.kro
                -DTARGET_ID=4
                -DPOINTER_WIDTH=16
                -DSECTION_COUNT=1
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckKroHeader.cmake)
    set_tests_properties(krc_kr216_object_header PROPERTIES
        DEPENDS krc_kr216_asm_object)

    add_test(NAME krc_kr216_link_image
        COMMAND $<TARGET_FILE:krld>
                "${KRC_TEST_OUTPUT_DIR}/kr216_hello.kro"
                -o "${KRC_TEST_OUTPUT_DIR}/kr216_hello.kr216")
    set_tests_properties(krc_kr216_link_image PROPERTIES
        DEPENDS krc_kr216_asm_object)
    add_test(NAME krc_kr216_image_header
        COMMAND ${CMAKE_COMMAND}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr216_hello.kr216
                -DENTRY=0x0200
                -DENTRY_HEX=0002
                -DSECTION_COUNT=2
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckK216Header.cmake)
    set_tests_properties(krc_kr216_image_header PROPERTIES
        DEPENDS krc_kr216_link_image)

    # The corpus floats.c at every optimisation level. Above -O0 the optimiser
    # forwards a float local's initialiser to its first use, so a conversion
    # reaches the backend as a ConstantFloat operand (`fpext f32 2.5 to f64`);
    # the backend must materialise a constant, which owns no frame slot, rather
    # than take its address. A conversion that took the address diagnosed
    # "kr216 value '' kind 5 bits 32 ... has no frame slot" and refused every
    # level except -O0. tests/unit/test_kr216_backend.cpp pins the slot contract.
    foreach(floats_level IN ITEMS O0 O1 O2 Os)
        string(TOLOWER "${floats_level}" floats_suffix)
        add_test(NAME krc_corpus_kr216_floats_c_${floats_suffix}
            COMMAND $<TARGET_FILE:krc> -c --target=kr216 -${floats_level}
                    "${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier1/floats.c"
                    -o "${KRC_TEST_OUTPUT_DIR}/corpus_kr216_floats_${floats_suffix}.kro")
    endforeach()
    if(KRC_KR216_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR216_VM}"))
        krc_executed_rows_begin()
        # The executed row is correctness evidence a compile row cannot be: the
        # asserted `%d` lines are the results of fpext/fptrunc/fptosi on values
        # the optimiser forwarded as constants, so a wrong conversion prints a
        # wrong number while the program still exits 0. The `%f` line is not
        # asserted: this target's libc printf has no floating conversion. The
        # global line is asserted too: `global_double = 4.5` is data in the
        # object, so the squared value converts to 20 rather than reading a zero
        # fill (ADR 0072).
        add_test(NAME krc_run_corpus_kr216_floats
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier1/floats.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_corpus_kr216_floats
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=float 2.5 squared = 6;double 3.25 squared = 10;2.5 + 3.25 = 5;3 + 2.5 + 1.25 = 6;global 4.5 squared = 20;comparisons: ok"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # A floating-point global carries its IEEE bit pattern in the object's
        # data: the probe translation unit defines no `main`, so nothing in it
        # runs a global initialiser and every value can only come from the data
        # section. Scalars, negative and zero values, an array and records are
        # asserted by converting to int (float is binary32 here, binary64 for
        # `double`).
        add_test(NAME krc_run_kr216_global_float_initializer
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_float_initializer.c
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_float_initializer_data.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_global_float_initializer
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # A padded record's field sits at the offset the record layout gives it,
        # not at the sum of the preceding fields' sizes: the initialiser stores
        # through a struct-field getelementptr and every read below addresses the
        # byte the layout names. The fields are read through a global, a
        # run-time-loaded pointer, a run-time array index and a local, and the
        # program returns 42 only when all of them hold the initialised value.
        add_test(NAME krc_run_kr216_padded_aggregate_field
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/padded_aggregate_kr216.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_padded_aggregate_field
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # A 32-bit field follows a `char`: the front end aligns it to four and
        # reports an eight-byte record, and the back end's field offset and
        # record stride must agree or the reads name other bytes. This is the
        # layout the two-byte alignment rule mislaid out.
        add_test(NAME krc_run_kr216_padded_long_field
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/padded_long_kr216.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_padded_long_field
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # The converted values come from a translation unit that never runs a
        # global initialiser, so only the data section can hold them: floating
        # to int/char/short/long, and integer to double/float. Returns 42 only
        # when every conversion matches C's rules.
        add_test(NAME krc_run_kr216_global_scalar_conversion
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_scalar_conversion.c
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_scalar_conversion_data.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_global_scalar_conversion
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        # The cross-VM display ABI edge rules (krcm/docs/display-abi.md §5.2, §6, §8.1): the
        # same fixture is built for kr32, kr216 and kr232 and returns its failed-check
        # count, so a status that drifts on one machine fails that machine's row.
        add_test(NAME krc_run_display_errata_kr216
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/display_errata.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_display_errata_kr216
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # The shared sub-word cast fixture: the same checks as the KR232 row,
        # with the 64-bit cases compiled because this target has long long. The
        # transcript list asserts the reproducer line and the varargs line.
        add_test(NAME krc_run_kr216_narrow_cast_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/narrow_cast_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_narrow_cast_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=a=255 b=0 c=1;promote sc=-1 uc=255 ss=-1 us=65535 bool=1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_bool_conversion_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_conversion_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_bool_conversion_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=boolvals 1 0 1 1 1;boolpromote 1 1 1 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_subword_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/subword_compound_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_subword_compound_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=compound ok"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_bool_conversion_semantics_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_conversion_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_bool_conversion_semantics_cpp
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=cppbool 1 0 1 1 1;cppboolpromote 1 1 1 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # Sema float constant assertions and C++ scalar functional casts on KR216.
        add_test(NAME krc_run_kr216_float_constant_assertions
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_constant_assertions.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_float_constant_assertions
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_float_constant_assertions_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_constant_assertions.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_float_constant_assertions_cpp
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_functional_cast_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/functional_cast.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_functional_cast_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # Batch 2 regressions on KR216: the focused strings/printf runtime row
        # and the two example regressions.
        add_test(NAME krc_run_kr216_runtime_strings_printf
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_runtime_strings_printf.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_runtime_strings_printf
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=copy=hello cat=abcde n=xyz n2=wx;fmt=07|xy    |    9|   9|z     |abc;oct=10,010,0,00010,00010;hex=FF,0XFF,0X0000FF,000000FF ptr=0x0,       0x0;fmtf=[1.500000][2.67][2][2.][00003.50][3.50    ][   +2.2];ties=[0][2][2][4][0.2][0.8];big=[10000000000000000000.00][1234567890123456768.00];wide=[0.100000][0.100000000000000][1.500000000000000];negz=[-0.000000];special=[inf][-inf][nan][+inf][ inf][     inf][inf     ];upper=[INF][-INF][NAN][+INF][INF     ][     INF];sn=[s=7,ok,1.25] ret=11;trunc=[abcde] ret=8;sp=[sp=10,FF] ret=8;vsn=[v=9,ok] ret=6 vsp=[vp=8,hi] ret=7;e1=[1.500000e+00][1.23e+04][1.500000E+00][0001.235e+00];e2=[   1.235e+00][1.235e+00   ][ -1.23e+00][1e+01];e3=[0.000000e+00][-0.000000e+00][1.000000E+00][9.999900e+00];e4=[1.000000e+20][1.000000e-20][1.000000e+308][inf];e5=[INF][-inf][nan];g1=[1.5][0][-0][100][0.0001];g2=[1e-05][1e+06][1e+06][10];g3=[1.5][0][1e+02][1.23e+04][     1.234];g4=[1.234     ][1.50000][1.][00000001.234];g5=[1e+308][4.94066e-324][1e-300];g6=[0.000123456789012345][12345.6789012345];a1=[0x1.8p+0][0x1p+0][0x1.0000000000000p+0][0x2p+0][0x2.00p+0];a2=[0X1.8P+0][0x2.000p+0][-0x001.80p+0][0X2.00P+0];a3=[0x0p+0][-0x0p+0][0x0.0000000000001p-1022][0x1.1ccf385ebc8ap+1023];a4=[inf][nan];tail%"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        # G-263(a): the printf-minimal catalog item. Only the basic integer,
        # string, char and percent conversions are interpreted; every other
        # form is literal and consumes no argument.
        add_test(NAME krc_run_kr216_printf_minimal
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_printf_minimal.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_printf_minimal
                    -DPRINTF_VARIANT=minimal
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=min=[-42][7][65535][ff][FF][ok][z][%];edge=[-32768][32767][65535];lit=[%f][%e][%g][%a][%o][%p][%ld][%llu];lit2=[%5d][%.2d][%#x][% d][%+d][%*d];snlit=[%05d][%ld][q];tail%;sn=[s=7,ok,%] ret=8;f=[42];vf=[ok];v=[x];ok"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_containers_example_regression
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/containers_example_regression.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_containers_example_regression
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_virtual_double_return_regression
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_double_return_regression.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_virtual_double_return_regression
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # Batch 3 compiler correctness on KR216.
        add_test(NAME krc_run_kr216_conditional_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conditional_bitfield_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_conditional_bitfield_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=condbit -3 -2 4 0 -2 1 -3"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_floating_increment_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/floating_increment_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_floating_increment_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=floatinc 3 7 7"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_integer_literal_runtime_typing
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/integer_literal_runtime_typing.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_integer_literal_runtime_typing
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=lit 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        # G-234: startrek promoted with the short script that fits the default
        # 30-row page; the long transcript needs a larger grid (documented).
        add_test(NAME krc_run_startrek_kr216_short
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${PROJECT_SOURCE_DIR}/examples/startrek.cpp
                    -DINPUT_FILE=${PROJECT_SOURCE_DIR}/../vm/kr216/examples/startrek_kr216.txt
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_startrek_kr216_short
                    -DMAX_STEPS=50000000
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=Klingons remaining 20;Status report;Shields now at 100;You have resigned"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_binary_typing_promotion
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/binary_typing_promotion.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_binary_typing_promotion
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_argument_type_expression_gaps
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/argument_type_expression_gaps.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_argument_type_expression_gaps
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_huge_integer_literals
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/huge_integer_literals.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_huge_integer_literals
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_wide_shift_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_shift_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_wide_shift_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=shift 133621204 -62038417 32622"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_long_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/long_bitfield_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_long_bitfield_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=lb 5 2 2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_wide_multiply_frame_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_multiply_frame_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_wide_multiply_frame_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=mul 239313645 239313645 -26505"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_negative_zero_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/negative_zero_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_negative_zero_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=nzb 1 1 1 1 1 0 0 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_unsigned_shift_folding
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unsigned_shift_folding.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_unsigned_shift_folding
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_constexpr_float_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_float_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_constexpr_float_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_functional_cast_typedefs
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/functional_cast_typedefs.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_functional_cast_typedefs
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_address_constants
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/address_constants.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_address_constants
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_bitfield_layout_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_layout_initializer_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_bitfield_layout_initializer_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=bfl 42 6 77 22 7 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_bitfield_method_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_method_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_bitfield_method_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=bfm 64 6 12 2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_narrow_global_layout_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/narrow_global_layout_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_narrow_global_layout_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=narrow 90 107 1 2 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_nonfoldable_float_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nonfoldable_float_semantics.c
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nonfoldable_float_data.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_nonfoldable_float_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=fexpr 1 1 2 5 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_function_address_runtime_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_address_runtime_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_function_address_runtime_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=fnaddr 2 3 2 13 1 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_aggregate_global_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_semantics.c
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_data.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_aggregate_global_initializer_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_aggregate_global_initializer_semantics_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_semantics.cpp
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_data.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_aggregate_global_initializer_semantics_cpp
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_legacy_bitfield_layout_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_layout_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_legacy_bitfield_layout_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=legacy bitfield"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_legacy_bitfield_pointer_atomic_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_pointer_atomic_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_legacy_bitfield_pointer_atomic_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=legacy bitfield c"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_wide_far_frame_carry
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_far_frame_carry.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_wide_far_frame_carry
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_negative_zero_printf
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/negative_zero_printf.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_negative_zero_printf
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=nzf=[0.000000][-0.000000][-0.000000][-0.000000][-0.000000];nzw=[-0.000000][-0.000000][-0000.00][-0.00   ][-0]"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_pointer_identity_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_pointer_identity_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_pointer_identity_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_constexpr_class_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_class_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_constexpr_class_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_member_pointer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_member_pointer_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_overload_constexpr_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_overload_constexpr_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_overload_constexpr_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_default_argument_shadow_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_default_argument_shadow_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_default_argument_shadow_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_constructor_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constructor_default_argument_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_constructor_default_argument_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_braced_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_braced_default_argument_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_braced_default_argument_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cross_tu_global_ctor
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_ctor/main.cpp
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_ctor/globals.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cross_tu_global_ctor
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cross_tu_global_order
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/main.cpp
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_a.cpp;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_b.cpp;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_common.cpp"
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cross_tu_global_order
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_member_pointer_residual_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_residual_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_member_pointer_residual_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_overload_free_address_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_overload_free_address_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_overload_free_address_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_catch_parameter_shadow_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_catch_parameter_shadow_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_catch_parameter_shadow_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_scalar_new_oom_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_scalar_new_oom_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_scalar_new_oom_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_overload_free_cross_tu
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cxx_overload_free_cross_tu/main.cpp
                    "-DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cxx_overload_free_cross_tu/defs.cpp"
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_overload_free_cross_tu
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_dmi_explicit_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_dmi_explicit_initializer_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_dmi_explicit_initializer_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_dmi_pointer_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_dmi_pointer_bitfield_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_dmi_pointer_bitfield_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_base_aggregate_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_base_aggregate_initializer_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_base_aggregate_initializer_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_base_aggregate_dmi_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_base_aggregate_dmi_bitfield_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_base_aggregate_dmi_bitfield_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_new_array_value_init_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_new_array_value_init_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_new_array_value_init_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_runtime_new_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_runtime_new_array_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_runtime_new_array_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_array_record_cleanup_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/array_record_cleanup_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_array_record_cleanup_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=arr 2 4 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_legacy_bitfield_large_frame_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_large_frame_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_legacy_bitfield_large_frame_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=dbg align 7 99 5"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_local_array_destructor
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_array_destructor.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_local_array_destructor
                    -DEXPECT_EXIT=2
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_early_return_array
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/early_return_array.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_early_return_array
                    -DEXPECT_EXIT=2
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_printf_integer_parity
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_integer_parity.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_printf_integer_parity
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=zero=[0][0][0][0][0][0];neg=[-1][-42][-32768][-1];limits=[32767][-32768][65535][65535][ffff][FFFF][177777];flags=[000042][+42][ 42][42    ][    42][00042][   00042];negflags=[-00042][-42][-42][-42   ][-00042];zeroflags=[+0][ 0][00000][0    ][    0];longs=[0][-2147483648][4294967295][ffffffff];widthstar=[    42][42    ][00042]"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_spilled_pointer_store_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/spilled_pointer_store_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_spilled_pointer_store_semantics
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_printf_zero_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_zero_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_printf_zero_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=0"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_conversion_operator_debug
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conversion_operator_debug.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_conversion_operator_debug
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_global_record_aggregate_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_aggregate_semantics.c
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_aggregate_data.c
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr216/include
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_global_record_aggregate_semantics
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_global_record_brace_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_brace_semantics.cpp
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_brace_data.cpp
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr216/include
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_global_record_brace_semantics
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_printf_return_count
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_return_count.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_printf_return_count
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=d=-42 u=65535 x=ff o=10 c=z s=ok f=1.5;[   -42][-42   ][-00042][0xff][010][];l=-2147483648,4294967295,ffffffff"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_length_modifiers
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_length_modifiers.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_length_modifiers
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=len1=[-1][255][ff][377][-12345][65000][12345];len2=[-12345][1234567890123][1234567890123][-12345][1.500000];a b c d e counts=1,3,5,7,9"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_fprintf_family
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_fprintf_family.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_fprintf_family
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=f=[42];vf=[ok];v=[x];e=[7];ret=7,8,6,6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_constexpr_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_array_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_constexpr_array_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_constexpr_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_default_argument_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_constexpr_default_argument_semantics
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_member_pointer_extensions
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_extensions.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_member_pointer_extensions
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_array_record_lifetime_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/array_record_lifetime_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_array_record_lifetime_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=static 54;global 54"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_array_lifetime_guard_order_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_array_lifetime_guard_order_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_array_lifetime_guard_order_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=C1 C2 C3 C4 C5;C6 C7 C8 C9 D9 D8 D7 D6;C10 C11 C12 C13;A4 A3 A2 A1 D13 D12 D11 D10 D5 D4 D3 D2 D1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_cxx_nested_record_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_nested_record_array_semantics.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cxx_nested_record_array_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=nested 70 78"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)



        # One-byte i1 storage: compile-time bool aggregates in a data image.
        add_test(NAME krc_run_kr216_bool_data_image
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_data_image.c
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_data_image_data.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_bool_data_image
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=boolimage ok"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # Unary sub-word promotions; the run row checks the promoted values. On
        # KR216 unsigned short promotes to unsigned int.
        add_test(NAME krc_run_kr216_unary_subword_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_subword_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_unary_subword_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=unary -1 -129 -128 128 127 -1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # The cross-block CSE shape at both optimiser levels.
        add_test(NAME krc_compile_kr216_cross_block_cse_o1
            COMMAND $<TARGET_FILE:krc> -c --target=kr216 -O1
                    --sysroot ${KRC_STAGE_SYSROOT}
                    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cross_block_cse.c"
                    -o "${KRC_TEST_OUTPUT_DIR}/krc_compile_kr216_cross_block_cse_o1.kro")
        add_test(NAME krc_compile_kr216_cross_block_cse_o2
            COMMAND $<TARGET_FILE:krc> -c --target=kr216 -O2
                    --sysroot ${KRC_STAGE_SYSROOT}
                    "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cross_block_cse.c"
                    -o "${KRC_TEST_OUTPUT_DIR}/krc_compile_kr216_cross_block_cse_o2.kro")

        add_test(NAME krc_run_kr216_bitfield_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_compound_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_bitfield_compound_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=bitfield 5 -1 12 3 -2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # Batch 1 IRGen: ++/-- on bit-fields and C _Bool, width-based unary
        # promotion on bit-fields, and compound assignments with a floating RHS.
        add_test(NAME krc_run_kr216_bitfield_unary_inc_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_unary_inc_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_bitfield_unary_inc_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=bitunary -6 -5 4 5 3 5"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_float_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_compound_semantics.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_float_compound_semantics
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=floatcompound 2 2 3"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # Task-177 Sema unary-promotion fixtures; no libc or headers are used.
        add_test(NAME krc_run_kr216_unary_promotion_constants
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_promotion_constants.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_unary_promotion_constants
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_unary_promotion_arguments
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_promotion_arguments.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_unary_promotion_arguments
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        krc_executed_rows_end(KR216)
    endif()

    # --gc-sections on the KR216 runtime. BuildAndRunKr216 now defaults GC ON;
    # the rows without GC_SECTIONS exercise that default, and the no-GC controls
    # pass GC_SECTIONS=OFF explicitly. The unit rows in test_linker.cpp pin the
    # resolution rules; these rows prove the linked images run: a C program
    # calling libc's puts, C++ exception cleanup and destructor scopes (the
    # eh.kro local `__krc_eh_terminate` vs libc.kro global collision), a C++
    # program whose unused operator+ carries a descriptor (the `_op_add`
    # failure), the pre-existing object-drop fixtures, `.init_array`/`.fini_array`
    # roots, and an archive input whose unused member only GC drops.
    if(KRC_KR216_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR216_VM}"))
        krc_executed_rows_begin()
        # The default: libc's puts is retained, unreachable libc functions such
        # as rand are not. The no-GC control keeps the whole library.
        add_test(NAME krc_run_kr216_gc_puts
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/puts.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_puts
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=hello from puts"
                    -DREJECT_MAP=.text.rand
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_nogc_puts
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/puts.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_nogc_puts
                    -DGC_SECTIONS=OFF
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=hello from puts"
                    -DEXPECT_MAP=rand
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # Per-function V/W debug filtering: the unused function's text section is
        # collected, so its locals must not reach KDBG; main's local stays, and
        # the no-GC control retains both.
        add_test(NAME krc_run_kr216_gc_function_drop
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_function.c
                    -DREJECT_MAP=unused_library_function
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_function_drop
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_dump_kr216_gc_function_drop
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_function_drop/program.kr216)
        set_tests_properties(krc_dump_kr216_gc_function_drop PROPERTIES
            DEPENDS krc_run_kr216_gc_function_drop
            PASS_REGULAR_EXPRESSION "variable main.visible"
            FAIL_REGULAR_EXPRESSION "unused_library_function")
        add_test(NAME krc_run_kr216_nogc_function_drop
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_function.c
                    -DGC_SECTIONS=OFF
                    -DEXPECT_MAP=unused_library_function
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_nogc_function_drop
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_dump_kr216_nogc_function_drop
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_nogc_function_drop/program.kr216)
        set_tests_properties(krc_dump_kr216_nogc_function_drop PROPERTIES
            DEPENDS krc_run_kr216_nogc_function_drop
            PASS_REGULAR_EXPRESSION "variable unused_library_function.hidden")

        # Two non-clone definitions share the display name Calc::step. The
        # called int overload is retained; GC drops the long overload, whose
        # V/W records must disappear with it. The no-GC control keeps both.
        add_test(NAME krc_run_kr216_gc_display_collision
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_gc_display_collision.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_display_collision
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_dump_kr216_gc_display_collision
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_display_collision/program.kr216)
        set_tests_properties(krc_dump_kr216_gc_display_collision PROPERTIES
            DEPENDS krc_run_kr216_gc_display_collision
            PASS_REGULAR_EXPRESSION "called_local"
            FAIL_REGULAR_EXPRESSION "dropped_local")
        add_test(NAME krc_run_kr216_nogc_display_collision
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_gc_display_collision.cpp
                    -DGC_SECTIONS=OFF
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_nogc_display_collision
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_dump_kr216_nogc_display_collision
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_nogc_display_collision/program.kr216)
        set_tests_properties(krc_dump_kr216_nogc_display_collision PROPERTIES
            DEPENDS krc_run_kr216_nogc_display_collision
            PASS_REGULAR_EXPRESSION "dropped_local")

        # exception_cleanup.cpp returns 42 only when every cleanup pad and
        # destructor ran. Before the GC fixes this link failed with
        # `undefined symbol '__krc_eh_terminate'`: eh.kro's local label shadowed
        # libc.kro's global in the name-keyed GC map.
        add_test(NAME krc_run_kr216_gc_exception_cleanup
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/exception_cleanup.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_exception_cleanup
                    -DGC_SECTIONS=ON
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # Full exception fixture on KR216. Before the polymorphic layout fix a
        # two-byte pointer target used a four-byte vptr offset, so `value.code`
        # overwrote the saved frame pointer and the unwinder trapped at 0x02B1.
        add_test(NAME krc_run_kr216_exceptions
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/exceptions.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_exceptions
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # The KR216 heap is the shared family heap: a freed block serves the
        # next request that fits, free(NULL) is harmless, blocks are 2-byte
        # aligned, calloc zeroes reused storage and guards the 16-bit product,
        # realloc preserves/grows/shrinks and leaves the original intact on
        # failure, exhaustion returns null, and C++ new/delete/vector/string
        # churn reuses the heap instead of consuming 64 KiB. The coalescing,
        # splitting and `_heapwalk` checks are added by the shared heap rows at
        # the end of this file. The map checks also prove malloc/free are
        # retained while unused calloc/realloc are pruned.
        add_test(NAME krc_run_kr216_heap_free_list
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_heap_free_list.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_heap_free_list
                    -DEXPECT_EXIT=42
                    -DEXPECT_MAP=malloc;free
                    -DREJECT_MAP=calloc;realloc
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_heap_calloc_realloc
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_heap_calloc_realloc.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_heap_calloc_realloc
                    -DEXPECT_EXIT=42
                    "-DEXPECT_MAP=malloc;free;calloc;realloc"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_heap_exhaustion
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_heap_exhaustion.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_heap_exhaustion
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_heap_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_heap_cpp.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_heap_cpp
                    -DEXPECT_EXIT=42
                    -DEXPECT_MAP=malloc;free
                    -DREJECT_MAP=calloc;realloc
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # A program that never allocates keeps no allocator code or data: the
        # map must not name malloc, calloc, realloc, free, heap_next or
        # free_head. This is the GC/pruning half of the heap change; GC stays on
        # through the helper's default.
        add_test(NAME krc_run_kr216_heap_gc_pruned
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/puts.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_heap_gc_pruned
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=hello from puts"
                    -DEXPECT_MAP=puts
                    "-DREJECT_MAP=malloc;free;calloc;realloc;heap_next;free_head"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # A non-throwing destructor program whose cleanup pads reference
        # __krc_eh_terminate too; the same collision failed this image.
        add_test(NAME krc_run_kr216_gc_destructor_scopes
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/destructor_scopes.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_destructor_scopes
                    -DGC_SECTIONS=ON
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # The object-drop fixtures that predate the GC work finally have a row:
        # main references nothing in gc_unused_object.cpp, so GC drops that
        # object and its symbol while the program still returns 42.
        add_test(NAME krc_run_kr216_gc_object_drop
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_main.cpp
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_object.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_object_drop
                    -DGC_SECTIONS=ON
                    -DEXPECT_MAP=main
                    -DREJECT_MAP=unused_library_function
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # A std::string program emits an unused inline operator+ (`_op_add`)
        # with a descriptor. The no-GC link proves the symbol is in the object
        # and links it; the GC link drops the function and must prune the
        # descriptor instead of failing with `defined but has no address`.
        add_test(NAME krc_run_kr216_unused_descriptor
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_descriptor.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_unused_descriptor
                    -DGC_SECTIONS=OFF
                    -DEXPECT_MAP=_op_add
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
        add_test(NAME krc_run_kr216_gc_unused_descriptor
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_descriptor.cpp
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_unused_descriptor
                    -DGC_SECTIONS=ON
                    -DEXPECT_MAP=main
                    -DREJECT_MAP=_op_add
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        # main sees the constructor's marker and the destructor exits 7; a
        # linker that does not root the arrays drops both entries and the
        # program exits 1. The map also proves the targets were kept.
        add_test(NAME krc_run_kr216_gc_init_array
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_init_array.c
                    -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_init_array.s
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_init_array
                    -DGC_SECTIONS=ON
                    "-DEXPECT_MAP=gc_ctor;gc_fini"
                    -DEXPECT_EXIT=7
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)

        add_test(NAME krc_run_kr216_gc_archive
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DMAKE_ARCHIVE=$<TARGET_FILE:krc_make_archive>
                    -DMAIN=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_main.c
                    -DUSED=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_used.c
                    -DUNUSED=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_unused.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_gc_archive
                    -DEXPECT_EXIT=42
                    -DEXPECT_USED_SYMBOL=gc_archive_used
                    -DEXPECT_UNUSED_SYMBOL=gc_archive_unused
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckKr216GcArchive.cmake)
        # `krc image` shares the linker, so it accepts archives and --gc-sections
        # the same way; both archive and direct-object pairs are checked.
        add_test(NAME krc_run_kr216_image_gc_archive
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DMAKE_ARCHIVE=$<TARGET_FILE:krc_make_archive>
                    -DMAIN=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_main.c
                    -DUSED=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_used.c
                    -DUNUSED=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_unused.c
                    -DMODE=image
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_image_gc_archive
                    -DEXPECT_EXIT=42
                    -DEXPECT_USED_SYMBOL=gc_archive_used
                    -DEXPECT_UNUSED_SYMBOL=gc_archive_unused
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckKr216GcArchive.cmake)
        # Archives are eager, so --whole-archive is a compatibility no-op on
        # both front ends; the unused member must stay linked without GC and be
        # collected with GC exactly as in the plain archive row.
        add_test(NAME krc_run_kr216_image_whole_archive
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DMAKE_ARCHIVE=$<TARGET_FILE:krc_make_archive>
                    -DMAIN=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_main.c
                    -DUSED=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_used.c
                    -DUNUSED=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_archive_unused.c
                    -DMODE=image
                    -DWHOLE_ARCHIVE=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_image_whole_archive
                    -DEXPECT_EXIT=42
                    -DEXPECT_USED_SYMBOL=gc_archive_used
                    -DEXPECT_UNUSED_SYMBOL=gc_archive_unused
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckKr216GcArchive.cmake)
        krc_executed_rows_end(KR216)
    endif()

    # <krc/display.h> and the SYS 5 runtime: a program that calls every wrapper and the stdio
    # input/PRNG entry points must compile, link against display.c, syscalls.s and libc.c, and
    # carry the C wrapper entry points in its symbol payload. (The assembly trampoline has no
    # KDBG record; the successful link is its evidence.) Running the program is the kr216
    # repository's guest_display/guest_stdio rows.
    set(kr216_display_symbols
        "display_clear;display_puts;display_read_line;getchar;rand;srand;main")
    add_test(NAME krc_kr216_display_link
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_display.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr216_display_link
                "-DEXPECT_SYMBOLS=${kr216_display_symbols}"
                "-DREJECT_SYMBOLS=function malloc"
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkKr216Display.cmake)
    add_test(NAME krc_kr216_display_link_nogc
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr216_display.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_kr216_display_link_nogc
                "-DEXPECT_SYMBOLS=${kr216_display_symbols};function malloc"
                -DGC_SECTIONS=OFF
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkKr216Display.cmake)

    # LinkRuntime.cmake also serves KR216 (TARGET=kr216, or inferred from the
    # runtime path). Its target default passes --gc-sections, so a program that
    # uses no runtime function keeps neither libc nor display; the opt-out keeps
    # both. The KDBG dump proves which functions survived in each image.
    add_test(NAME krc_link_kr216_linkruntime_gc
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_main.cpp
                -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/linkruntime_kr216_gc.kr216
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_dump_kr216_linkruntime_gc
        COMMAND $<TARGET_FILE:krc> --dump-symbols
                ${KRC_TEST_OUTPUT_DIR}/linkruntime_kr216_gc.kr216)
    set_tests_properties(krc_dump_kr216_linkruntime_gc PROPERTIES
        DEPENDS krc_link_kr216_linkruntime_gc
        PASS_REGULAR_EXPRESSION "function main"
        FAIL_REGULAR_EXPRESSION "function malloc")
    add_test(NAME krc_link_kr216_linkruntime_nogc
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_main.cpp
                -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime/crt0.s
                -DTARGET=kr216
                -DGC_SECTIONS=OFF
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/linkruntime_kr216_nogc.kr216
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_dump_kr216_linkruntime_nogc
        COMMAND $<TARGET_FILE:krc> --dump-symbols
                ${KRC_TEST_OUTPUT_DIR}/linkruntime_kr216_nogc.kr216)
    set_tests_properties(krc_dump_kr216_linkruntime_nogc PROPERTIES
        DEPENDS krc_link_kr216_linkruntime_nogc
        PASS_REGULAR_EXPRESSION "function malloc")

    # The installed package, proved from a separate CMake project: find_package resolves,
    # the imported target carries the headers and archive, and the consumer runs. The outer
    # compiler flags are forwarded so an instrumented (sanitizer) package gets a consumer
    # built and linked with the same instrumentation.






    # A padded record's field sits at the offset the record layout gives it, not
    # at the sum of the preceding fields' sizes: the initialiser stores through a
    # struct-field getelementptr and every read below addresses the byte the
    # layout names. The fields are read through a global, a run-time-loaded
    # pointer, a run-time array index and a local, and the program returns 42 only
    # when all of them hold the initialised value.


    # A virtual call must reach the second vtable slot. The stride was the literal 4 while a KR16
    # pointer is two bytes, so slot 1 read the second entry and called whatever sat there; the
    # program raised an unhandled exception instead of returning a wrong value.

    # The executed KR16 tests report the program's exit status from the sibling
    # VM; a host without a runnable VM registers none of them, as for KR32.





    add_test(NAME krc_link_destructor_scopes
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/destructor_scopes.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/destructor_scopes_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_std_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/utility.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_logical_operators
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/logical_operators.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/logical_operators_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_non_type_templates
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/non_type_templates.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/non_type_templates_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A literal that does not fit its type is diagnosed instead of narrowed:
    # on the KR16 profile `long` is sixteen bits, so this constant has no type
    # that can hold it.
    # A call in a return statement runs once. The forwarding wrapper in the
    # fixture is the shape that exposed a second, discarded call.
    add_test(NAME krc_link_reference_return
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/reference_return.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/reference_return_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_reference_cast_value
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/reference_cast_value.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/reference_cast_value_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_unique_ptr
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unique_ptr.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/unique_ptr_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_copy_and_move_constructors
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_and_move_constructors.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/copy_and_move_constructors_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_rvalue_reference_binding
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/rvalue_reference_binding.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/rvalue_reference_binding_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_arrow_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/arrow_operator.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/arrow_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_side_effects_once
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/side_effects_once.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/side_effects_once_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_record_comparison
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/record_comparison.cpp
                -DEXPECT=no matching 'operator==' for operands of record type 'Item'
                -DOBJECT=${KRC_TEST_OUTPUT_DIR}/record_comparison.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)
    add_test(NAME krc_cxx_return_record_no_conversion
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_record_no_conversion.cpp
                -DEXPECT=the returned record has no conversion to the return type
                -DOBJECT=${KRC_TEST_OUTPUT_DIR}/return_record_no_conversion.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)
    add_test(NAME krc_link_return_call_once
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_call_once.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/return_call_once_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    # Corpus fixtures extracted from vm/kr32/examples. hello, mainentry and
    # binarytree link and run: they need the C library, so LIBCRT is passed.
    # strings.c links and runs on both targets too — libcrt does provide memmove —
    # and the Tier 1 list below executes it. This note used to name three Tier 1 files
    # (types.c, varargs.c, libc-test.c) as KR32-only for using double or float; two of
    # those are not in the corpus, and varargs.c uses neither and compiles for KR16.
    # The sources the profile actually refuses are asserted by
    # krc_cxx_kr16_rejects_double and krc_cxx_kr16_rejects_longlong above.
    # Tier 2 sources. The first three compile on both targets; cxx_tls.cpp uses
    # long long, which the KR16 profile rejects, so it is KR32-only. matrix.cpp is not
    # extracted: it needs kr32/matrix.hpp, which this sysroot does not carry.
    foreach(corpus_source IN ITEMS
            corpus/extracted/tier2/balanced-tree.cpp
            corpus/extracted/tier2/cxx_libc.cpp
            corpus/extracted/tier2/FileOpen.cpp)
        string(REPLACE "/" "_" corpus_name "${corpus_source}")
        string(REPLACE ".cpp" "" corpus_name "${corpus_name}")
        foreach(corpus_target IN ITEMS kr32)
            set(corpus_flags -fsyntax-only)
            add_test(NAME krc_corpus_${corpus_target}_${corpus_name}
                COMMAND $<TARGET_FILE:krc> ${corpus_flags}
                        -I ${PROJECT_SOURCE_DIR}/sysroot/include
                        --sysroot ${KRC_STAGE_SYSROOT}
                        ${CMAKE_CURRENT_SOURCE_DIR}/${corpus_source})
        endforeach()
    endforeach()

    foreach(corpus_source IN ITEMS
            corpus/extracted/tier2/cxx_tls.cpp
            corpus/extracted/tier1/floats.c)
        string(REPLACE "/" "_" corpus_name "${corpus_source}")
        string(REPLACE ".cpp" "" corpus_name "${corpus_name}")
        string(REPLACE ".c" "" corpus_name "${corpus_name}")
        add_test(NAME krc_corpus_kr32_${corpus_name}
            COMMAND $<TARGET_FILE:krc> -fsyntax-only
                    -I ${PROJECT_SOURCE_DIR}/sysroot/include
                    --sysroot ${KRC_STAGE_SYSROOT}
                    ${CMAKE_CURRENT_SOURCE_DIR}/${corpus_source})
    endforeach()
    foreach(corpus_case IN ITEMS hello:corpus/extracted/tier0/hello.c
                                 mainentry:corpus/extracted/tier1/mainentry.c
                                 binarytree:corpus/extracted/tier1/binarytree.c
                                 strings:corpus/extracted/tier1/strings.c)
        string(FIND "${corpus_case}" ":" separator)
        string(SUBSTRING "${corpus_case}" 0 ${separator} corpus_name)
        math(EXPR after "${separator} + 1")
        string(SUBSTRING "${corpus_case}" ${after} -1 corpus_source)
    endforeach()

    foreach(corpus_source IN ITEMS
            corpus/extracted/tier1/hello.cpp)
        string(REPLACE "/" "_" corpus_name "${corpus_source}")
        string(REPLACE ".c" "" corpus_name "${corpus_name}")
        string(REPLACE ".cpp" "" corpus_name "${corpus_name}")
        add_test(NAME krc_corpus_kr32_${corpus_name}
            COMMAND $<TARGET_FILE:krc> -fsyntax-only
                    -I ${PROJECT_SOURCE_DIR}/sysroot/include
                    --sysroot ${KRC_STAGE_SYSROOT}
                    ${CMAKE_CURRENT_SOURCE_DIR}/${corpus_source})
    endforeach()

    # The <vector> growth slice on the sixteen-bit profile. It allocates, so
    # libcrt is linked for malloc/free. `at` is exercised on valid indices only:
    # this profile has no exceptions, so an out-of-range `at` calls abort().
    # The <string> mutation and search slice on the sixteen-bit profile; it
    # allocates, so libcrt is linked for malloc/free.
    add_test(NAME krc_link_dereference_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/dereference_operator.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/dereference_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_paren_initializer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/paren_initializer.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/paren_initializer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_this_subscript
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/this_subscript.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/this_subscript_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_injected_class_name
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/injected_class_name.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/injected_class_name_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_class_templates
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/class_templates.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/class_templates_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_template_functions
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/template_functions.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/template_functions_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_thread_local_storage
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/thread_local_storage.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/thread_local_storage_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_debug_names
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_names.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DIO=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/fileio.s
                -DEH=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/eh.s
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_names.kr32
                "-DEXPECT=function Widget::Widget;function Widget::~Widget;function Widget::size;function Widget::doubled;function Counter::bump;function Counter::value;function helper"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDebugNames.cmake)

    add_test(NAME krc_link_debug_names
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_names.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_names_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_div_and_vsprintf
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/div_and_vsprintf.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/div_and_vsprintf_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    # The runtime built at -O1 used to miscompile lldiv: the allocator kept the
    # result address in a register across the __krc_sdivdi3 helper call. This row
    # links the same program against an -O1 runtime and must still exit 42.
    add_test(NAME krc_link_div_and_vsprintf_o1_runtime
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/div_and_vsprintf.cpp
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/libc.c
                -DLIBC_LEVEL=-O1
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/div_and_vsprintf_o1_runtime.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)









    add_test(NAME krc_link_bitfields
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfields_init.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bitfields_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_matrix
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/matrix2d.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/matrix_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # The fixture only declares the kr32::matrix functions; it links solely
    # because each call lowers to a tile intrinsic.
    add_test(NAME krc_link_matrix_intrinsics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/matrix_intrinsics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/matrix_intrinsics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # RTTI: typeid and dynamic_cast read the vtable/typeinfo layout.
    add_test(NAME krc_link_rtti
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/rtti.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/rtti_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # type_info members: before(), raw_name(), and comparison through a reference.
    add_test(NAME krc_link_typeinfo_members
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/typeinfo_members.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/typeinfo_members_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    # Exceptions: the descriptor table, the unwinder, and catch matching.
    add_test(NAME krc_link_exceptions
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/exceptions.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/exceptions_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_exception_cleanup
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/exception_cleanup.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/exception_cleanup_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

add_test(NAME krc_link_catch_copy_terminate
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_catch_copy_terminate.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/catch_copy_terminate_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # The ADR 0027 cleanup-pad base: an outer object stays alive through the
    # handler and a by-value handler parameter survives a nested try.
    add_test(NAME krc_link_exception_cleanup_base
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/exception_cleanup_base.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/exception_cleanup_base_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # Minimal implicit noexcept (ADR 0068): an exception escaping a destructor
    # during unwinding and one escaping a by-value parameter's copy constructor
    # both terminate with the uncaught-exception status, 134, rather than
    # reaching the fixture's `catch (...)`.
    add_test(NAME krc_link_noexcept_destructor_terminate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_destructor_terminate.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/noexcept_destructor_terminate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_noexcept_copy_terminate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_copy_terminate.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/noexcept_copy_terminate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # Copy-assignment selection: an in-class and an out-of-line operator=, a
    # base subobject, a member and array elements, self assignment and a
    # by-value operand each run the user-declared operator exactly once.
    add_test(NAME krc_link_copy_assignment_selection
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_assignment_selection.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/copy_assignment_selection_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # Copy versus move assignment: the rvalue selects the out-of-line move
    # assignment, the lvalue the copy assignment, and an array member assigns
    # element-wise through the element's own operator.
    add_test(NAME krc_link_move_assignment
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/move_assignment.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/move_assignment_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # Same-name member overloads: different arities, same-arity pairs selected by
    # argument type, a const receiver's const overload, an out-of-line definition
    # and an unqualified call from a member body all resolve to the named one.
    add_test(NAME krc_link_member_overloads
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_overloads.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_overloads_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A class-template instance's same-arity member overloads keep their own
    # signatures, so both are emitted and each call reaches the one it names.
    add_test(NAME krc_link_class_template_member_overloads
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/class_template_member_overloads.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/class_template_member_overloads_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # Overloaded binary and unary member operators resolve by argument
    # conversion; `a + b`, `a == b` and `-a` reach the overload they name.
    add_test(NAME krc_link_overloaded_operator_members
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/overloaded_operator_members.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/overloaded_operator_members_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # An explicit member copy-initialiser calls the member's copy constructor
    # through the hidden-pointer record boundary.
    add_test(NAME krc_link_member_copy_initializer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_copy_initializer.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_copy_initializer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A member-initialiser's prvalue constructs the member in place (C++17
    # mandatory elision): one construction, no copy, no temporary to destroy.
    add_test(NAME krc_link_member_direct_initializer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_direct_initializer.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_direct_initializer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # The same elision for a prvalue a function call returns: one construction
    # into the member, no copy of the returned record.
    add_test(NAME krc_link_member_call_initializer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_call_initializer.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_call_initializer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A file-scope `S copy(source);` copy-constructs `copy`: one copy
    # construction, one default construction for `source`.
    add_test(NAME krc_link_global_copy_initializer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_copy_initializer.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_copy_initializer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A file-scope direct-initialisation with an argument calls the constructor
    # that matches it: `S by_value(5)` runs `S(int)`, `S braced{7}` the same, and
    # the copy-initialisation and default and aggregate shapes still work.
    add_test(NAME krc_link_global_value_initializer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_value_initializer.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_value_initializer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A floating-point global carries its IEEE bit pattern in the object's data
    # section. The probe translation unit defines no `main`, so nothing in it
    # runs a global initialiser; every value the fixture asserts can only come
    # from the data (ADR 0072).
    add_test(NAME krc_link_global_float_initializer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_float_initializer.c
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_float_initializer_data.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_float_initializer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A scalar object initialised with a constant of a different arithmetic type
    # holds the converted value in the object's data: C defines `int x = 1.5;` as
    # 1 (6.3.1.4) and an out-of-range integer initialiser as the target width's
    # low bits (6.3.1.3). The probe translation unit defines no `main`, so only
    # the data can make its assertions pass.
    add_test(NAME krc_link_global_scalar_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_scalar_conversion.c
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_scalar_conversion_data.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_scalar_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # ADR 0068 dated amendment: a destructor reached through its virtual slot
    # and a copy construction inside a lambda body reached through its function
    # pointer are both non-throwing and terminate.
    add_test(NAME krc_link_noexcept_virtual_destructor_terminate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_virtual_destructor_terminate.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/noexcept_virtual_destructor_terminate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_noexcept_function_pointer_terminate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_function_pointer_terminate.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/noexcept_function_pointer_terminate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # ADR 0068's dated amendment: an indirect call whose pointer value is
    # statically known carries the target's own exception specification. The
    # cast call to a `noexcept` function terminates, while the documented limits
    # (a dynamic target and a known non-noexcept target) keep propagating.
    add_test(NAME krc_link_function_pointer_noexcept_terminate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_noexcept_terminate.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/function_pointer_noexcept_terminate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    # A file-scope function pointer with a constant function-address initialiser
    # is static data, so its load names the `noexcept` target and terminates.
    add_test(NAME krc_link_function_pointer_global_terminate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_global_terminate.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/function_pointer_global_terminate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_function_pointer_not_enforced
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_not_enforced.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/function_pointer_not_enforced_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A pointer whose declared type carries a non-throwing contract is enforced
    # without proving the value: the reassigned `noexcept` pointer's call
    # terminates, while `noexcept(false)` and unannotated pointers propagate
    # (ADR 0068 amendment 2026-12-01).
    add_test(NAME krc_link_function_pointer_type_noexcept_terminate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_type_noexcept_terminate.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/function_pointer_type_noexcept_terminate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_function_pointer_type_not_enforced
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_pointer_type_not_enforced.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/function_pointer_type_not_enforced_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # The two indirect paths the noexcept amendment routes through, without an
    # exception: deleting through the vtable's destructor slot runs the derived
    # destructor, and a no-capture lambda called through its function pointer
    # reaches the emitted body. Both are 42 on every target.
    add_test(NAME krc_link_virtual_destructor_delete
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_destructor_delete.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_destructor_delete_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_lambda_function_pointer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda_function_pointer.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lambda_function_pointer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A record whose only special member is an in-class copy constructor is
    # non-trivial for a call (ADR 0066): the caller copies the parameter object
    # once, the copy recurses into nested members, the source is untouched, and
    # the callee destroys the object it owns once.
    add_test(NAME krc_link_copy_constructor_only
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_constructor_only.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/copy_constructor_only_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # -fno-exceptions: a throw is a front-end diagnostic that names the flag, and
    # a program that never throws still compiles. The first row's regex is the
    # assertion: WILL_FAIL would invert it as well. The second row compiles a
    # destructor-bearing program (which without the flag creates cleanup landing
    # pads) and shows the assembly still reaches code generation; KR32 emits a
    # frame-size `.cpp_except` descriptor for every function by design (ADR
    # 0026), so this row does not assert the section's absence on KR32.
    add_test(NAME krc_cxx_no_exceptions_throw
        COMMAND $<TARGET_FILE:krc> -fno-exceptions -c
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/no_exceptions_throw.cpp"
                -o "${KRC_TEST_OUTPUT_DIR}/no_exceptions_throw.kro")
    set_tests_properties(krc_cxx_no_exceptions_throw PROPERTIES
        PASS_REGULAR_EXPRESSION "exception handling is disabled by -fno-exceptions")

    add_test(NAME krc_cxx_no_exceptions_clean
        COMMAND ${CMAKE_COMMAND} "-DKRC=$<TARGET_FILE:krc>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/no_exceptions_clean.cpp"
                "-DFLAGS=-fno-exceptions"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/emit_asm.cmake")
    set_tests_properties(krc_cxx_no_exceptions_clean PROPERTIES
        PASS_REGULAR_EXPRESSION "Guard_dtor")

    # -fno-rtti: `typeid` and `dynamic_cast` are front-end diagnostics that name
    # the flag, and a polymorphic program that uses neither still reaches code
    # generation. The clean row's FAIL_REGULAR_EXPRESSION is the suppression
    # assertion: the vtable is still emitted -- the reserved RTTI word remains in
    # the layout -- but the class's `_ZTI`/`_ZTS` pair is not emitted, because
    # nothing but virtual dispatch needs the class metadata.
    add_test(NAME krc_cxx_no_rtti_typeid
        COMMAND $<TARGET_FILE:krc> -fno-rtti -c
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/no_rtti_typeid.cpp"
                -o "${KRC_TEST_OUTPUT_DIR}/no_rtti_typeid.kro")
    set_tests_properties(krc_cxx_no_rtti_typeid PROPERTIES
        PASS_REGULAR_EXPRESSION "RTTI is disabled by -fno-rtti")

    add_test(NAME krc_cxx_no_rtti_dynamic_cast
        COMMAND $<TARGET_FILE:krc> -fno-rtti -c
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/no_rtti_dynamic_cast.cpp"
                -o "${KRC_TEST_OUTPUT_DIR}/no_rtti_dynamic_cast.kro")
    set_tests_properties(krc_cxx_no_rtti_dynamic_cast PROPERTIES
        PASS_REGULAR_EXPRESSION "RTTI is disabled by -fno-rtti")

    add_test(NAME krc_cxx_no_rtti_clean
        COMMAND ${CMAKE_COMMAND} "-DKRC=$<TARGET_FILE:krc>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/no_rtti_clean.cpp"
                "-DFLAGS=-fno-rtti"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/emit_asm.cmake")
    set_tests_properties(krc_cxx_no_rtti_clean PROPERTIES
        PASS_REGULAR_EXPRESSION "_ZTV"
        FAIL_REGULAR_EXPRESSION "_ZTI")

    # The KR232 form of the same claim: its four-byte reserved RTTI word stays in
    # the vtable (the vptr is the next word) with a zero in it, and no `_ZTI` is
    # emitted for a class that neither throws nor is caught.
    add_test(NAME krc_cxx_no_rtti_clean_kr232
        COMMAND ${CMAKE_COMMAND} "-DKRC=$<TARGET_FILE:krc>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/no_rtti_clean.cpp"
                "-DTARGET=kr232" "-DFLAGS=-fno-rtti"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/emit_asm.cmake")
    set_tests_properties(krc_cxx_no_rtti_clean_kr232 PROPERTIES
        PASS_REGULAR_EXPRESSION "_ZTV"
        FAIL_REGULAR_EXPRESSION "_ZTI")

    add_test(NAME krc_link_aggregate_arguments
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_arguments.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/aggregate_arguments_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_aggregate_values
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_values.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/aggregate_values_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_typedef_tags
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/typedef_tags.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/typedef_tags_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_dynamic_cast_reference
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/dynamic_cast_reference.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/dynamic_cast_reference_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_unknown_option COMMAND $<TARGET_FILE:krc> --no-such-option)
    set_tests_properties(krc_unknown_option PROPERTIES WILL_FAIL TRUE)

    add_test(NAME krc_help_lists_no_exceptions COMMAND $<TARGET_FILE:krc> --help)
    set_tests_properties(krc_help_lists_no_exceptions PROPERTIES
        PASS_REGULAR_EXPRESSION "-fno-exceptions")

    add_test(NAME krc_help_lists_no_rtti COMMAND $<TARGET_FILE:krc> --help)
    set_tests_properties(krc_help_lists_no_rtti PROPERTIES
        PASS_REGULAR_EXPRESSION "-fno-rtti")

    add_test(NAME krc_help_lists_defines COMMAND $<TARGET_FILE:krc> --help)
    set_tests_properties(krc_help_lists_defines PROPERTIES
        PASS_REGULAR_EXPRESSION "-D NAME\\[=VALUE\\]")

    add_test(NAME krc_c_syntax_hello
        COMMAND $<TARGET_FILE:krc> -fsyntax-only
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c")

    add_test(NAME krc_c_syntax_includes
        COMMAND $<TARGET_FILE:krc> -fsyntax-only
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/includes.c")

    add_test(NAME krc_sysroot_override
        COMMAND $<TARGET_FILE:krc> --sysroot "${KRC_STAGE_SYSROOT}" -fsyntax-only
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/includes.c")

    add_test(NAME krc_link_goto
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/goto.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/goto_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A goto that leaves a destructor scope or a catch handler runs those
    # cleanups, and a backward jump does not destroy an object still in scope.
    add_test(NAME krc_link_goto_cleanup
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/goto_cleanup.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/goto_cleanup_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A class-type declaration as the first statement after a label parses and
    # runs; `case:` reaches the same statement parser.
    add_test(NAME krc_link_label_declaration
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/label_declaration.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/label_declaration_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_switch
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/switch.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/switch_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_volatile_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/volatile.c")
    set_tests_properties(krc_volatile_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "load i32, @counter, volatile")

    add_test(NAME krc_volatile_store_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/volatile.c")
    set_tests_properties(krc_volatile_store_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "store i32 2, %local.addr, volatile")

    add_test(NAME krc_volatile_member_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/volatile.c")
    set_tests_properties(krc_volatile_member_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "member.load = load i32, %member.[0-9]+, volatile")

    # A volatile access through a pointer expression, not a name. The qualifier lives on
    # the declared pointer, so the front end has to follow the addition to find it; the
    # three tests pin the load, the store, and that a plain pointer stays unmarked.
    add_test(NAME krc_volatile_pointer_arithmetic_load
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/volatile_pointer_arithmetic.c")
    set_tests_properties(krc_volatile_pointer_arithmetic_load PROPERTIES
        PASS_REGULAR_EXPRESSION "load i32, %ptradd[.0-9]*, volatile")

    add_test(NAME krc_volatile_pointer_arithmetic_store
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/volatile_pointer_arithmetic.c")
    set_tests_properties(krc_volatile_pointer_arithmetic_store PROPERTIES
        PASS_REGULAR_EXPRESSION "store i32 [^,]+, %ptradd[.0-9]*, volatile")

    add_test(NAME krc_volatile_pointer_arithmetic_plain
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/volatile_pointer_arithmetic_plain.c")
    set_tests_properties(krc_volatile_pointer_arithmetic_plain PROPERTIES
        FAIL_REGULAR_EXPRESSION ", volatile")

    add_test(NAME krc_link_volatile
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/volatile.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/volatile_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_c_syntax_stdint
        COMMAND $<TARGET_FILE:krc> -fsyntax-only
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/stdint.c")

    add_test(NAME krc_c_sema_error
        COMMAND $<TARGET_FILE:krc> -fsyntax-only
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/sema_error.c")
    set_tests_properties(krc_c_sema_error PROPERTIES WILL_FAIL TRUE)

    add_test(NAME krc_c_threads_unsupported
        COMMAND $<TARGET_FILE:krc> -fsyntax-only
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/threads_unsupported.c")
    set_tests_properties(krc_c_threads_unsupported PROPERTIES WILL_FAIL TRUE)

    add_test(NAME krc_c_dump_ast
        COMMAND $<TARGET_FILE:krc> --dump-ast
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c")
    set_tests_properties(krc_c_dump_ast PROPERTIES PASS_REGULAR_EXPRESSION "FunctionDefinition 'main'")

    add_test(NAME krc_c_dump_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c")
    set_tests_properties(krc_c_dump_ir PROPERTIES PASS_REGULAR_EXPRESSION "define i32 @main")

    # An inlined clone used to be dumped with an empty name: its result printed as
    # a statement with no `%name =` and every use as a bare `%`. `-Os`'s inliner
    # clones `add_one` and `sum3` into `main`, so the dump exercises the path; the
    # check also requires a clone-qualified name to be present, which keeps the row
    # honest if the inlining policy ever stops firing.
    add_test(NAME krc_dump_ir_clone_names
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/os_size.c
                -DKRC_ARGS=-Os
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckIrDumpNames.cmake)

    add_test(NAME krc_c_emit_hello_asm
        COMMAND ${CMAKE_COMMAND} "-DKRC=$<TARGET_FILE:krc>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/emit_asm.cmake")
    set_tests_properties(krc_c_emit_hello_asm PROPERTIES PASS_REGULAR_EXPRESSION "CALL putchar")

    add_test(NAME krc_c_emit_mainentry_asm
        COMMAND ${CMAKE_COMMAND} "-DKRC=$<TARGET_FILE:krc>"
                "-DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/mainentry.c"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/emit_asm.cmake")
    set_tests_properties(krc_c_emit_mainentry_asm PROPERTIES PASS_REGULAR_EXPRESSION "CALL printf")

    add_test(NAME krc_c_emit_conflict
        COMMAND $<TARGET_FILE:krc> -S -c
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c"
                -o "${KRC_TEST_OUTPUT_DIR}/emit_conflict.out")
    set_tests_properties(krc_c_emit_conflict PROPERTIES WILL_FAIL TRUE)

    add_test(NAME krc_c_emit_hello_asm_file
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c
                -DOUT=${KRC_TEST_OUTPUT_DIR}/hello_emit.s
                "-DEXPECT=CALL putchar"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckAssemblyOutput.cmake)


    add_test(NAME krc_c_object
        COMMAND $<TARGET_FILE:krc> -c
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c"
                -o "${KRC_TEST_OUTPUT_DIR}/hello.kro")

    add_test(NAME krc_link_hello
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DMAP=${KRC_TEST_OUTPUT_DIR}/hello_linked.map
                "-DEXPECT_MAP=.text.main;_start;display_puts"
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/hello_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_puts
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/puts.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DMAP=${KRC_TEST_OUTPUT_DIR}/puts_linked.map
                "-DEXPECT_MAP=.text.puts;.text.rand"
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/puts_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # KR32 per-function text sections and section GC (task-128). KR32 codegen
    # emits one `.text.<function>` section per definition, so `--gc-sections`
    # drops an unreachable function inside a translation unit, and the linker
    # prunes its `.cpp_except` record with the section (the descriptor's
    # function-start relocation names a symbol in that section). GC stays
    # opt-in on KR32: every row here passes GC_SECTIONS explicitly, and no
    # recipe or debugger default changes. The map assertions pair each GC row
    # with a no-GC control elsewhere in this file: the no-GC link keeps the
    # named sections, the GC link must not name them.
    add_test(NAME krc_link_puts_gc
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/puts.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=ON
                -DMAP=${KRC_TEST_OUTPUT_DIR}/puts_gc_linked.map
                "-DEXPECT_MAP=.text.puts;main"
                -DREJECT_MAP=.text.rand
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/puts_gc_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_hello_gc
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=ON
                -DMAP=${KRC_TEST_OUTPUT_DIR}/hello_gc_linked.map
                "-DEXPECT_MAP=.text.main;_start"
                -DREJECT_MAP=display_puts
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/hello_gc_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_kr32_display_gc
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/guest_display_kr32.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=ON
                -DMAP=${KRC_TEST_OUTPUT_DIR}/guest_display_kr32_gc_linked.map
                "-DEXPECT_MAP=.text.display_puts;.text.main"
                -DREJECT_MAP=.text.rand
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/guest_display_kr32_gc_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # One translation unit with a reachable main and an unreachable function.
    # The GC link drops `.text.unused_library_function` and its descriptor; the
    # no-GC control keeps both sections and symbols.
    add_test(NAME krc_link_kr32_gc_function_drop
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_function.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DLEVEL=-O0
                -DGC_SECTIONS=ON
                -DMAP=${KRC_TEST_OUTPUT_DIR}/kr32_gc_function_drop.map
                "-DEXPECT_MAP=.text.main;main"
                -DREJECT_MAP=unused_library_function
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_gc_function_drop_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_kr32_nogc_function_drop
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_function.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DLEVEL=-O0
                -DGC_SECTIONS=OFF
                -DMAP=${KRC_TEST_OUTPUT_DIR}/kr32_nogc_function_drop.map
                "-DEXPECT_MAP=.text.unused_library_function;unused_library_function"
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_nogc_function_drop_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # The C++ inline operator+ (`_op_add`) carries a `.cpp_except` descriptor
    # but is unreachable. Under GC its `.text._op_add` section and descriptor
    # record go together; the no-GC control keeps both. A link that kept the
    # record would fail with `symbol '_op_add' is defined but has no address`.
    add_test(NAME krc_link_kr32_gc_unused_descriptor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_descriptor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=ON
                -DMAP=${KRC_TEST_OUTPUT_DIR}/kr32_gc_unused_descriptor.map
                "-DEXPECT_MAP=.text.main;.text.strcmp"
                -DREJECT_MAP=_op_add
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_gc_unused_descriptor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_kr32_nogc_unused_descriptor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/gc_unused_descriptor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=OFF
                -DMAP=${KRC_TEST_OUTPUT_DIR}/kr32_nogc_unused_descriptor.map
                "-DEXPECT_MAP=.text._op_add;_op_add"
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_nogc_unused_descriptor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_lengths
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_lengths.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_lengths_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_long_long
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_long_long.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_long_long_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_longlong_arith
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/longlong_arith.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/longlong_arith_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # The KR32 control for the shared sub-word cast fixture: the same source
    # runs on all three machines, and this target's cast lowering is the model.
    add_test(NAME krc_link_narrow_cast_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/narrow_cast_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/narrow_cast_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bool_conversion_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_conversion_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bool_conversion_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_subword_compound_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/subword_compound_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/subword_compound_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bool_conversion_semantics_cpp
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_conversion_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bool_conversion_semantics_cpp_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_float_constant_assertions
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_constant_assertions.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/float_constant_assertions_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_float_constant_assertions_cpp
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_constant_assertions.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/float_constant_assertions_cpp_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_functional_cast_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/functional_cast.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/functional_cast_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bool_data_image
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_data_image.c
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_data_image_data.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bool_data_image_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # Batch 2 regression controls on KR32.
    add_test(NAME krc_link_containers_example_regression
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/containers_example_regression.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/containers_example_regression_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_virtual_double_return_regression
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_double_return_regression.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_double_return_regression_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_conditional_bitfield_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conditional_bitfield_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/conditional_bitfield_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_floating_increment_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/floating_increment_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/floating_increment_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_integer_literal_runtime_typing
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/integer_literal_runtime_typing.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/integer_literal_runtime_typing_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_binary_typing_promotion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/binary_typing_promotion.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/binary_typing_promotion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_argument_type_expression_gaps
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/argument_type_expression_gaps.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/argument_type_expression_gaps_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_huge_integer_literals
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/huge_integer_literals.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/huge_integer_literals_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_wide_shift_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_shift_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/wide_shift_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_long_bitfield_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/long_bitfield_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/long_bitfield_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_wide_multiply_frame_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_multiply_frame_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/wide_multiply_frame_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_negative_zero_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/negative_zero_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/negative_zero_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_unsigned_shift_folding
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unsigned_shift_folding.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/unsigned_shift_folding_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_float_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_float_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_float_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_functional_cast_typedefs
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/functional_cast_typedefs.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/functional_cast_typedefs_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_address_constants
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/address_constants.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/address_constants_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bitfield_layout_initializer_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_layout_initializer_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bitfield_layout_initializer_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bitfield_method_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_method_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bitfield_method_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_narrow_global_layout_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/narrow_global_layout_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/narrow_global_layout_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nonfoldable_float_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nonfoldable_float_semantics.c
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nonfoldable_float_data.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nonfoldable_float_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_function_address_runtime_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/function_address_runtime_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/function_address_runtime_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_aggregate_global_initializer_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_semantics.c
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_data.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/aggregate_global_initializer_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_aggregate_global_initializer_semantics_cpp
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_semantics.cpp
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_global_initializer_data.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/aggregate_global_initializer_semantics_cpp_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_legacy_bitfield_layout_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_layout_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/legacy_bitfield_layout_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_legacy_bitfield_pointer_atomic_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_pointer_atomic_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/legacy_bitfield_pointer_atomic_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_wide_far_frame_carry
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/wide_far_frame_carry.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/wide_far_frame_carry_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_negative_zero_printf
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/negative_zero_printf.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/negative_zero_printf_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_float_ebg_negative_zero
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_ebg_negative_zero.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/float_ebg_negative_zero_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_pointer_identity_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_pointer_identity_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_pointer_identity_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_constexpr_class_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_class_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_constexpr_class_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_member_pointer_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_member_pointer_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_overload_constexpr_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_overload_constexpr_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_overload_constexpr_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_default_argument_shadow_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_default_argument_shadow_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_default_argument_shadow_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_constructor_default_argument_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constructor_default_argument_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_constructor_default_argument_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_braced_default_argument_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_braced_default_argument_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_braced_default_argument_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cross_tu_global_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_ctor/main.cpp
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_ctor/globals.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=ON
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cross_tu_global_ctor.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cross_tu_global_order
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/main.cpp
                "-DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_a.cpp;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_b.cpp;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_global_order/order_common.cpp"
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=ON
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cross_tu_global_order.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_member_pointer_residual_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_residual_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_member_pointer_residual_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_overload_free_address_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_overload_free_address_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_overload_free_address_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_catch_parameter_shadow_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_catch_parameter_shadow_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_catch_parameter_shadow_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_scalar_new_oom_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_scalar_new_oom_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_scalar_new_oom_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_overload_free_cross_tu
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cxx_overload_free_cross_tu/main.cpp
                "-DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cxx_overload_free_cross_tu/defs.cpp"
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_overload_free_cross_tu.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_dmi_explicit_initializer_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_dmi_explicit_initializer_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_dmi_explicit_initializer_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_dmi_pointer_bitfield_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_dmi_pointer_bitfield_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_dmi_pointer_bitfield_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_base_aggregate_initializer_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_base_aggregate_initializer_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_base_aggregate_initializer_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_base_aggregate_dmi_bitfield_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_base_aggregate_dmi_bitfield_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_base_aggregate_dmi_bitfield_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_new_array_value_init_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_new_array_value_init_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_new_array_value_init_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_runtime_new_array_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_runtime_new_array_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_runtime_new_array_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_array_record_cleanup_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/array_record_cleanup_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/array_record_cleanup_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_legacy_bitfield_large_frame_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/legacy_bitfield_large_frame_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/legacy_bitfield_large_frame_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_integer_large
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_integer_large.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_integer_large_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_printf_integer_parity
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_integer_parity.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_integer_parity_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_spilled_pointer_store_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/spilled_pointer_store_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/spilled_pointer_store_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_link_printf_zero_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_zero_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_zero_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_conversion_operator_debug
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conversion_operator_debug.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/conversion_operator_debug_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_record_aggregate_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_aggregate_semantics.c
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_aggregate_data.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_record_aggregate_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_record_brace_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_brace_semantics.cpp
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_record_brace_data.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_record_brace_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_return_count
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_return_count.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_return_count_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_constexpr_array_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_array_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_constexpr_array_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_constexpr_default_argument_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_constexpr_default_argument_semantics.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_constexpr_default_argument_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_member_pointer_extensions
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_member_pointer_extensions.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_member_pointer_extensions_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_array_record_lifetime_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/array_record_lifetime_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/array_record_lifetime_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_array_lifetime_guard_order_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_array_lifetime_guard_order_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_array_lifetime_guard_order_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_cxx_nested_record_array_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_nested_record_array_semantics.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_nested_record_array_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)


    add_test(NAME krc_link_unary_subword_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_subword_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/unary_subword_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bitfield_compound_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_compound_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bitfield_compound_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bitfield_unary_inc_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield_unary_inc_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bitfield_unary_inc_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_float_compound_semantics
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_compound_semantics.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/float_compound_semantics_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # Task-177 Sema unary-promotion fixtures need only crt0, not libc.
    add_test(NAME krc_link_unary_promotion_constants
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_promotion_constants.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/unary_promotion_constants_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_unary_promotion_arguments
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_promotion_arguments.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/unary_promotion_arguments_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # The cross-block CSE shape at both optimiser levels.
    add_test(NAME krc_compile_kr32_cross_block_cse_o1
        COMMAND $<TARGET_FILE:krc> -c --target=kr32 -O1
                --sysroot ${KRC_STAGE_SYSROOT}
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cross_block_cse.c"
                -o "${KRC_TEST_OUTPUT_DIR}/krc_compile_kr32_cross_block_cse_o1.kro")
    add_test(NAME krc_compile_kr32_cross_block_cse_o2
        COMMAND $<TARGET_FILE:krc> -c --target=kr32 -O2
                --sysroot ${KRC_STAGE_SYSROOT}
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cross_block_cse.c"
                -o "${KRC_TEST_OUTPUT_DIR}/krc_compile_kr32_cross_block_cse_o2.kro")

    # P1-0: the rebuilt kr32os kernel walked a table index past its bound at -O1
    # and faulted. This is the smallest program with that shape -- a static array of
    # records, a bound, and a field test that never ends the loop -- run at both
    # levels, because the defect only appears when the optimiser is on.
    # The same shape with the write and the read of the stored field, which is
    # where the -O1 allocator defect appeared: the address of table[index] was
    # computed as table + table*48 because the result shared a register with the
    # index it reads. Both levels must agree.
    foreach(spawn_level IN ITEMS o0 o1)
        if(spawn_level STREQUAL "o1")
            set(spawn_flag "-O1")
        else()
            set(spawn_flag "-O0")
        endif()
        add_test(NAME krc_link_table_spawn_${spawn_level}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/table_spawn.c
                    -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                    -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                    -DLEVEL=${spawn_flag}
                    -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/table_spawn_${spawn_level}_linked.kr32
                    -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
        if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
            krc_executed_rows_begin()
            add_test(NAME krc_run_table_spawn_${spawn_level}
                COMMAND ${CMAKE_COMMAND}
                        -DVM=${KRC_KR32_VM}
                        -DIMAGE=${KRC_TEST_OUTPUT_DIR}/table_spawn_${spawn_level}_linked.kr32
                        -DEXPECT_EXIT=0
                        -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
            set_tests_properties(krc_run_table_spawn_${spawn_level} PROPERTIES
                DEPENDS krc_link_table_spawn_${spawn_level})
            krc_executed_rows_end(KR32)
        endif()
    endforeach()
    foreach(table_level IN ITEMS o0 o1)
        set(table_flag " ")
        if(table_level STREQUAL "o1")
            set(table_flag "-O1")
        else()
            set(table_flag "-O0")
        endif()
        add_test(NAME krc_link_table_bound_${table_level}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/table_bound.c
                    -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                    -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                    -DLEVEL=${table_flag}
                    -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/table_bound_${table_level}_linked.kr32
                    -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
        if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
            krc_executed_rows_begin()
            add_test(NAME krc_run_table_bound_${table_level}
                COMMAND ${CMAKE_COMMAND}
                        -DVM=${KRC_KR32_VM}
                        -DIMAGE=${KRC_TEST_OUTPUT_DIR}/table_bound_${table_level}_linked.kr32
                        -DEXPECT_EXIT=0
                        -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
            set_tests_properties(krc_run_table_bound_${table_level} PROPERTIES
                DEPENDS krc_link_table_bound_${table_level})
            krc_executed_rows_end(KR32)
        endif()
    endforeach()
    # Executed checks, registered only when a VM was configured for this
    # machine. A link-only test cannot see a wrong result in generated code.
    # Every executed test must go inside this block, above its
    # endif: a run test registered outside it runs on a host with no VM.
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        foreach(run_fixture longlong_arith longlong_conditional)
            add_test(NAME krc_run_${run_fixture}
                COMMAND ${CMAKE_COMMAND}
                        -DVM=${KRC_KR32_VM}
                        -DIMAGE=${KRC_TEST_OUTPUT_DIR}/${run_fixture}_linked.kr32
                        -DEXPECT_EXIT=0
                        -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
            set_tests_properties(krc_run_${run_fixture} PROPERTIES
                DEPENDS krc_link_${run_fixture})
        endforeach()

        # The KR32 control for the shared sub-word cast fixture. Its output is
        # stdout, so the two printed lines are matched against the flattened
        # run log.
        add_test(NAME krc_run_narrow_cast_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/narrow_cast_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=a=255 b=0 c=1.*promote sc=-1 uc=255 ss=-1 us=65535 bool=1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_narrow_cast_semantics PROPERTIES
            DEPENDS krc_link_narrow_cast_semantics)

        add_test(NAME krc_run_bool_conversion_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/bool_conversion_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=boolvals 1 0 1 1 1.*boolpromote 1 1 1 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_bool_conversion_semantics PROPERTIES
            DEPENDS krc_link_bool_conversion_semantics)

        add_test(NAME krc_run_subword_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/subword_compound_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=compound ok"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_subword_compound_semantics PROPERTIES
            DEPENDS krc_link_subword_compound_semantics)

        add_test(NAME krc_run_bool_conversion_semantics_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/bool_conversion_semantics_cpp_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=cppbool 1 0 1 1 1.*cppboolpromote 1 1 1 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_bool_conversion_semantics_cpp PROPERTIES
            DEPENDS krc_link_bool_conversion_semantics_cpp)

        add_test(NAME krc_run_float_constant_assertions
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/float_constant_assertions_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_float_constant_assertions PROPERTIES
            DEPENDS krc_link_float_constant_assertions)
        add_test(NAME krc_run_float_constant_assertions_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/float_constant_assertions_cpp_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_float_constant_assertions_cpp PROPERTIES
            DEPENDS krc_link_float_constant_assertions_cpp)
        add_test(NAME krc_run_functional_cast_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/functional_cast_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_functional_cast_semantics PROPERTIES
            DEPENDS krc_link_functional_cast_semantics)

        add_test(NAME krc_run_bool_data_image
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/bool_data_image_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=boolimage ok"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_bool_data_image PROPERTIES
            DEPENDS krc_link_bool_data_image)

        add_test(NAME krc_run_containers_example_regression
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/containers_example_regression_linked.kr32
                    -DEXPECT_EXIT=42
                    "-DEXPECT_OUTPUT=kr216 ready: 4 values, last=9"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_containers_example_regression PROPERTIES
            DEPENDS krc_link_containers_example_regression)
        add_test(NAME krc_run_virtual_double_return_regression
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/virtual_double_return_regression_linked.kr32
                    -DEXPECT_EXIT=42
                    "-DEXPECT_OUTPUT=area_x100=625"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_virtual_double_return_regression PROPERTIES
            DEPENDS krc_link_virtual_double_return_regression)

        add_test(NAME krc_run_conditional_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/conditional_bitfield_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=condbit -3 -2 4 0 -2 1 -3"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_conditional_bitfield_semantics PROPERTIES
            DEPENDS krc_link_conditional_bitfield_semantics)
        add_test(NAME krc_run_floating_increment_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/floating_increment_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=floatinc 3 7 7"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_floating_increment_semantics PROPERTIES
            DEPENDS krc_link_floating_increment_semantics)
        add_test(NAME krc_run_integer_literal_runtime_typing
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/integer_literal_runtime_typing_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=lit 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_integer_literal_runtime_typing PROPERTIES
            DEPENDS krc_link_integer_literal_runtime_typing)

        add_test(NAME krc_run_binary_typing_promotion
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/binary_typing_promotion_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_binary_typing_promotion PROPERTIES
            DEPENDS krc_link_binary_typing_promotion)
        add_test(NAME krc_run_argument_type_expression_gaps
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/argument_type_expression_gaps_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_argument_type_expression_gaps PROPERTIES
            DEPENDS krc_link_argument_type_expression_gaps)
        add_test(NAME krc_run_huge_integer_literals
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/huge_integer_literals_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_huge_integer_literals PROPERTIES
            DEPENDS krc_link_huge_integer_literals)

        add_test(NAME krc_run_wide_shift_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/wide_shift_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=shift 133621204 -62038417 32622"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_wide_shift_semantics PROPERTIES
            DEPENDS krc_link_wide_shift_semantics)

        add_test(NAME krc_run_long_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/long_bitfield_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=lb 5 2 2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_long_bitfield_semantics PROPERTIES
            DEPENDS krc_link_long_bitfield_semantics)

        add_test(NAME krc_run_wide_multiply_frame_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/wide_multiply_frame_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=mul 239313645 239313645 -26505"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_wide_multiply_frame_semantics PROPERTIES
            DEPENDS krc_link_wide_multiply_frame_semantics)

        add_test(NAME krc_run_negative_zero_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/negative_zero_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=nzb 1 1 1 1 1 0 0 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)

        add_test(NAME krc_run_unsigned_shift_folding
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/unsigned_shift_folding_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)

        add_test(NAME krc_run_constexpr_float_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/constexpr_float_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_constexpr_float_semantics PROPERTIES
            DEPENDS krc_link_constexpr_float_semantics)

        add_test(NAME krc_run_functional_cast_typedefs
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/functional_cast_typedefs_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_functional_cast_typedefs PROPERTIES
            DEPENDS krc_link_functional_cast_typedefs)

        add_test(NAME krc_run_address_constants
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/address_constants_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)

        add_test(NAME krc_run_bitfield_layout_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/bitfield_layout_initializer_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=bfl 42 6 77 22 7 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_bitfield_layout_initializer_semantics PROPERTIES
            DEPENDS krc_link_bitfield_layout_initializer_semantics)

        add_test(NAME krc_run_bitfield_method_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/bitfield_method_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=bfm 64 6 12 2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_bitfield_method_semantics PROPERTIES
            DEPENDS krc_link_bitfield_method_semantics)

        add_test(NAME krc_run_narrow_global_layout_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/narrow_global_layout_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=narrow 90 107 1 2 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_narrow_global_layout_semantics PROPERTIES
            DEPENDS krc_link_narrow_global_layout_semantics)

        add_test(NAME krc_run_nonfoldable_float_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/nonfoldable_float_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=fexpr 1 1 2 5 1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)

        add_test(NAME krc_run_function_address_runtime_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/function_address_runtime_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=fnaddr 2 3 2 13 1 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_function_address_runtime_semantics PROPERTIES
            DEPENDS krc_link_function_address_runtime_semantics)
        add_test(NAME krc_run_aggregate_global_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/aggregate_global_initializer_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_aggregate_global_initializer_semantics PROPERTIES
            DEPENDS krc_link_aggregate_global_initializer_semantics)

        add_test(NAME krc_run_aggregate_global_initializer_semantics_cpp
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/aggregate_global_initializer_semantics_cpp_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_aggregate_global_initializer_semantics_cpp PROPERTIES
            DEPENDS krc_link_aggregate_global_initializer_semantics_cpp)

        add_test(NAME krc_run_legacy_bitfield_layout_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/legacy_bitfield_layout_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=legacy bitfield"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_legacy_bitfield_layout_semantics PROPERTIES
            DEPENDS krc_link_legacy_bitfield_layout_semantics)

        add_test(NAME krc_run_legacy_bitfield_pointer_atomic_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/legacy_bitfield_pointer_atomic_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=legacy bitfield c"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_legacy_bitfield_pointer_atomic_semantics PROPERTIES
            DEPENDS krc_link_legacy_bitfield_pointer_atomic_semantics)

        add_test(NAME krc_run_wide_far_frame_carry
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/wide_far_frame_carry_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_wide_far_frame_carry PROPERTIES
            DEPENDS krc_link_wide_far_frame_carry)

        add_test(NAME krc_run_negative_zero_printf
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/negative_zero_printf_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=nzf=.*-0[.]000000.*nzw=.*-0[.]000000"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_negative_zero_printf PROPERTIES
            DEPENDS krc_link_negative_zero_printf)

        add_test(NAME krc_run_float_ebg_negative_zero
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/float_ebg_negative_zero_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=nze=.*-0[.]000000.*nzg=.*-0"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_float_ebg_negative_zero PROPERTIES
            DEPENDS krc_link_float_ebg_negative_zero)

        add_test(NAME krc_run_cxx_pointer_identity_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_pointer_identity_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_pointer_identity_semantics PROPERTIES
            DEPENDS krc_link_cxx_pointer_identity_semantics)

        add_test(NAME krc_run_cxx_constexpr_class_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_constexpr_class_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_constexpr_class_semantics PROPERTIES
            DEPENDS krc_link_cxx_constexpr_class_semantics)

        add_test(NAME krc_run_cxx_member_pointer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_member_pointer_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_member_pointer_semantics PROPERTIES
            DEPENDS krc_link_cxx_member_pointer_semantics)

        add_test(NAME krc_run_cxx_overload_constexpr_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_overload_constexpr_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_overload_constexpr_semantics PROPERTIES
            DEPENDS krc_link_cxx_overload_constexpr_semantics)

        add_test(NAME krc_run_cxx_default_argument_shadow_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_default_argument_shadow_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_default_argument_shadow_semantics PROPERTIES
            DEPENDS krc_link_cxx_default_argument_shadow_semantics)

        add_test(NAME krc_run_cxx_constructor_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_constructor_default_argument_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_constructor_default_argument_semantics PROPERTIES
            DEPENDS krc_link_cxx_constructor_default_argument_semantics)

        add_test(NAME krc_run_cxx_braced_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_braced_default_argument_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_braced_default_argument_semantics PROPERTIES
            DEPENDS krc_link_cxx_braced_default_argument_semantics)

        add_test(NAME krc_run_cross_tu_global_ctor
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cross_tu_global_ctor.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cross_tu_global_ctor PROPERTIES
            DEPENDS krc_link_cross_tu_global_ctor)

        add_test(NAME krc_run_cross_tu_global_order
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cross_tu_global_order.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cross_tu_global_order PROPERTIES
            DEPENDS krc_link_cross_tu_global_order)

        add_test(NAME krc_run_cxx_member_pointer_residual_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_member_pointer_residual_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_member_pointer_residual_semantics PROPERTIES
            DEPENDS krc_link_cxx_member_pointer_residual_semantics)

        add_test(NAME krc_run_cxx_overload_free_address_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_overload_free_address_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_overload_free_address_semantics PROPERTIES
            DEPENDS krc_link_cxx_overload_free_address_semantics)

        add_test(NAME krc_run_cxx_catch_parameter_shadow_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_catch_parameter_shadow_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_catch_parameter_shadow_semantics PROPERTIES
            DEPENDS krc_link_cxx_catch_parameter_shadow_semantics)

        add_test(NAME krc_run_cxx_scalar_new_oom_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_scalar_new_oom_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_scalar_new_oom_semantics PROPERTIES
            DEPENDS krc_link_cxx_scalar_new_oom_semantics)

        add_test(NAME krc_run_cxx_overload_free_cross_tu
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_overload_free_cross_tu.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_overload_free_cross_tu PROPERTIES
            DEPENDS krc_link_cxx_overload_free_cross_tu)

        add_test(NAME krc_run_cxx_dmi_explicit_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_dmi_explicit_initializer_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_dmi_explicit_initializer_semantics PROPERTIES
            DEPENDS krc_link_cxx_dmi_explicit_initializer_semantics)

        add_test(NAME krc_run_cxx_dmi_pointer_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_dmi_pointer_bitfield_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_dmi_pointer_bitfield_semantics PROPERTIES
            DEPENDS krc_link_cxx_dmi_pointer_bitfield_semantics)

        add_test(NAME krc_run_cxx_base_aggregate_initializer_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_base_aggregate_initializer_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_base_aggregate_initializer_semantics PROPERTIES
            DEPENDS krc_link_cxx_base_aggregate_initializer_semantics)

        add_test(NAME krc_run_cxx_base_aggregate_dmi_bitfield_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_base_aggregate_dmi_bitfield_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_base_aggregate_dmi_bitfield_semantics PROPERTIES
            DEPENDS krc_link_cxx_base_aggregate_dmi_bitfield_semantics)

        add_test(NAME krc_run_cxx_new_array_value_init_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_new_array_value_init_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_new_array_value_init_semantics PROPERTIES
            DEPENDS krc_link_cxx_new_array_value_init_semantics)

        add_test(NAME krc_run_cxx_runtime_new_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_runtime_new_array_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_runtime_new_array_semantics PROPERTIES
            DEPENDS krc_link_cxx_runtime_new_array_semantics)
        add_test(NAME krc_run_array_record_cleanup_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/array_record_cleanup_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=arr 2 4 6"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_array_record_cleanup_semantics PROPERTIES
            DEPENDS krc_link_array_record_cleanup_semantics)

        add_test(NAME krc_run_legacy_bitfield_large_frame_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/legacy_bitfield_large_frame_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=dbg align 7 99 5"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_legacy_bitfield_large_frame_semantics PROPERTIES
            DEPENDS krc_link_legacy_bitfield_large_frame_semantics)

        add_test(NAME krc_run_local_array_destructor
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/local_array_destructor_linked.kr32
                    -DEXPECT_EXIT=2
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_local_array_destructor PROPERTIES
            DEPENDS krc_link_local_array_destructor)

        add_test(NAME krc_run_early_return_array
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/early_return_array_linked.kr32
                    -DEXPECT_EXIT=2
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_early_return_array PROPERTIES
            DEPENDS krc_link_early_return_array)

        add_test(NAME krc_run_printf_integer_large
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/printf_integer_large_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=zero=.*widthstar="
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_printf_integer_large PROPERTIES
            DEPENDS krc_link_printf_integer_large)
        add_test(NAME krc_run_printf_integer_parity
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/printf_integer_parity_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=zero=.*widthstar="
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_printf_integer_parity PROPERTIES
            DEPENDS krc_link_printf_integer_parity)

        add_test(NAME krc_run_spilled_pointer_store_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/spilled_pointer_store_semantics_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_spilled_pointer_store_semantics PROPERTIES
            DEPENDS krc_link_spilled_pointer_store_semantics)
        add_test(NAME krc_run_printf_zero_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/printf_zero_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=0"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_printf_zero_semantics PROPERTIES
            DEPENDS krc_link_printf_zero_semantics)

        add_test(NAME krc_run_conversion_operator_debug
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/conversion_operator_debug_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_conversion_operator_debug PROPERTIES
            DEPENDS krc_link_conversion_operator_debug)

        add_test(NAME krc_run_global_record_aggregate_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/global_record_aggregate_semantics_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_global_record_aggregate_semantics PROPERTIES
            DEPENDS krc_link_global_record_aggregate_semantics)

        add_test(NAME krc_run_global_record_brace_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/global_record_brace_semantics_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_global_record_brace_semantics PROPERTIES
            DEPENDS krc_link_global_record_brace_semantics)

        add_test(NAME krc_run_printf_return_count
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/printf_return_count_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=d=-42 u=65535 x=ff o=10 c=z s=ok f=1[.]5.*l=-2147483648,4294967295,ffffffff"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_printf_return_count PROPERTIES
            DEPENDS krc_link_printf_return_count)

        add_test(NAME krc_run_cxx_constexpr_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_constexpr_array_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_constexpr_array_semantics PROPERTIES
            DEPENDS krc_link_cxx_constexpr_array_semantics)

        add_test(NAME krc_run_cxx_constexpr_default_argument_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_constexpr_default_argument_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_constexpr_default_argument_semantics PROPERTIES
            DEPENDS krc_link_cxx_constexpr_default_argument_semantics)

        add_test(NAME krc_run_cxx_member_pointer_extensions
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_member_pointer_extensions_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_member_pointer_extensions PROPERTIES
            DEPENDS krc_link_cxx_member_pointer_extensions)

        add_test(NAME krc_run_array_record_lifetime_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/array_record_lifetime_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=static 54.*global 54"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_array_record_lifetime_semantics PROPERTIES
            DEPENDS krc_link_array_record_lifetime_semantics)

        add_test(NAME krc_run_cxx_array_lifetime_guard_order_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_array_lifetime_guard_order_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=C1 C2 C3 C4 C5.*C6 C7 C8 C9 D9 D8 D7 D6.*C10 C11 C12 C13.*A4 A3 A2 A1 D13 D12 D11 D10 D5 D4 D3 D2 D1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_array_lifetime_guard_order_semantics PROPERTIES
            DEPENDS krc_link_cxx_array_lifetime_guard_order_semantics)

        add_test(NAME krc_run_cxx_nested_record_array_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_nested_record_array_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=nested 70 78"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cxx_nested_record_array_semantics PROPERTIES
            DEPENDS krc_link_cxx_nested_record_array_semantics)


        set_tests_properties(krc_run_nonfoldable_float_semantics PROPERTIES
            DEPENDS krc_link_nonfoldable_float_semantics)
        set_tests_properties(krc_run_address_constants PROPERTIES
            DEPENDS krc_link_address_constants)
        set_tests_properties(krc_run_unsigned_shift_folding PROPERTIES
            DEPENDS krc_link_unsigned_shift_folding)
        set_tests_properties(krc_run_negative_zero_semantics PROPERTIES
            DEPENDS krc_link_negative_zero_semantics)

        add_test(NAME krc_run_unary_subword_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/unary_subword_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=unary -1 -129 -128 128 127 -1"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_unary_subword_semantics PROPERTIES
            DEPENDS krc_link_unary_subword_semantics)

        add_test(NAME krc_run_bitfield_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/bitfield_compound_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=bitfield 5 -1 12 3 -2"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_bitfield_compound_semantics PROPERTIES
            DEPENDS krc_link_bitfield_compound_semantics)

        add_test(NAME krc_run_bitfield_unary_inc_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/bitfield_unary_inc_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=bitunary -6 -5 4 5 3 5"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_bitfield_unary_inc_semantics PROPERTIES
            DEPENDS krc_link_bitfield_unary_inc_semantics)

        add_test(NAME krc_run_float_compound_semantics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/float_compound_semantics_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=floatcompound 2 2 3"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_float_compound_semantics PROPERTIES
            DEPENDS krc_link_float_compound_semantics)

        add_test(NAME krc_run_unary_promotion_constants
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/unary_promotion_constants_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_unary_promotion_constants PROPERTIES
            DEPENDS krc_link_unary_promotion_constants)

        add_test(NAME krc_run_unary_promotion_arguments
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/unary_promotion_arguments_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_unary_promotion_arguments PROPERTIES
            DEPENDS krc_link_unary_promotion_arguments)

        # The weak crt0 default and libc's strong `__krc_run_atexit` under GC:
        # the handler runs and calls exit(7). A wrong choice exits 0.
        add_test(NAME krc_run_atexit_gc
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/atexit_gc_linked.kr32
                    -DEXPECT_EXIT=7
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_atexit_gc PROPERTIES
            DEPENDS krc_link_atexit_gc)

        # The no-GC control for the atexit row: the handler still runs and
        # exits 7, so the GC row's result is the same program, not a different
        # one. The same pairing covers puts, hello and the display fixture.
        add_test(NAME krc_run_atexit
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/atexit_linked.kr32
                    -DEXPECT_EXIT=7
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_atexit PROPERTIES
            DEPENDS krc_link_atexit)

        add_test(NAME krc_run_puts
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/puts_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=hello from puts"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_puts PROPERTIES
            DEPENDS krc_link_puts)

        add_test(NAME krc_run_puts_gc
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/puts_gc_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=hello from puts"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_puts_gc PROPERTIES
            DEPENDS krc_link_puts_gc)

        add_test(NAME krc_run_hello
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/hello_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=Hello, KR32!"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_hello PROPERTIES
            DEPENDS krc_link_hello)

        add_test(NAME krc_run_hello_gc
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/hello_gc_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=Hello, KR32!"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_hello_gc PROPERTIES
            DEPENDS krc_link_hello_gc)

        add_test(NAME krc_run_kr32_display_gc
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/guest_display_kr32_gc_linked.kr32
                    -DEXPECT_EXIT=0
                    -DEXPECT_OUTPUT=kr32 display ok
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_kr32_display_gc PROPERTIES
            DEPENDS krc_link_kr32_display_gc)

        # Per-function sections inside one translation unit: GC keeps main and
        # drops the unreachable function; the no-GC control keeps both. Both
        # images exit 42, and the KDBG dump proves the collected function's
        # V/W records went with its section while main's local stays.
        add_test(NAME krc_run_kr32_gc_function_drop
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_gc_function_drop_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_kr32_gc_function_drop PROPERTIES
            DEPENDS krc_link_kr32_gc_function_drop)

        add_test(NAME krc_run_kr32_nogc_function_drop
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_nogc_function_drop_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_kr32_nogc_function_drop PROPERTIES
            DEPENDS krc_link_kr32_nogc_function_drop)

        add_test(NAME krc_dump_kr32_gc_function_drop
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/kr32_gc_function_drop_linked.kr32)
        set_tests_properties(krc_dump_kr32_gc_function_drop PROPERTIES
            DEPENDS krc_run_kr32_gc_function_drop
            PASS_REGULAR_EXPRESSION "variable main.visible"
            FAIL_REGULAR_EXPRESSION "unused_library_function")

        add_test(NAME krc_dump_kr32_nogc_function_drop
            COMMAND $<TARGET_FILE:krc> --dump-symbols
                    ${KRC_TEST_OUTPUT_DIR}/kr32_nogc_function_drop_linked.kr32)
        set_tests_properties(krc_dump_kr32_nogc_function_drop PROPERTIES
            DEPENDS krc_run_kr32_nogc_function_drop
            PASS_REGULAR_EXPRESSION "variable unused_library_function.hidden")

        # The C++ unused-operator row runs too: a descriptor pruned with its
        # function still leaves the program's strcmp path returning 42.
        add_test(NAME krc_run_kr32_gc_unused_descriptor
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_gc_unused_descriptor_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_kr32_gc_unused_descriptor PROPERTIES
            DEPENDS krc_link_kr32_gc_unused_descriptor)

        add_test(NAME krc_run_kr32_nogc_unused_descriptor
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_nogc_unused_descriptor_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_kr32_nogc_unused_descriptor PROPERTIES
            DEPENDS krc_link_kr32_nogc_unused_descriptor)

        # The 64-bit conversion path: a wrong value still exits 0, so the
        # expected output is part of the check.
        add_test(NAME krc_run_printf_long_long
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/printf_long_long_linked.kr32
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=-123 456 1c8"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_printf_long_long PROPERTIES
            DEPENDS krc_link_printf_long_long)

        add_test(NAME krc_run_const_member_read
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/const_member_read_linked.kr32
                    -DEXPECT_EXIT=7
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_const_member_read PROPERTIES
            DEPENDS krc_link_const_member_read)

        add_test(NAME krc_run_const_mutable_member
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/const_mutable_member_linked.kr32
                    -DEXPECT_EXIT=5
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_const_mutable_member PROPERTIES
            DEPENDS krc_link_const_mutable_member)

        add_test(NAME krc_run_inherit_member_arith
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/inherit_member_arith_linked.kr32
                    -DEXPECT_EXIT=9
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_inherit_member_arith PROPERTIES
            DEPENDS krc_link_inherit_member_arith)

        add_test(NAME krc_run_heap_above_code
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/heap_above_code_linked.kr32
                    -DEXPECT_EXIT=7
                    -DMAX_STEPS=80000000
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_heap_above_code PROPERTIES
            DEPENDS krc_link_heap_above_code)

        add_test(NAME krc_run_logical_not_pointer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/logical_not_pointer_linked.kr32
                    -DEXPECT_EXIT=1
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_logical_not_pointer PROPERTIES
            DEPENDS krc_link_logical_not_pointer)

        # A wrong tile result still links and exits 0 only if the fixture's
        # own checks pass; 42 is exact rather than arbitrary.
        add_test(NAME krc_run_matrix_intrinsics
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/matrix_intrinsics_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_matrix_intrinsics PROPERTIES
            DEPENDS krc_link_matrix_intrinsics)

        add_test(NAME krc_run_rtti
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/rtti_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_rtti PROPERTIES
            DEPENDS krc_link_rtti)

        add_test(NAME krc_run_typeinfo_members
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/typeinfo_members_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_typeinfo_members PROPERTIES
            DEPENDS krc_link_typeinfo_members)
        add_test(NAME krc_run_exceptions
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/exceptions_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_exceptions PROPERTIES
            DEPENDS krc_link_exceptions)

        add_test(NAME krc_run_exception_cleanup
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/exception_cleanup_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_exception_cleanup PROPERTIES
            DEPENDS krc_link_exception_cleanup)

add_test(NAME krc_run_catch_copy_terminate
    COMMAND ${CMAKE_COMMAND}
            -DVM=${KRC_KR32_VM}
            -DIMAGE=${KRC_TEST_OUTPUT_DIR}/catch_copy_terminate_linked.kr32
            -DEXPECT_EXIT=134
            -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
set_tests_properties(krc_run_catch_copy_terminate PROPERTIES
    DEPENDS krc_link_catch_copy_terminate)

        # The ADR 0027 cleanup-pad base errata: 42 only if an outer object is
        # still alive inside the handler and a by-value handler parameter
        # survives a nested try.
        add_test(NAME krc_run_exception_cleanup_base
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/exception_cleanup_base_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_exception_cleanup_base PROPERTIES
            DEPENDS krc_link_exception_cleanup_base)

        # Minimal implicit noexcept (ADR 0068): both programs must terminate
        # with 134, not return the catch-all's value.
        add_test(NAME krc_run_noexcept_destructor_terminate
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/noexcept_destructor_terminate_linked.kr32
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_noexcept_destructor_terminate PROPERTIES
            DEPENDS krc_link_noexcept_destructor_terminate)
        add_test(NAME krc_run_noexcept_copy_terminate
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/noexcept_copy_terminate_linked.kr32
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_noexcept_copy_terminate PROPERTIES
            DEPENDS krc_link_noexcept_copy_terminate)

        # The virtual-destructor slot and the lambda body reached through its
        # function pointer both terminate with 134 (ADR 0068 amendment).
        add_test(NAME krc_run_noexcept_virtual_destructor_terminate
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/noexcept_virtual_destructor_terminate_linked.kr32
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_noexcept_virtual_destructor_terminate PROPERTIES
            DEPENDS krc_link_noexcept_virtual_destructor_terminate)
        add_test(NAME krc_run_noexcept_function_pointer_terminate
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/noexcept_function_pointer_terminate_linked.kr32
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_noexcept_function_pointer_terminate PROPERTIES
            DEPENDS krc_link_noexcept_function_pointer_terminate)

        # A statically known `noexcept` target terminates; the documented
        # not-enforced cases are caught rather than terminated.
        add_test(NAME krc_run_function_pointer_noexcept_terminate
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/function_pointer_noexcept_terminate_linked.kr32
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_function_pointer_noexcept_terminate PROPERTIES
            DEPENDS krc_link_function_pointer_noexcept_terminate)
        # A constant file-scope function pointer is a statically known target:
        # the `noexcept` call through it terminates.
        add_test(NAME krc_run_function_pointer_global_terminate
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/function_pointer_global_terminate_linked.kr32
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_function_pointer_global_terminate PROPERTIES
            DEPENDS krc_link_function_pointer_global_terminate)
        add_test(NAME krc_run_function_pointer_not_enforced
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/function_pointer_not_enforced_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_function_pointer_not_enforced PROPERTIES
            DEPENDS krc_link_function_pointer_not_enforced)

        # A declared `noexcept` pointer type terminates; `noexcept(false)` and
        # unannotated pointer types keep propagating (ADR 0068 amendment).
        add_test(NAME krc_run_function_pointer_type_noexcept_terminate
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/function_pointer_type_noexcept_terminate_linked.kr32
                    -DEXPECT_EXIT=134
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_function_pointer_type_noexcept_terminate PROPERTIES
            DEPENDS krc_link_function_pointer_type_noexcept_terminate)
        add_test(NAME krc_run_function_pointer_type_not_enforced
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/function_pointer_type_not_enforced_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_function_pointer_type_not_enforced PROPERTIES
            DEPENDS krc_link_function_pointer_type_not_enforced)

        # The plain indirect paths: a virtual delete runs the derived destructor
        # and a lambda called through its function pointer returns the body's
        # value. 42 only if both hold.
        add_test(NAME krc_run_virtual_destructor_delete
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/virtual_destructor_delete_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_virtual_destructor_delete PROPERTIES
            DEPENDS krc_link_virtual_destructor_delete)
        add_test(NAME krc_run_lambda_function_pointer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/lambda_function_pointer_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_lambda_function_pointer PROPERTIES
            DEPENDS krc_link_lambda_function_pointer)

        # Copy-assignment selection: 42 only if every user operator ran exactly
        # once through its own scenario.
        add_test(NAME krc_run_copy_assignment_selection
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/copy_assignment_selection_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_copy_assignment_selection PROPERTIES
            DEPENDS krc_link_copy_assignment_selection)

        # Copy versus move assignment selection and element-wise array assignment.
        add_test(NAME krc_run_move_assignment
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/move_assignment_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_move_assignment PROPERTIES
            DEPENDS krc_link_move_assignment)

        # Same-name member overloads: 42 only if every call selected the overload
        # its argument list and receiver constness name.
        add_test(NAME krc_run_member_overloads
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/member_overloads_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_member_overloads PROPERTIES
            DEPENDS krc_link_member_overloads)

        # A class-template instance's same-arity overloads: 42 only if both were
        # emitted and every call, inside or outside a member body, reached the
        # one its argument names.
        add_test(NAME krc_run_class_template_member_overloads
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/class_template_member_overloads_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_class_template_member_overloads PROPERTIES
            DEPENDS krc_link_class_template_member_overloads)

        # Overloaded binary and unary operators: 42 only if every expression
        # reached the overload its operand list names.
        add_test(NAME krc_run_overloaded_operator_members
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/overloaded_operator_members_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_overloaded_operator_members PROPERTIES
            DEPENDS krc_link_overloaded_operator_members)

        # Signature-keyed vtable slots: each virtual overload dispatches through
        # its own slot, and a hiding derived function does not take the inherited
        # base slot. 42 only if both hold.
        add_test(NAME krc_run_virtual_overloaded_members
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/virtual_overloaded_members_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_virtual_overloaded_members PROPERTIES
            DEPENDS krc_link_virtual_overloaded_members)
        add_test(NAME krc_run_virtual_member_hiding
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/virtual_member_hiding_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_virtual_member_hiding PROPERTIES
            DEPENDS krc_link_virtual_member_hiding)

        # `<string> = "text"`: 42 only if the const char* assignment runs and
        # assigns the literal's bytes.
        add_test(NAME krc_run_string_assignment
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/string_assignment_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_string_assignment PROPERTIES
            DEPENDS krc_link_string_assignment)

        # The member copy-initialiser: one copy constructor, both destructors.
        add_test(NAME krc_run_member_copy_initializer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/member_copy_initializer_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_member_copy_initializer PROPERTIES
            DEPENDS krc_link_member_copy_initializer)

        # The elided member-initialiser: one construction, zero copies.
        add_test(NAME krc_run_member_direct_initializer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/member_direct_initializer_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_member_direct_initializer PROPERTIES
            DEPENDS krc_link_member_direct_initializer)

        # A returned prvalue is elided into the member too: one construction,
        # zero copies, one destruction.
        add_test(NAME krc_run_member_call_initializer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/member_call_initializer_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_member_call_initializer PROPERTIES
            DEPENDS krc_link_member_call_initializer)

        # A file-scope copy initialiser: one copy construction, one default
        # construction for the source object.
        add_test(NAME krc_run_global_copy_initializer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/global_copy_initializer_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_global_copy_initializer PROPERTIES
            DEPENDS krc_link_global_copy_initializer)

        # A file-scope direct-initialisation with an argument runs the matching
        # constructor: the counters fail the row if the default one ran instead.
        add_test(NAME krc_run_global_value_initializer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/global_value_initializer_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_global_value_initializer PROPERTIES
            DEPENDS krc_link_global_value_initializer)

        # A floating-point global's value is in the object's data section: the
        # probe translation unit defines no `main`, so it never runs a global
        # initialiser and only the data can make the assertions pass.
        add_test(NAME krc_run_global_float_initializer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/global_float_initializer_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_global_float_initializer PROPERTIES
            DEPENDS krc_link_global_float_initializer)

        # The converted values are read from the data section of a translation
        # unit that never runs a global initialiser. Each bit of the exit status
        # is one conversion: floating to int/char/short/long, and integer to
        # double/float.
        add_test(NAME krc_run_global_scalar_conversion
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/global_scalar_conversion_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_global_scalar_conversion PROPERTIES
            DEPENDS krc_link_global_scalar_conversion)

        # ADR 0066 copy detection: 42 only if the caller copy, the nested copy,
        # the untouched source and the once-destroyed callee object all hold.
        add_test(NAME krc_run_copy_constructor_only
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/copy_constructor_only_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_copy_constructor_only PROPERTIES
            DEPENDS krc_link_copy_constructor_only)

        # The four goto-cleanup scenarios; 42 only if every destructor and the
        # catch ending happened at the right point.
        add_test(NAME krc_run_goto_cleanup
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/goto_cleanup_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_goto_cleanup PROPERTIES
            DEPENDS krc_link_goto_cleanup)

        # The labelled declaration parses, executes and keeps its value.
        add_test(NAME krc_run_label_declaration
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/label_declaration_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_label_declaration PROPERTIES
            DEPENDS krc_link_label_declaration)

        add_test(NAME krc_run_dynamic_cast_reference
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/dynamic_cast_reference_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_dynamic_cast_reference PROPERTIES
            DEPENDS krc_link_dynamic_cast_reference)

        add_test(NAME krc_run_aggregate_arguments
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/aggregate_arguments_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_aggregate_arguments PROPERTIES
            DEPENDS krc_link_aggregate_arguments)

        add_test(NAME krc_run_aggregate_values
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/aggregate_values_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_aggregate_values PROPERTIES
            DEPENDS krc_link_aggregate_values)

        add_test(NAME krc_run_destructor_scopes
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/destructor_scopes_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_destructor_scopes PROPERTIES
            DEPENDS krc_link_destructor_scopes)
        add_test(NAME krc_run_std_array
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/std_array_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_std_array PROPERTIES
            DEPENDS krc_link_std_array)
        add_test(NAME krc_run_logical_operators
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/logical_operators_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_logical_operators PROPERTIES
            DEPENDS krc_link_logical_operators)
        add_test(NAME krc_run_non_type_templates
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/non_type_templates_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_non_type_templates PROPERTIES
            DEPENDS krc_link_non_type_templates)
        add_test(NAME krc_run_dereference_operator
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/dereference_operator_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_dereference_operator PROPERTIES
            DEPENDS krc_link_dereference_operator)
        add_test(NAME krc_run_paren_initializer
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/paren_initializer_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_paren_initializer PROPERTIES
            DEPENDS krc_link_paren_initializer)
        add_test(NAME krc_run_this_subscript
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/this_subscript_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_this_subscript PROPERTIES
            DEPENDS krc_link_this_subscript)
        add_test(NAME krc_run_injected_class_name
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/injected_class_name_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_injected_class_name PROPERTIES
            DEPENDS krc_link_injected_class_name)
        add_test(NAME krc_run_class_templates
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/class_templates_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_class_templates PROPERTIES
            DEPENDS krc_link_class_templates)
        add_test(NAME krc_run_template_functions
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/template_functions_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_template_functions PROPERTIES
            DEPENDS krc_link_template_functions)
        foreach(global_init_level IN ITEMS o2 os)
            add_test(NAME krc_run_global_initializer_reference_${global_init_level}
                COMMAND ${CMAKE_COMMAND}
                        -DVM=${KRC_KR32_VM}
                        -DIMAGE=${KRC_TEST_OUTPUT_DIR}/global_initializer_reference_${global_init_level}_linked.kr32
                        -DEXPECT_EXIT=0
                        -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
            set_tests_properties(krc_run_global_initializer_reference_${global_init_level}
                PROPERTIES
                    DEPENDS krc_link_global_initializer_reference_${global_init_level})
        endforeach()
        add_test(NAME krc_run_thread_local_storage
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/thread_local_storage_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_thread_local_storage PROPERTIES
            DEPENDS krc_link_thread_local_storage)

        add_test(NAME krc_run_debug_names
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/debug_names_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_debug_names PROPERTIES
            DEPENDS krc_link_debug_names)
        krc_configure_fs_root(div_and_vsprintf)
        add_test(NAME krc_run_div_and_vsprintf
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/div_and_vsprintf_linked.kr32
                    -DFS_ROOT=${KRC_FS_ROOT}
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_div_and_vsprintf PROPERTIES
            DEPENDS krc_link_div_and_vsprintf)
        krc_configure_fs_root(div_and_vsprintf_o1_runtime)
        add_test(NAME krc_run_div_and_vsprintf_o1_runtime
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/div_and_vsprintf_o1_runtime.kr32
                    -DFS_ROOT=${KRC_FS_ROOT}
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_div_and_vsprintf_o1_runtime PROPERTIES
            DEPENDS krc_link_div_and_vsprintf_o1_runtime)
        add_test(NAME krc_run_unique_ptr
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/unique_ptr_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_unique_ptr PROPERTIES
            DEPENDS krc_link_unique_ptr)
        add_test(NAME krc_run_copy_and_move_constructors
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/copy_and_move_constructors_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_copy_and_move_constructors PROPERTIES
            DEPENDS krc_link_copy_and_move_constructors)
        add_test(NAME krc_run_rvalue_reference_binding
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/rvalue_reference_binding_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_rvalue_reference_binding PROPERTIES
            DEPENDS krc_link_rvalue_reference_binding)
        add_test(NAME krc_run_arrow_operator
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/arrow_operator_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_arrow_operator PROPERTIES
            DEPENDS krc_link_arrow_operator)
        add_test(NAME krc_run_side_effects_once
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/side_effects_once_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_side_effects_once PROPERTIES
            DEPENDS krc_link_side_effects_once)
        add_test(NAME krc_run_return_call_once
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/return_call_once_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_return_call_once PROPERTIES
            DEPENDS krc_link_return_call_once)
        add_test(NAME krc_run_typedef_tags
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/typedef_tags_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_typedef_tags PROPERTIES
            DEPENDS krc_link_typedef_tags)
        krc_executed_rows_end(KR32)
    endif()

    add_test(NAME krc_link_printf_width
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_width.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_width_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_string_width
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_string_width.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_string_width_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_integer_precision
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_integer_precision.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_integer_precision_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_star
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_star.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_star_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_strings
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_strings.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_strings_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_logical_truth
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/logical_truth.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/logical_truth_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_sort
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_sort.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_sort_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_args5
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/args5.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/args5_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_sprintf
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_sprintf.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_sprintf_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_snprintf
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_snprintf.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_snprintf_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_convert
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_convert.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_convert_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_func_name
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/func_name.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/func_name_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_func_name_method
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/func_name_method.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/func_name_method_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_string_concat
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/string_concat.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/string_concat_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_default_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/default_member.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/default_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_default_member_plain
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/default_member_plain.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/default_member_plain_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_default_member_polymorphic
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/default_member_polymorphic.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/default_member_polymorphic_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_tokenize
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_tokenize.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_tokenize_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_fileio
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_fileio.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DIO=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/fileio.s
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_fileio_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_strerror
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_strerror.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_strerror_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_strerror_r
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_strerror_r.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_strerror_r_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_locale
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_locale.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_locale_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_stdio
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_stdio.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_stdio_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_string_extra
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_string_extra.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_string_extra_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_memmem
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_memmem.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_memmem_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_pointer_compare
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/pointer_compare.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/pointer_compare_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_strings_case
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_strings_case.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_strings_case_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_strsep
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_strsep.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_strsep_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_sscanf
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_sscanf.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_sscanf_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_dprintf
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_dprintf.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_dprintf_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_getdelim
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_getdelim.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_getdelim_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_fdopen
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_fdopen.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_fdopen_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_fscanf
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_fscanf.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_fscanf_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_fputs
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_fputs.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_fputs_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_fpos
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_fpos.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_fpos_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_tmpfile
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_tmpfile.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_tmpfile_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_unistd
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_unistd.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_unistd_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_unistd_io
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_unistd_io.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_unistd_io_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_unistd_dup
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_unistd_dup.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_unistd_dup_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_assert
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_assert.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_assert_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_time
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_time.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_time_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_time_format
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_time_format.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_time_format_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_time_alias
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_time_alias.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_time_alias_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_time_zone
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_time_zone.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_time_zone_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_time_extra
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_time_extra.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_time_extra_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_stdlib_extra
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_stdlib_extra.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_stdlib_extra_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_ctype
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_ctype.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_ctype_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_math_minmax
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_math_minmax.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_math_minmax_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_character_escapes
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/character_escapes.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/character_escapes_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_character_hex_escape
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/character_hex_escape.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/character_hex_escape_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_extern_shared
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE1=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/extern_shared_use.c
                -DSOURCE2=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/extern_shared_def.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DIO=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/fileio.s
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/extern_shared_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntimeTwo.cmake)

    add_test(NAME krc_link_static_global
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE1=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_global_one.c
                -DSOURCE2=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_global_two.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DIO=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/fileio.s
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_global_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntimeTwo.cmake)

    add_test(NAME krc_link_extern_redeclare
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/extern_redeclare.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/extern_redeclare_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_string_array_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/string_array_init.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/string_array_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_string_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_string_array.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_string_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_struct_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_struct_init.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_struct_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_array_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_array_init.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_array_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_pointer_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_pointer_init.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_pointer_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_aggregate_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_aggregate_init.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_aggregate_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_compound_literal
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/compound_literal.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/compound_literal_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_math
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_math.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_math_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_conditional_types
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conditional_types.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/conditional_types_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_memory
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_memory.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_memory_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_template_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/template_call.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/template_call_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_default_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_default_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_default_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_default_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_default_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_default_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_with_args
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_with_args.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_with_args_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_member_default_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_default_ctor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_default_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_member_default_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_member_default_ctor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_member_default_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_member_default_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_member_default_ctor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_member_default_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_member_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_member_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_member_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_global_member_dtor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_member_dtor.cpp")
    set_tests_properties(krc_global_member_dtor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "global.member.dtor")

    add_test(NAME krc_link_local_member_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_member_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/local_member_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_local_member_dtor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_member_dtor.cpp")
    set_tests_properties(krc_local_member_dtor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "__krc_member_dtor_Outer")

    add_test(NAME krc_link_delete_member_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_member_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delete_member_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_delete_member_dtor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_member_dtor.cpp")
    set_tests_properties(krc_delete_member_dtor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "delete.member.dtor")

    add_test(NAME krc_link_delete_array_member_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_array_member_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delete_array_member_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_delete_array_member_dtor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_array_member_dtor.cpp")
    set_tests_properties(krc_delete_array_member_dtor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "__krc_member_dtor_Outer")

    add_test(NAME krc_link_libc_strtod
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_strtod.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_strtod_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_libc_atof
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/libc_atof.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/libc_atof_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_ctor_member_default
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/ctor_member_default.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/ctor_member_default_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_ctor_member_default_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/ctor_member_default.cpp")
    set_tests_properties(krc_ctor_member_default_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "ctor.member.default")

    add_test(NAME krc_link_ctor_base_default
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/ctor_base_default.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/ctor_base_default_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_ctor_base_default_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/ctor_base_default.cpp")
    set_tests_properties(krc_ctor_base_default_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "ctor.base.default")

    add_test(NAME krc_link_derived_dtor_base
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/derived_dtor_base.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/derived_dtor_base_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_derived_dtor_base_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/derived_dtor_base.cpp")
    set_tests_properties(krc_derived_dtor_base_ir PROPERTIES
        # A derived class that declares no destructor of its own has no
        # `Derived_dtor` symbol: the synthesized member destructor runs the base
        # destructor. The row used to accept a clone of the base body under that
        # name, which is the name a declared derived destructor takes, so a
        # declared one came out twice.
        PASS_REGULAR_EXPRESSION "@__krc_member_dtor_Derived"
        FAIL_REGULAR_EXPRESSION "@Derived_dtor")

    add_test(NAME krc_link_global_derived_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_derived_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_derived_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_global_derived_dtor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_derived_dtor.cpp")
    set_tests_properties(krc_global_derived_dtor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "global.base.dtor")

    add_test(NAME krc_link_local_derived_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_derived_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/local_derived_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_local_derived_dtor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_derived_dtor.cpp")
    set_tests_properties(krc_local_derived_dtor_ir PROPERTIES
        # The destructor call is the behaviour under test. It used to assert on the
        # name of the value that fed it, `own.dtor`, which was an identity bitcast's
        # result and is folded at the lowering now (ADR 0050).
        PASS_REGULAR_EXPRESSION "@Derived_dtor")

    add_test(NAME krc_link_delete_derived_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_derived_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delete_derived_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_delete_derived_dtor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_derived_dtor.cpp")
    set_tests_properties(krc_delete_derived_dtor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "__krc_member_dtor_Derived")

    add_test(NAME krc_link_delete_array_derived_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_array_derived_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delete_array_derived_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_delete_array_derived_dtor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_array_derived_dtor.cpp")
    set_tests_properties(krc_delete_array_derived_dtor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "__krc_member_dtor_Derived")

    add_test(NAME krc_link_global_derived_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_derived_ctor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_derived_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_global_derived_ctor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_derived_ctor.cpp")
    set_tests_properties(krc_global_derived_ctor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "global.base.ctor")

    add_test(NAME krc_link_local_derived_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_derived_ctor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/local_derived_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_local_derived_ctor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_derived_ctor.cpp")
    set_tests_properties(krc_local_derived_ctor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "@Base_ctor_0_value")

    add_test(NAME krc_link_new_derived_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_derived_ctor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_derived_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_new_derived_ctor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_derived_ctor.cpp")
    set_tests_properties(krc_new_derived_ctor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "implicit.base.this")

    add_test(NAME krc_link_global_derived_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_derived_member.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_derived_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_global_derived_member_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_derived_member.cpp")
    set_tests_properties(krc_global_derived_member_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "global.default.field")

    add_test(NAME krc_link_generic_selection
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/generic_selection.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/generic_selection_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_generic_cast
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/generic_cast.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/generic_cast_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_decltype_expression
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/decltype_expression.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/decltype_expression_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_float_width
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_float_width.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_float_width_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_dump_symbols
        COMMAND $<TARGET_FILE:krc> --dump-symbols
                ${KRC_TEST_OUTPUT_DIR}/puts_linked.kr32)
    set_tests_properties(krc_dump_symbols PROPERTIES
        DEPENDS krc_link_puts
        PASS_REGULAR_EXPRESSION "KDBG target=")

    # E9 / G-215: the KR32 backend keeps a recorded loop counter in a callee-saved
    # register over the loop and records that range as a `P`/Location record,
    # while every assignment still writes the frame home the `V` record names.
    # The program's exit status must be unchanged, and the payload must carry the
    # register location for the promoted function.
    add_test(NAME krc_link_recorded_loop_local
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr32_recorded_loop.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DLEVEL=-O2
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/recorded_loop_local_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_recorded_loop_local
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/recorded_loop_local_linked.kr32
                    -DEXPECT_EXIT=20
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_recorded_loop_local PROPERTIES
            DEPENDS krc_link_recorded_loop_local)
        krc_executed_rows_end(KR32)
    endif()

    add_test(NAME krc_dump_recorded_loop_local_location
        COMMAND $<TARGET_FILE:krc> --dump-symbols
                ${KRC_TEST_OUTPUT_DIR}/recorded_loop_local_linked.kr32)
    set_tests_properties(krc_dump_recorded_loop_local_location PROPERTIES
        DEPENDS krc_link_recorded_loop_local
        PASS_REGULAR_EXPRESSION "location accumulate.index reg=R8 fp=0")

    add_test(NAME krc_link_struct
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/struct_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_struct_param
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct_param.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/struct_param_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_struct_return
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct_return.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/struct_return_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_local
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_local.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                # Not the C++ row's `static_local_object_linked.kr32`: both would
                # remove and rewrite one file, so whichever link finished last
                # decided what the other row had produced (audited 2026-11-30).
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_local_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_init.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_object
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_object.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_object_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_object_arg
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_object_arg.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_object_arg_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_object
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_object.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_object_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_destructor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_global_destructor_ir
        COMMAND $<TARGET_FILE:krc> --dump-ir
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_destructor.cpp")
    set_tests_properties(krc_global_destructor_ir PROPERTIES
        PASS_REGULAR_EXPRESSION "__krc_destroy_globals")

    add_test(NAME krc_link_global_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_init.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_varargs
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/varargs.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/varargs_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_mainentry
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/mainentry.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/mainentry_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_functionptr
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/functionptr.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/functionptr_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_aggregate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/aggregate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_floats
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/floats.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/floats_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_debug_struct
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_struct.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_struct_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bitfield
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bitfield.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bitfield_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_class
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/class.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/class_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_method
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/method.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/method_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constructor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_newdelete
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/newdelete.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/newdelete_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_recursive_method
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/recursive_method.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/recursive_method_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constructor_args
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constructor_args.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constructor_args_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_balanced_tree
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/balanced_tree.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/balanced_tree_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_hello_cpp
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello_cpp.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/hello_cpp_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nested_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_copy
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/copy_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_auto_nullptr
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/auto_nullptr.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/auto_nullptr_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_range_for
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/range_for.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/range_for_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_enum_class
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/enum_class.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/enum_class_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_decltype
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/decltype.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/decltype_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_designated
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/designated.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/designated_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nested_designated
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_designated.c
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_designated_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_namespace
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/namespace.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/namespace_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_qualified_namespace
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/qualified_namespace.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/qualified_namespace_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nested_namespace
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_namespace.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_namespace_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_default_args
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/default_args.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/default_args_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_method_default
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/method_default.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/method_default_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_explicit
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/explicit.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/explicit_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_reference
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/reference.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/reference_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_reference_param
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/reference_param.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/reference_param_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_method_reference
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/method_reference.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/method_reference_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_reference_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/reference_member.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/reference_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_operator_plus
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/operator_plus.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/operator_plus_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_free_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/free_operator.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/free_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_lambda
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lambda_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_structured
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/structured.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/structured_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_if_constexpr
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/if_constexpr.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/if_constexpr_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_template
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/template.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/template_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_enum_alignas
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/enum_alignas.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/enum_alignas_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_inline_two_tu
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE1=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inline_a.cpp
                -DSOURCE2=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inline_b.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/inline_two_tu_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkTwo.cmake)

    add_test(NAME krc_link_inline_class_two_tu
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE1=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inline_class_a.cpp
                -DSOURCE2=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inline_class_b.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/inline_class_two_tu_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkTwo.cmake)

    # A virtual method whose only reference is a global initializer must survive
    # the inliner (priority 17). The vtable's initializer is the one place its
    # address is written and the call through a base pointer is indirect; if the
    # inliner cleared the body the vtable word would name a symbol with no
    # definition, so the link itself is the check. The executed rows are inside
    # the KR32 VM block below.
    foreach(global_init_level IN ITEMS o2 os)
        if(global_init_level STREQUAL "os")
            set(global_init_flag "-Os")
        else()
            set(global_init_flag "-O2")
        endif()
        add_test(NAME krc_link_global_initializer_reference_${global_init_level}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_initializer_reference.cpp
                    -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                    -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                    -DLEVEL=${global_init_flag}
                    -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_initializer_reference_${global_init_level}_linked.kr32
                    -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    endforeach()

    add_test(NAME krc_link_if_constexpr_discard
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/if_constexpr_discard.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/if_constexpr_discard_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_ctor_overloads
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/ctor_overloads.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/ctor_overloads_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_copy_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_ctor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/copy_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_copy_assign
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_assign.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/copy_assign_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_array.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_call.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_call_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_array_objects
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/array_objects.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/array_objects_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_move_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/move_ctor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/move_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_std_move
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_move.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_move_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_move_assign
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/move_assign.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/move_assign_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_placement_new
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/placement_new.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/placement_new_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_brace_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/brace_init.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/brace_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_brace_aggregate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/brace_aggregate.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/brace_aggregate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_range_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/range_init.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/range_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_structured_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/structured_array.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/structured_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_subscript_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/subscript_operator.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/subscript_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_subscript_ref
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/subscript_ref.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/subscript_ref_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_inherited_subscript
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inherited_subscript.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/inherited_subscript_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_inherited_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inherited_call.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/inherited_call_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_named_cast
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/named_cast.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/named_cast_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_call_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/call_operator.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/call_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_compound_assign
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/compound_assign.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/compound_assign_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_member_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_init.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_delegating_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delegating_ctor.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delegating_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_assert
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_assert.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_assert_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_auto_return
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/auto_return.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/auto_return_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_unary_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unary_operator.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/unary_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_incdec_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/incdec_operator.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/incdec_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_branch
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_branch.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_branch_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_loop
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_loop.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_loop_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_while
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_while.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_while_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_recursion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_recursion.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_recursion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_dispatch
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_dispatch.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_dispatch_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A vtable slot is keyed by name and signature: two virtual overloads of one
    # name are two slots, and dispatch through a base pointer reaches each.
    add_test(NAME krc_link_virtual_overloaded_members
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_overloaded_members.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_overloaded_members_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A derived same-name function with a different signature hides the base
    # virtual without overriding it: the inherited slot keeps the base body.
    add_test(NAME krc_link_virtual_member_hiding
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_member_hiding.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_member_hiding_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_array_dtor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_array_dtor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_array_dtor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_reference
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_reference.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_reference_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_self
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_self.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_self_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_destructor_dispatch
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_destructor_dispatch.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_destructor_dispatch_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_constructor_dispatch
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_constructor_dispatch.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_constructor_dispatch_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_virtual_destructor_other
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/virtual_destructor_other.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/virtual_destructor_other_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constructor_once
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constructor_once.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constructor_once_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_member_brace_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_brace_init.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_brace_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_value_initialization
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/value_initialization.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/value_initialization_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_auto_struct
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/auto_struct.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/auto_struct_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_friend_access
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/friend_access.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/friend_access_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_method
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_method.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_method_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_method_data
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_method_data.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_method_data_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_const_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_const_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_const_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_constexpr
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_constexpr.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_constexpr_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_decltype_copy
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/decltype_copy.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/decltype_copy_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_using_alias
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/using_alias.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/using_alias_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_mutable_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/mutable_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/mutable_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nested_class
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_class.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_class_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nested_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_method
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_method.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_method_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_method_args
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_method_args.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_method_args_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_virtual
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_virtual.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_virtual_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_member_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_member_array.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_member_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nested_static_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_static_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_static_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nested_out_of_line_method
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_out_of_line_method.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_out_of_line_method_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_static_method
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_static_method.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_static_method_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_delegating_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delegating_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delegating_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_static_method_args
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_static_method_args.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_static_method_args_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_member_access
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_member_access.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_member_access_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_operator.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_operator_assign
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_operator_assign.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_operator_assign_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_subscript
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_subscript.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_subscript_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_call_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_call_operator.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_call_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_increment
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_increment.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_increment_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_decrement
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_decrement.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_decrement_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_less
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_less.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_less_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bool_type
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_type.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bool_type_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_bool_operators
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/bool_operators.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/bool_operators_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_conversion_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conversion_operator.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/conversion_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_explicit_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/explicit_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/explicit_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_conversion_while
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/conversion_while.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/conversion_while_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_cast_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_cast_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_cast_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_cast_int
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_cast_int.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_cast_int_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_implicit_int_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/implicit_int_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/implicit_int_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_return_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/return_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_argument_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/argument_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/argument_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_int_conversion_condition
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/int_conversion_condition.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/int_conversion_condition_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_int_conversion_not
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/int_conversion_not.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/int_conversion_not_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_double_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/double_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/double_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_implicit_double_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/implicit_double_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/implicit_double_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_argument_double_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/argument_double_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/argument_double_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_return_double_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_double_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/return_double_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_float_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/float_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_converting_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/converting_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/converting_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_argument_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/argument_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/argument_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_return_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/return_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_converting_string
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/converting_string.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/converting_string_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_argument_string_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/argument_string_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/argument_string_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_return_string_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_string_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/return_string_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # `<string>` assignment from a literal: the declared operator=(const char*)
    # is reached through argument-conversion ranking and assigns the text.
    add_test(NAME krc_link_string_assignment
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/string_assignment.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/string_assignment_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_converting_bool
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/converting_bool.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/converting_bool_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_converting_nullptr
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/converting_nullptr.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/converting_nullptr_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_converting_braced
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/converting_braced.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/converting_braced_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_delete_array_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_array_destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delete_array_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_unqualified_static_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/unqualified_static_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/unqualified_static_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_float_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/float_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/float_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_double_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/double_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/double_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_converting_float
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/converting_float.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/converting_float_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_float_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_float_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_float_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_mixed_float_arguments
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/mixed_float_arguments.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/mixed_float_arguments_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_mixed_float_return
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/mixed_float_return.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/mixed_float_return_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_mixed_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/mixed_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/mixed_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_return_functional
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_functional.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/return_functional_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_init_functional
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/init_functional.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/init_functional_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_local_array_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_array_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/local_array_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_local_array_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/local_array_destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/local_array_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_early_return_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/early_return_array.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/early_return_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_member_array_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_array_destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_array_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_member_array_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_array_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_array_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_global_array_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_array_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_array_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_delete_member_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_member_array.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delete_member_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_member_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_member_array.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_member_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_local_object
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_local_object.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_local_object_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_local_once
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_local_once.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_local_once_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_local_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_local_array.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_local_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_delete_array_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_array_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delete_array_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_array_once
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_array_once.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_array_once_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_using_base
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/using_base.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/using_base_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_inherited_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inherited_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/inherited_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_function
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_function.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_function_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_if_constexpr_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/if_constexpr_call.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/if_constexpr_call_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_final_class
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/final_class.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/final_class_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_defaulted_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defaulted_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/defaulted_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_constexpr_static
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constexpr_static.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constexpr_static_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_noexcept_function
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/noexcept_function.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/noexcept_function_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_namespace_alias
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/namespace_alias.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/namespace_alias_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_nested_namespace_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_namespace_call.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_namespace_call_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_inline_namespace
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inline_namespace.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/inline_namespace_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_using_namespace
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/using_namespace.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/using_namespace_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_trailing_return
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/trailing_return.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/trailing_return_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_copy_member_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_member_array.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/copy_member_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_assign_member_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/assign_member_array.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/assign_member_array_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_alignof
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/alignof.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/alignof_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_postincrement
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_postincrement.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_postincrement_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_out_of_line_postdecrement
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_postdecrement.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_postdecrement_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_decltype_variable
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/decltype_variable.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/decltype_variable_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_range_for_records
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/range_for_records.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/range_for_records_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_range_for_auto
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/range_for_auto.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/range_for_auto_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_range_for_auto_ref
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/range_for_auto_ref.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/range_for_auto_ref_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_friend_function
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/friend_function.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/friend_function_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_mutable_counter
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/mutable_counter.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/mutable_counter_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_friend_class
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/friend_class.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/friend_class_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_reinterpret_cast
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/reinterpret_cast.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/reinterpret_cast_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_enum_class_switch
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/enum_class_switch.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/enum_class_switch_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_if_constexpr_false
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/if_constexpr_false.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/if_constexpr_false_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_move_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/move_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/move_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_move_assignment_operator
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/move_assignment_operator.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/move_assignment_operator_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_extern_c
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/extern_c.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/extern_c_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_extern_c_block
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/extern_c_block.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/extern_c_block_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_abstract_override
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/abstract_override.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/abstract_override_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_abstract_pointer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/abstract_pointer.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/abstract_pointer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_pure_virtual_destructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/pure_virtual_destructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/pure_virtual_destructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_const_cast
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_cast.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/const_cast_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_static_cast_ref
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_cast_ref.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/static_cast_ref_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_sizeof_record
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/sizeof_record.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/sizeof_record_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_record_logical_and
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/record_logical_and.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/record_logical_and_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_record_logical_or
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/record_logical_or.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/record_logical_or_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_float_precision
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_float_precision.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_float_precision_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_printf_float_forms
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/printf_float_forms.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/printf_float_forms_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_environment
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/environment.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/environment_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_atexit
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atexit.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DMAP=${KRC_TEST_OUTPUT_DIR}/atexit_linked.map
                "-DEXPECT_MAP=.text.__krc_run_atexit;.text.main;.text.rand"
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/atexit_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # The same program under --gc-sections. crt0.s defines a weak
    # `__krc_run_atexit` and libc a strong one; GC must keep the strong
    # definition so the handler runs and exits 7 instead of the weak stub
    # returning the program's 0. The run row asserts the exit status.
    add_test(NAME krc_link_atexit_gc
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atexit.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=ON
                -DMAP=${KRC_TEST_OUTPUT_DIR}/atexit_gc_linked.map
                "-DEXPECT_MAP=.text.__krc_run_atexit;.text.main"
                -DREJECT_MAP=.text.rand
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/atexit_gc_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_quick_exit
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/quick_exit.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/quick_exit_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_quick_exit_handlers
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/quick_exit_handlers.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/quick_exit_handlers_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_const_global
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_global.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/const_global_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_return_braced
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_braced.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/return_braced_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_functional_braced
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/functional_braced.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/functional_braced_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_method
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_method.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_method_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_braced
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_braced.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_braced_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_condition
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_condition.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_condition_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_logical
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_logical.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_logical_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_implicit
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_implicit.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_implicit_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_return
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_return_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_return_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_argument
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_argument_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_argument_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_assignment
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_assignment_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_assignment_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_comparison
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_comparison.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_comparison_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_float_comparison
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_float_comparison.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_float_comparison_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_double_conversion
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_double_conversion.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_double_conversion_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_arithmetic
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_arithmetic.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_arithmetic_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_auto_temporary
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/auto_temporary.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/auto_temporary_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_not
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_not.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_not_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_negate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_negate.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_negate_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_lifetime_reference
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lifetime_reference.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lifetime_reference_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_reference_argument
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_reference_argument.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_reference_argument_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_switch
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_switch.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_switch_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_temporary_while
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/temporary_while.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/temporary_while_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_return_braced_two
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/return_braced_two.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/return_braced_two_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_aggregate_return
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_return.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/aggregate_return_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_init.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_records
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_records.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_records_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_deduced
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_deduced.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_deduced_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_deduced_records
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_deduced_records.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_deduced_records_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_scalar_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_scalar_init.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_scalar_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_scalar_value
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_scalar_value.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_scalar_value_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_empty
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_empty.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_empty_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_partial
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_partial.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_partial_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_std_move_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_move_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_move_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_std_move_assignment
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_move_assignment.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_move_assignment_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_std_forward
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_forward.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_forward_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_std_swap
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_swap.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_swap_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_std_swap_record
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_swap_record.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_swap_record_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_std_minmax
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_minmax.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_minmax_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_std_minmax_float
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_minmax_float.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/std_minmax_float_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_new_array_default_ctor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/new_array_default_ctor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/new_array_default_ctor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_placement_constructor
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/placement_constructor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/placement_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_single_initializer_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/single_initializer_call.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/single_initializer_call_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_qualified_type
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/qualified_type.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/qualified_type_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_thread_local
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/thread_local.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/thread_local_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_thread_local_local
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/thread_local_local.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/thread_local_local_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    # A pointer element in a pack is still rejected: make_tuple(p, 1) infers int* as int and the
# IR verifier refuses the store. Kept as a rejection test so that fixing it breaks this test
# and the fixer is told to turn it into a passing one. It has to compile rather than run
# -fsyntax-only, because the verifier is a later stage and syntax-only exits zero.
# The IP16 profile rejects types it does not have, and these are the two corpus sources that
# hit it. Asserted rather than described: a change that starts accepting either type fails
# here, and so does a source that quietly stops being rejected.
#
# This replaces a note that named three files. `types.c` and `libc-test.c` are not in the
# extracted corpus at all, and `tier1/varargs.c` neither uses `double` nor is rejected --
# it compiles for KR16. The two tests below were derived by compiling every extracted source
# for KR16 and keeping the ones the profile refused.


add_test(NAME krc_link_cxx_make_tuple_pointer
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/make_tuple_pointer.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/make_tuple_pointer_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_cxx_make_tuple_pointer
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/make_tuple_pointer_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_cxx_make_tuple_pointer PROPERTIES
        DEPENDS krc_link_cxx_make_tuple_pointer)
    krc_executed_rows_end(KR32)
endif()

add_test(NAME krc_cxx_value_parameter_deduced
        COMMAND $<TARGET_FILE:krc> -fsyntax-only
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/value_parameter_deduced.cpp")
    # The regex is the assertion: WILL_FAIL would invert its result as well.
    set_tests_properties(krc_cxx_value_parameter_deduced PROPERTIES
        PASS_REGULAR_EXPRESSION "cannot deduce the value template parameter")
    add_test(NAME krc_cxx_static_assert_fail
        COMMAND $<TARGET_FILE:krc> -fsyntax-only
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/static_assert_fail.cpp")
    set_tests_properties(krc_cxx_static_assert_fail PROPERTIES WILL_FAIL TRUE)

    add_test(NAME krc_cxx_deleted_function
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/deleted_function_call.cpp
                "-DEXPECT=use of deleted function"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    # `a = b` selects the class's deleted copy assignment operator, so it is
    # ill-formed exactly as a call to a deleted copy constructor is. Code
    # generation reports it, which is why the check compiles to an object.
    add_test(NAME krc_cxx_deleted_copy_assignment
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/deleted_copy_assignment.cpp
                -DOBJECT=${KRC_TEST_OUTPUT_DIR}/deleted_copy_assignment.kro
                "-DEXPECT=call to deleted assignment operator"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    # A user-declared move constructor deletes the implicit copy assignment
    # operator, so `first = second` is rejected by code generation.
    add_test(NAME krc_cxx_implicit_deleted_copy_assignment
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/implicit_deleted_copy_assignment.cpp
                -DOBJECT=${KRC_TEST_OUTPUT_DIR}/implicit_deleted_copy_assignment.kro
                "-DEXPECT=call to implicitly deleted assignment operator 'MoveOnly::operator='"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    # A copy assignment explicitly defaulted on its first declaration is defined
    # as deleted beside a move constructor ([class.copy.assign]); it must not be
    # lowered member-wise.
    add_test(NAME krc_cxx_defaulted_deleted_copy_assignment
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defaulted_deleted_copy_assignment.cpp
                -DOBJECT=${KRC_TEST_OUTPUT_DIR}/defaulted_deleted_copy_assignment.kro
                "-DEXPECT=call to implicitly deleted assignment operator 'DefaultedMove::operator='"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    # A user-declared move assignment deletes the implicit copy assignment
    # ([class.copy.assign]), the move-assignment half of the rule.
    add_test(NAME krc_cxx_implicit_deleted_copy_assignment_move_assign
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/implicit_deleted_copy_assignment_move_assign.cpp
                -DOBJECT=${KRC_TEST_OUTPUT_DIR}/implicit_deleted_copy_assignment_move_assign.kro
                "-DEXPECT=call to implicitly deleted assignment operator 'MoveAssignOnly::operator='"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    # A copy assignment defaulted on its first declaration is deleted beside a
    # user-declared move assignment too, not only beside a move constructor.
    add_test(NAME krc_cxx_defaulted_deleted_copy_assignment_move_assign
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defaulted_deleted_copy_assignment_move_assign.cpp
                -DOBJECT=${KRC_TEST_OUTPUT_DIR}/defaulted_deleted_copy_assignment_move_assign.kro
                "-DEXPECT=call to implicitly deleted assignment operator 'DefaultedCopyMoveAssign::operator='"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    # Two same-arity overloads equally good for the argument are ambiguous, so the
    # call is rejected rather than silently resolving to the first declaration.
    add_test(NAME krc_cxx_ambiguous_member_overload
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/ambiguous_member_overload.cpp
                "-DEXPECT=call to member function 'Pick::choose' is ambiguous"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    # A `goto` that enters a scope it does not execute, or a catch handler it
    # never begins, is rejected; the diagnostic names the label and the skipped
    # object. The front end reports both, so these are syntax-only checks.
    add_test(NAME krc_cxx_goto_into_scope
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/goto_into_scope.cpp
                "-DEXPECT=goto to label 'inside' enters the scope of 'guard' that the jump does not execute"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_goto_into_catch_handler
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/goto_into_catch_handler.cpp
                "-DEXPECT=goto to label 'handler' jumps into a catch handler"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_private_member_access
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/private_member_access.cpp
                "-DEXPECT='S::value' is private"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_protected_member_access
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/protected_member_access.cpp
                "-DEXPECT='Base::shared' is protected"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_out_of_line_private_access
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_private_access.cpp
                "-DEXPECT='Secret::value' is private"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_out_of_line_protected_access
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/out_of_line_protected_access.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/out_of_line_protected_access_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_friend_class_access
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/friend_class_access.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/friend_class_access_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_in_class_private_access
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/in_class_private_access.cpp
                "-DEXPECT='Secret::value' is private"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)



    add_test(NAME krc_link_longlong_conditional
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/longlong_conditional.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/longlong_conditional_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_const_member_read
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_member_read.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/const_member_read_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_const_mutable_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_mutable_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/const_mutable_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_const_method_ref_denied
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_method_ref_denied.cpp
                "-DEXPECT=call to non-const member function"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_heap_above_code
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/heap_above_code.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/heap_above_code_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_struct_return_assignment
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct_return_assignment.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/struct_return_assignment.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_explicit_constructor_copy_list
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/explicit_constructor_copy_list.cpp
                "-DEXPECT=is explicit; use direct initialisation"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_explicit_constructor_direct_list
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/explicit_constructor_direct_list.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/explicit_direct_list_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_explicit_constructor_copy_init
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/explicit_constructor_copy_init.cpp
                "-DEXPECT=is explicit; use direct initialisation"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_explicit_constructor_direct
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/explicit_constructor_direct.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/explicit_constructor_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_deleted_constructor_copy_variable
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/deleted_constructor_copy_variable.cpp
                "-DEXPECT=call to deleted constructor"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_deleted_constructor_copy_init
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/deleted_constructor_copy_init.cpp
                "-DEXPECT=call to deleted constructor"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_deleted_constructor_call
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/deleted_constructor_call.cpp
                "-DEXPECT=call to deleted constructor"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_deleted_default_constructor
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/deleted_default_constructor.cpp
                "-DEXPECT=call to deleted constructor"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_constructor_definition
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/constructor_definition.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/constructor_definition_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_abstract_instantiation
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/abstract_instantiation.cpp
                "-DEXPECT=cannot instantiate abstract class"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_logical_not_pointer
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/logical_not_pointer.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/logical_not_pointer_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_inherit_member_arith
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/inherit_member_arith.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/inherit_member_arith_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_abstract_derived
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/abstract_derived_instantiation.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/abstract_derived_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_final_class_derivation
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/final_class_derivation.cpp
                "-DEXPECT=cannot derive from final class"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_final_member_override
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/final_member_override.cpp
                "-DEXPECT=overrides a final member"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_override_missing_base
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/override_missing_base.cpp
                "-DEXPECT=is marked override but overrides no base member"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_override_member
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/override_member.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/override_member_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_const_method_denied
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_method_call_denied.cpp
                "-DEXPECT=call to non-const member function"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_typeid_without_typeinfo
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/typeid_without_typeinfo.cpp
                "-DEXPECT=typeid requires <typeinfo>"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_throw_scalar
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/throw_scalar.cpp
                "-DEXPECT=throw requires a class type"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_const_method_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_method_call.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/const_method_call_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_cxx_const_member_assign
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_member_assign.cpp
                "-DEXPECT=assignment to a member of a const object"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_cxx_const_pointer_member_assign
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/const_pointer_member_assign.cpp
                "-DEXPECT=assignment to a member of a const object"
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

    add_test(NAME krc_link_delete_null
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/delete_null.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/delete_null_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_struct_ctor_init
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct_ctor_init.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/struct_ctor_init_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_pure_virtual_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/pure_virtual_call.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/pure_virtual_call_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_lambda_return
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda_return.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lambda_return_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_lambda_capture
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda_capture.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lambda_capture_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_lambda_ref_capture
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda_ref_capture.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lambda_ref_capture_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_lambda_init_capture
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda_init_capture.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lambda_init_capture_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_lambda_copy_all
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda_copy_all.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lambda_copy_all_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_link_lambda_ref_all
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/lambda_ref_all.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/lambda_ref_all_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

    add_test(NAME krc_c_preprocess
        COMMAND $<TARGET_FILE:krc> -E
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/includes.c")
    set_tests_properties(krc_c_preprocess PROPERTIES PASS_REGULAR_EXPRESSION "int printf")

    # Command-line macro definitions: a valueless name is defined as 1, a
    # `NAME=VALUE` definition is the replacement token, several definitions
    # accumulate, and both `-D NAME` and `-DNAME` spell each form. The
    # preprocessed token stream is inspected because a definition that never
    # reached the preprocessor leaves the macro name visible instead.
    add_test(NAME krc_define_separate_valueless
        COMMAND $<TARGET_FILE:krc> -E -D KRC_CLI_VALUELESS
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defines_cli.c")
    set_tests_properties(krc_define_separate_valueless PROPERTIES
        PASS_REGULAR_EXPRESSION "int valueless = 1 ;")

    add_test(NAME krc_define_attached_valueless
        COMMAND $<TARGET_FILE:krc> -E -DKRC_CLI_VALUELESS
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defines_cli.c")
    set_tests_properties(krc_define_attached_valueless PROPERTIES
        PASS_REGULAR_EXPRESSION "int valueless = 1 ;")

    add_test(NAME krc_define_attached_value
        COMMAND $<TARGET_FILE:krc> -E -DKRC_CLI_VALUE=42
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defines_cli.c")
    set_tests_properties(krc_define_attached_value PROPERTIES
        PASS_REGULAR_EXPRESSION "int valued = 42 ;")

    add_test(NAME krc_define_multiple
        COMMAND $<TARGET_FILE:krc> -E -D KRC_CLI_FIRST=7 -DKRC_CLI_SECOND=4
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defines_cli.c")
    set_tests_properties(krc_define_multiple PROPERTIES
        PASS_REGULAR_EXPRESSION "int first = 7 ;.*int second = 4 ;")

    add_test(NAME krc_define_missing_operand
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                "-DARGS=-E;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defines_cli.c;-D"
                "-DEXPECT=-D requires a definition"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake)

    add_test(NAME krc_define_empty_name
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                "-DARGS=-E;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defines_cli.c;-D=42"
                "-DEXPECT=NAME must be an identifier"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake)

    # The file does not exist: the malformed definition must be refused while
    # the command line is parsed, before the driver reads a source.
    add_test(NAME krc_define_invalid_name
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                "-DARGS=-E;${KRC_TEST_OUTPUT_DIR}/no-such-define-source.c;-D9KRC=1"
                "-DEXPECT=NAME must be an identifier"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake)

    add_test(NAME krc_define_empty_value
        COMMAND ${CMAKE_COMMAND}
                -DEXE=$<TARGET_FILE:krc>
                "-DARGS=-E;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/defines_cli.c;-DKRC_CLI_VALUE="
                "-DEXPECT=VALUE must not be empty"
                -P ${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake)

    add_test(
        NAME krc_missing_file
        COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krc>
            -P "${PROJECT_SOURCE_DIR}/cmake/CheckMissingFile.cmake"
    )

    add_test(NAME krc_optimization_levels
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier0/functions.c
                -DOUT_DEFAULT=${KRC_TEST_OUTPUT_DIR}/level_default.s
                -DOUT_O0=${KRC_TEST_OUTPUT_DIR}/level_o0.s
                -DOUT_O1=${KRC_TEST_OUTPUT_DIR}/level_o1.s
                -DOUT_O1_AGAIN=${KRC_TEST_OUTPUT_DIR}/level_o1b.s
                -DOUT_O2=${KRC_TEST_OUTPUT_DIR}/level_o2.s
                -DOUT_O2_AGAIN=${KRC_TEST_OUTPUT_DIR}/level_o2b.s
                -DOUT_OS=${KRC_TEST_OUTPUT_DIR}/level_os.s
                -DOUT_OS_AGAIN=${KRC_TEST_OUTPUT_DIR}/level_osb.s
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckLevelIdentity.cmake)

    # `-Os` is a size tier, not another name for `-O2`: its `.text` must not be
    # larger than `-O2`'s, and on a fixture built to exercise the policy it must
    # be strictly smaller. The fixture runs at both levels in the executed rows
    # below, so the smaller text is also a correct program.
    add_test(NAME krc_os_size_c
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/os_size.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/os_size_c
                -DLEVEL_BASELINE=-O2
                -DLEVEL_CANDIDATE=-Os
                -DEXPECT_SMALLER=ON
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckSizeDelta.cmake)

    add_test(NAME krc_os_size_cpp
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/os_size.cpp
                -DWORK=${KRC_TEST_OUTPUT_DIR}/os_size_cpp
                -DLEVEL_BASELINE=-O2
                -DLEVEL_CANDIDATE=-Os
                -DEXPECT_SMALLER=ON
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckSizeDelta.cmake)

    # The size policy on kr216 and kr232 is proven by the rows above; this row
    # pins the determinism of the `-Os` object those rows measure.

    add_test(NAME krc_determinism_os_object
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/os_size.c
                -DKRC_ARGS=-Os
                -DOUT1=${KRC_TEST_OUTPUT_DIR}/determinism_os1.kro
                -DOUT2=${KRC_TEST_OUTPUT_DIR}/determinism_os2.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckObjectDeterminism.cmake)

    # The size rows above prove the text shrank; these prove the program the
    # smaller text expresses still runs. Every level is linked and executed for
    # the C fixture, and the C++ fixture runs at the two levels whose text is
    # compared, so a size change cannot silently alter behaviour.
    foreach(os_size_level IN ITEMS o0 o1 o2 os)
        if(os_size_level STREQUAL "os")
            set(os_size_flag "-Os")
        elseif(os_size_level STREQUAL "o2")
            set(os_size_flag "-O2")
        elseif(os_size_level STREQUAL "o1")
            set(os_size_flag "-O1")
        else()
            set(os_size_flag "-O0")
        endif()
        add_test(NAME krc_link_os_size_${os_size_level}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/os_size.c
                    -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                    -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                    -DLEVEL=${os_size_flag}
                    -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/os_size_${os_size_level}_linked.kr32
                    -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
        if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
            krc_executed_rows_begin()
            add_test(NAME krc_run_os_size_${os_size_level}
                COMMAND ${CMAKE_COMMAND}
                        -DVM=${KRC_KR32_VM}
                        -DIMAGE=${KRC_TEST_OUTPUT_DIR}/os_size_${os_size_level}_linked.kr32
                        -DEXPECT_EXIT=0
                        -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
            set_tests_properties(krc_run_os_size_${os_size_level} PROPERTIES
                DEPENDS krc_link_os_size_${os_size_level})
            krc_executed_rows_end(KR32)
        endif()
    endforeach()

    foreach(os_size_level IN ITEMS o2 os)
        if(os_size_level STREQUAL "os")
            set(os_size_flag "-Os")
        else()
            set(os_size_flag "-O2")
        endif()
        add_test(NAME krc_link_os_size_cpp_${os_size_level}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/os_size.cpp
                    -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                    -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                    -DLEVEL=${os_size_flag}
                    -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/os_size_cpp_${os_size_level}_linked.kr32
                    -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
        if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
            krc_executed_rows_begin()
            add_test(NAME krc_run_os_size_cpp_${os_size_level}
                COMMAND ${CMAKE_COMMAND}
                        -DVM=${KRC_KR32_VM}
                        -DIMAGE=${KRC_TEST_OUTPUT_DIR}/os_size_cpp_${os_size_level}_linked.kr32
                        -DEXPECT_EXIT=0
                        -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
            set_tests_properties(krc_run_os_size_cpp_${os_size_level} PROPERTIES
                DEPENDS krc_link_os_size_cpp_${os_size_level})
            krc_executed_rows_end(KR32)
        endif()
    endforeach()

    # The size policy is frame-aware on the two targets whose frame addressing
    # widens past a direct displacement. Its budget refuses a body whose growth
    # could push a caller access into a scratch-register address sequence, so a
    # single-call-site body `-O2` refuses (it is past the speed cap) is inlined
    # only when every caller's frame stays direct. These rows pin both halves:
    # `aggregate_arguments.cpp` is the file that grew before the frame model
    # existed, so it must now be equal, and `os_size_frame.c` carries a
    # multi-site leaf in a small-frame caller, so it must be smaller.
    foreach(os_size_target IN ITEMS kr216 kr232)
        add_test(NAME krc_os_size_${os_size_target}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_arguments.cpp
                    -DKRC_TARGET=${os_size_target}
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/os_size_${os_size_target}
                    -DLEVEL_BASELINE=-O2
                    -DLEVEL_CANDIDATE=-Os
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckSizeDelta.cmake)
        add_test(NAME krc_os_size_${os_size_target}_frames
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/os_size_frame.c
                    -DKRC_TARGET=${os_size_target}
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/os_size_${os_size_target}_frames
                    -DLEVEL_BASELINE=-O2
                    -DLEVEL_CANDIDATE=-Os
                    -DEXPECT_SMALLER=ON
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckSizeDelta.cmake)
    endforeach()

    add_test(NAME krc_determinism_object
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c
                -DOUT1=${KRC_TEST_OUTPUT_DIR}/determinism1.kro
                -DOUT2=${KRC_TEST_OUTPUT_DIR}/determinism2.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckObjectDeterminism.cmake)

    add_test(NAME krc_determinism_longlong
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/longlong_arith.c
                -DOUT1=${KRC_TEST_OUTPUT_DIR}/determinism_longlong1.kro
                -DOUT2=${KRC_TEST_OUTPUT_DIR}/determinism_longlong2.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckObjectDeterminism.cmake)

    # Image, map and assembly determinism for the targets that previously had
    # no image row. KR232's row is CheckKr232Determinism.cmake; these two run
    # for every host (they need only krc and krld, not a VM executable).
    foreach(image_determinism_target kr32 kr216)
        add_test(NAME krc_${image_determinism_target}_determinism
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DKRC_TARGET=${image_determinism_target}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/${image_determinism_target}/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_add.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_${image_determinism_target}_determinism
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckImageDeterminism.cmake)
    endforeach()




    # The repeat-compile defect (priority 15): inherited-method clones were created
    # in the iteration order of a pointer-keyed map, so two runs of the same binary
    # laid `.text` out differently. These four fixtures were the known failures;
    # each `CheckObjectDeterminism` row runs `krc -c` in two separate processes and
    # compares the object bytes. `class_template_signature.cpp` and `std_array.cpp`
    # compile with the default level, which is how the sysroot-remap work found
    # them.
    add_test(NAME krc_determinism_balanced_tree_o1
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier2/balanced-tree.cpp
                -DKRC_ARGS=-O1
                # The output stems are per-row: `krc_determinism_balanced_tree`
                # below compiles the same fixture and would otherwise remove and
                # write the same two files, so a parallel suite read the other
                # row's object (2026-11-30).
                -DOUT1=${KRC_TEST_OUTPUT_DIR}/determinism_balanced_tree_o1_1.kro
                -DOUT2=${KRC_TEST_OUTPUT_DIR}/determinism_balanced_tree_o1_2.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckObjectDeterminism.cmake)

    add_test(NAME krc_determinism_virtual_o0
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier2/virtual.cpp
                -DKRC_ARGS=-O0
                -DOUT1=${KRC_TEST_OUTPUT_DIR}/determinism_virtual1.kro
                -DOUT2=${KRC_TEST_OUTPUT_DIR}/determinism_virtual2.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckObjectDeterminism.cmake)

    add_test(NAME krc_determinism_class_template_signature
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/class_template_signature.cpp
                -DOUT1=${KRC_TEST_OUTPUT_DIR}/determinism_class_template_signature1.kro
                -DOUT2=${KRC_TEST_OUTPUT_DIR}/determinism_class_template_signature2.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckObjectDeterminism.cmake)

    add_test(NAME krc_determinism_std_array
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/std_array.cpp
                -DOUT1=${KRC_TEST_OUTPUT_DIR}/determinism_std_array1.kro
                -DOUT2=${KRC_TEST_OUTPUT_DIR}/determinism_std_array2.kro
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckObjectDeterminism.cmake)

    # Fixtures the hunt over the whole C/C++ fixture set found to vary as well:
    # every one of them names a class with a base and therefore built its
    # inherited-method clones in the same address-keyed order.
    foreach(determinism_extra
            "balanced_tree.cpp"
            "dynamic_cast_void.cpp"
            "record_array_lazy.cpp"
            "virtual_destructor_other.cpp")
        get_filename_component(determinism_stem "${determinism_extra}" NAME_WE)
        add_test(NAME krc_determinism_${determinism_stem}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/${determinism_extra}
                    -DKRC_ARGS=-O1
                    -DOUT1=${KRC_TEST_OUTPUT_DIR}/determinism_${determinism_stem}1.kro
                    -DOUT2=${KRC_TEST_OUTPUT_DIR}/determinism_${determinism_stem}2.kro
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckObjectDeterminism.cmake)
    endforeach()

    add_test(NAME krc_debug_paths_relative
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/hello.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DIO=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/fileio.s
                -DCRT0=${KRC_STAGE_RUNTIME}/crt0.s
                -DROOT=${PROJECT_SOURCE_DIR}
                "-DREMAP_ARGS=${KRC_TEST_REMAP_ARGS}"
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_paths.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckDebugPaths.cmake)

    # ADR 0020's compile-time build-root remap. The same source copied under two
    # different absolute roots compiles to byte-identical objects: the recorded
    # path is the root-relative one, and on KR232 that also means the assembly
    # text the assembler hashes carries no host path. TARGET selects the
    # debug-path mechanism the row covers: the bridge path (kr32), the backend's
    # label hash (kr216), and the assembler's text hash (kr232).
    foreach(remap_target kr32 kr216 kr232)
        add_test(NAME krc_build_root_remap_${remap_target}_object
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/build_root_remap_${remap_target}
                    -DMODE=object
                    -DKRC_TARGET=${remap_target}
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckBuildRootRemap.cmake)
    endforeach()

    # The image row links each remapped object with the same root passed to the
    # link-time rewrite too, so it pins the composition rule as well.
    add_test(NAME krc_build_root_remap_image
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/build_root_remap_image
                -DMODE=image
                -DKRC_TARGET=kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckBuildRootRemap.cmake)

    # An already-portable relative build is unchanged by the option.
    add_test(NAME krc_build_root_remap_relative
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/build_root_remap_relative
                -DMODE=relative
                -DROOT=${PROJECT_SOURCE_DIR}
                -DWORKING_DIRECTORY=${PROJECT_SOURCE_DIR}
                -DRELATIVE_SOURCE=tests/fixtures/c/struct.c
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckBuildRootRemap.cmake)

    # The option refuses nonsense: a root that is not absolute, and a root that
    # does not name the input it was given.
    add_test(NAME krc_build_root_remap_invalid_root
        COMMAND ${CMAKE_COMMAND} "-DEXE=$<TARGET_FILE:krc>"
                "-DARGS=-c;--target=kr32;--source-root=relative/dir;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c;-o;${KRC_TEST_OUTPUT_DIR}/remap_invalid.kro"
                "-DEXPECT=must be an absolute path"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake")
    add_test(NAME krc_build_root_remap_foreign_input
        COMMAND ${CMAKE_COMMAND} "-DEXE=$<TARGET_FILE:krc>"
                "-DARGS=-c;--target=kr32;--source-root=${KRC_TEST_OUTPUT_DIR};${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c;-o;${KRC_TEST_OUTPUT_DIR}/remap_foreign.kro"
                "-DEXPECT=does not contain input"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake")

    # ADR 0020's sysroot/header mapping and the cross-host build gate it enables.
    # Two simulated host checkouts at different absolute roots and depths, each
    # with its own staged-sysroot copy, must produce the same object; the fixture
    # includes sysroot headers, so a per-host sysroot path would show up as
    # different bytes. KR232 is included because its assembler hashes the whole
    # assembly text -- the `.debug_line` directives carry the paths -- while KR32
    # records them in the bridge.
    foreach(sysroot_target kr32 kr232)
        add_test(NAME krc_sysroot_remap_header_object_${sysroot_target}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/sysroot_remap_header_${sysroot_target}
                    -DMODE=header-object
                    -DKRC_TARGET=${sysroot_target}
                    -DSOURCE_ROOT=${PROJECT_SOURCE_DIR}
                    -DSYSROOT_ROOT=${KRC_STAGE_SYSROOT}
                    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/utility.cpp
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckSysrootRemap.cmake)
    endforeach()

    # Both spellings of the map option -- `--root-map=FROM=TO` and the
    # two-argument form -- parse to the same object.
    add_test(NAME krc_sysroot_remap_option_forms
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/sysroot_remap_forms
                -DMODE=option-forms
                -DKRC_TARGET=kr32
                -DSOURCE_ROOT=${PROJECT_SOURCE_DIR}
                -DSYSROOT_ROOT=${KRC_STAGE_SYSROOT}
                -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/utility.cpp
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckSysrootRemap.cmake)

    # The staged runtime object is a shipped artifact: the same runtime source,
    # compiled as the build compiles it under two host-like setups, must be one
    # object.
    add_test(NAME krc_sysroot_remap_runtime_object
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/sysroot_remap_runtime
                -DMODE=runtime-object
                -DKRC_TARGET=kr32
                -DSOURCE_ROOT=${PROJECT_SOURCE_DIR}
                -DSYSROOT_ROOT=${KRC_STAGE_SYSROOT}
                -DRUNTIME_SOURCE=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/libc.c
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckSysrootRemap.cmake)

    # The linked image half: each setup compiles the same fixture with its own
    # absolute root (so the plain objects differ on purpose) and links with the
    # link-time `--source-root`/`--root-map`; the images must be identical.
    add_test(NAME krc_sysroot_remap_image
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/sysroot_remap_image
                -DMODE=image
                -DKRC_TARGET=kr32
                -DSOURCE_ROOT=${PROJECT_SOURCE_DIR}
                -DSYSROOT_ROOT=${KRC_STAGE_SYSROOT}
                -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/utility.cpp
                -DRUNTIME=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DCRT0=${KRC_STAGE_RUNTIME}/crt0.s
                -DIO=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/fileio.s
                -DEH=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/eh.s
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckSysrootRemap.cmake)

    # The option refuses nonsense: a token that is not a portable relative prefix,
    # and an absolute input no map covers.
    add_test(NAME krc_sysroot_remap_invalid_token
        COMMAND ${CMAKE_COMMAND} "-DEXE=$<TARGET_FILE:krc>"
                "-DARGS=-c;--target=kr32;--root-map=${KRC_TEST_OUTPUT_DIR}=../escape;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c;-o;${KRC_TEST_OUTPUT_DIR}/remap_escape.kro"
                "-DEXPECT=must not contain '.' or '..'"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake")
    add_test(NAME krc_sysroot_remap_foreign_input
        COMMAND ${CMAKE_COMMAND} "-DEXE=$<TARGET_FILE:krc>"
                "-DARGS=-c;--target=kr32;--root-map=${KRC_TEST_OUTPUT_DIR}=sysroot;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/struct.c;-o;${KRC_TEST_OUTPUT_DIR}/remap_unmapped.kro"
                "-DEXPECT=no --root-map contains input"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake")

    # ADR 0020's third amendment: an external header tree reached through an
    # absolute `-I` no map covers is a host path the object would carry, so the
    # policy refuses it and names the path. A covered tree records its token.
    # The identity rows copy the SDK under two absolute locations and require
    # identical bytes; KR232 is included because its assembler hashes the whole
    # assembly text, which carries the header path in `.debug_line`.
    foreach(external_header_target kr32 kr232)
        add_test(NAME krc_external_header_remap_identity_${external_header_target}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/external_header_remap/identity_${external_header_target}
                    -DMODE=identity
                    -DKRC_TARGET=${external_header_target}
                    -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/external_header_user.c
                    -P ${PROJECT_SOURCE_DIR}/cmake/CheckExternalHeaderRemap.cmake)
    endforeach()
    add_test(NAME krc_external_header_remap_unmapped
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/external_header_remap/unmapped
                -DMODE=unmapped
                -DKRC_TARGET=kr32
                -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/external_header_user.c
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckExternalHeaderRemap.cmake)
    add_test(NAME krc_external_header_remap_opt_out
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/external_header_remap/opt_out
                -DMODE=opt-out
                -DKRC_TARGET=kr32
                -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/external_header_user.c
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckExternalHeaderRemap.cmake)
    add_test(NAME krc_external_header_remap_relative
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/external_header_remap/relative
                -DMODE=relative
                -DKRC_TARGET=kr32
                -DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/external_header_user.c
                -P ${PROJECT_SOURCE_DIR}/cmake/CheckExternalHeaderRemap.cmake)

    krc_add_cli_determinism_test(krc)
endif()

if(TARGET krld)
    add_test(NAME krld_version COMMAND $<TARGET_FILE:krld> --version)
    set_tests_properties(krld_version PROPERTIES PASS_REGULAR_EXPRESSION
    "krld 0\\.2\\.0\nbuild (Debug|Release|RelWithDebInfo|MinSizeRel|unspecified|multi-config [^,]*), revision ")
    # The help names the real per-target load addresses: KR216's effective
    # default is 0x200 (the target-4 default in the toolchain, matching the
    # shipped images and KR216ProgrammersReference), not the old 0x100 value.
    add_test(NAME krld_help COMMAND $<TARGET_FILE:krld> --help)
    set_tests_properties(krld_help PROPERTIES
        PASS_REGULAR_EXPRESSION "0x200[ \n]+for kr216/kr232"
        FAIL_REGULAR_EXPRESSION "0x100[ \n]+for kr216")

    # A forward `call` more than 32 KiB from its target does not fit the signed
    # rel16 displacement. The assembler cannot widen a call into another object,
    # so the linker must refuse it: truncating 0x8000..0xFFFF to a negative
    # displacement links a call to a garbage target. The callee fixture places
    # `far` so the displacement is 0xFFFD; the link must fail and name the signed
    # range rather than produce an image.
    add_test(NAME krc_link_kr232_rel16_forward_overflow
        COMMAND ${CMAKE_COMMAND}
                "-DEXE=$<TARGET_FILE:krld>"
                "-DARGS=--target=kr232;--entry=_start;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/kr232_rel16_forward_caller.s;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/kr232_rel16_forward_callee.s;-o;${KRC_TEST_OUTPUT_DIR}/kr232_rel16_forward_overflow.kr232"
                "-DEXPECT=PC-relative displacement must be in -32768..32767"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/expect_refusal.cmake")
endif()

# A record's layout must be one number everywhere it is measured: sizeof of a type
# and of an expression of it, the stride of new T[n], and the class a by-value
# aggregate is passed in. These three fixtures pin the same source on both targets,
# which is what catches a layout rule that agrees with itself and nothing else.
foreach(record_fixture
        small_record_size
        small_aggregate_argument
        array_new_subword_record)
    add_test(NAME krc_link_${record_fixture}
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/${record_fixture}.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/${record_fixture}_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_${record_fixture}
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/${record_fixture}_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_${record_fixture} PROPERTIES
            DEPENDS krc_link_${record_fixture})
        krc_executed_rows_end(KR32)
    endif()

endforeach()

# <tuple>: the named API -- tuple_size, tuple_head, tuple_tail, and the members.
add_test(NAME krc_link_tuple_header
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/tuple_header.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/tuple_header_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_tuple_header
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tuple_header_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_tuple_header PROPERTIES
        DEPENDS krc_link_tuple_header)
    krc_executed_rows_end(KR32)
endif()


# <tuple>: the element constructor. Its failure mode is silent -- the head is
# initialised and the tail is not -- so it needs to run, not only link.
add_test(NAME krc_link_tuple_element_constructor
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/tuple_element_constructor.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/tuple_element_constructor_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_tuple_element_constructor
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tuple_element_constructor_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_tuple_element_constructor PROPERTIES
        DEPENDS krc_link_tuple_element_constructor)
    krc_executed_rows_end(KR32)
endif()


# A call that returns a reference, passed as an argument to another call. The outer
# call used to be dropped entirely, leaving a null operand the IR verifier rejects.
add_test(NAME krc_link_reference_return_argument
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/reference_return_argument.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/reference_return_argument_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_reference_return_argument
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/reference_return_argument_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_reference_return_argument PROPERTIES
        DEPENDS krc_link_reference_return_argument)
    krc_executed_rows_end(KR32)
endif()


# Tier 0 -- smoke: hello, arithmetic, functions. The tier definition in
# plan.md 5.2 says these build **and run** on both targets, so each is linked and
# executed rather than only syntax-checked. hello's output is compared as well as
# its exit status, because a smoke test that checked only the status would pass on
# a garbled string.
foreach(tier0_source IN ITEMS hello arithmetic functions)
    set(tier0_expect_output "")
    if(tier0_source STREQUAL "hello")
        set(tier0_expect_output "Hello, KR32!")
    endif()

    add_test(NAME krc_link_tier0_${tier0_source}
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier0/${tier0_source}.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/tier0_${tier0_source}_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_tier0_${tier0_source}
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tier0_${tier0_source}_linked.kr32
                    -DEXPECT_EXIT=0
                    -DEXPECT_OUTPUT=${tier0_expect_output}
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_tier0_${tier0_source} PROPERTIES
            DEPENDS krc_link_tier0_${tier0_source})
        krc_executed_rows_end(KR32)
    endif()

endforeach()

# The same three smoke programs built at -O1. ADR 0049 requires the suite to run
# at both levels rather than only at the default, and these are the checks that
# execute: a text pass that removed a live branch fails here and nowhere else,
# because every other test compiles at -O0. The runtime is linked as the staged
# -O0 object in both halves, so the only difference from the tests above is the
# level the program itself is compiled at.
foreach(tier0_source IN ITEMS hello arithmetic functions)
    set(tier0_expect_output "")
    if(tier0_source STREQUAL "hello")
        set(tier0_expect_output "Hello, KR32!")
    endif()

    add_test(NAME krc_link_tier0_${tier0_source}_o1
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DLEVEL=-O1
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier0/${tier0_source}.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/tier0_${tier0_source}_o1_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_tier0_${tier0_source}_o1
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tier0_${tier0_source}_o1_linked.kr32
                    -DEXPECT_EXIT=0
                    -DEXPECT_OUTPUT=${tier0_expect_output}
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_tier0_${tier0_source}_o1 PROPERTIES
            DEPENDS krc_link_tier0_${tier0_source}_o1)
        krc_executed_rows_end(KR32)
    endif()

endforeach()

# Tier 1 -- the C core: structs, pointers, arrays, control flow, preprocessor,
# varargs and printf (plan.md 5.2). Each program covers one feature area and is
# linked and executed on both targets. printf compares its text as well as its exit
# status, because a conversion that prints nothing still exits 0.
foreach(tier1_source IN ITEMS structs pointers arrays control preprocessor varargs printf strings)
    set(tier1_expect_output "")
    if(tier1_source STREQUAL "printf")
        set(tier1_expect_output "signed 42.*negative -17.*mixed 1 b c 4")
    endif()
    if(tier1_source STREQUAL "strings")
        # The string and memory routines, executed rather than only linked. This file
        # was recorded as unable to link because libcrt supposedly lacked memmove, and
        # the runtime has provided it all along.
        set(tier1_expect_output "memmove: ababcd")
    endif()

    add_test(NAME krc_link_tier1_${tier1_source}
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier1/${tier1_source}.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/tier1_${tier1_source}_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_tier1_${tier1_source}
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tier1_${tier1_source}_linked.kr32
                    -DEXPECT_EXIT=0
                    -DEXPECT_OUTPUT=${tier1_expect_output}
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_tier1_${tier1_source} PROPERTIES
            DEPENDS krc_link_tier1_${tier1_source})
        krc_executed_rows_end(KR32)
    endif()

endforeach()

# Tier 1 executed at -O1 as well. ADR 0049 requires the suite at both levels, and
# the twelve tier-0 twins proved their worth by catching a wrong-value allocator
# bug that no other test could see; eight more feature areas — structs, pointers,
# arrays, control flow, the preprocessor, varargs, printf and the string routines
# — are the ones a code-generation change is most likely to break silently. The
# runtime is the staged runtime object in both halves, so the only difference from the
# tests above is the level the program itself is compiled at.
foreach(tier1_source IN ITEMS structs pointers arrays control preprocessor varargs printf strings)
    set(tier1_expect_output "")
    if(tier1_source STREQUAL "printf")
        set(tier1_expect_output "signed 42.*negative -17.*mixed 1 b c 4")
    endif()
    if(tier1_source STREQUAL "strings")
        set(tier1_expect_output "memmove: ababcd")
    endif()

    add_test(NAME krc_link_tier1_${tier1_source}_o1
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DLEVEL=-O1
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier1/${tier1_source}.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/tier1_${tier1_source}_o1_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_tier1_${tier1_source}_o1
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tier1_${tier1_source}_o1_linked.kr32
                    -DEXPECT_EXIT=0
                    -DEXPECT_OUTPUT=${tier1_expect_output}
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_tier1_${tier1_source}_o1 PROPERTIES
            DEPENDS krc_link_tier1_${tier1_source}_o1)
        krc_executed_rows_end(KR32)
    endif()

endforeach()

# Tier 2 -- the C++ core: classes, single inheritance, virtual dispatch. KR32-only,
# because the plan's tier table gives Tier 2 to KR32 for v1.0 and these fixtures need
# the C++ ABI that KR16 defers.
foreach(tier2_source IN ITEMS classes inheritance virtual new_delete templates lambdas constexpr2)
    add_test(NAME krc_link_tier2_${tier2_source}
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier2/${tier2_source}.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/tier2_${tier2_source}_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_tier2_${tier2_source}
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tier2_${tier2_source}_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_tier2_${tier2_source} PROPERTIES
            DEPENDS krc_link_tier2_${tier2_source})
        krc_executed_rows_end(KR32)
    endif()
endforeach()

# The same tier-2 programs at -O1. ADR 0049 requires the suite at both levels, and
# these were the last ones outside it: they exercise the vtable, the EH region table
# and the C++ temporary paths, which is where a pass that moved a value across a
# landing pad or a call would show. Running them is the measurement that decides
# whether -O1 is trustworthy for C++; it is not an assumption.
foreach(tier2_source IN ITEMS classes inheritance virtual new_delete templates lambdas constexpr2)
    add_test(NAME krc_link_tier2_${tier2_source}_o1
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DLEVEL=-O1
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier2/${tier2_source}.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/tier2_${tier2_source}_o1_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_tier2_${tier2_source}_o1
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tier2_${tier2_source}_o1_linked.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_tier2_${tier2_source}_o1 PROPERTIES
            DEPENDS krc_link_tier2_${tier2_source}_o1)
        krc_executed_rows_end(KR32)
    endif()
endforeach()

# A member call on a temporary. This was a diagnostic fixture until the temporary path
# stopped requiring a declared zero-argument constructor; it is a behaviour fixture now,
# because the expectation it encoded *was* the defect.
add_test(NAME krc_link_member_call_on_temporary
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/member_call_on_temporary.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/member_call_on_temporary_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_member_call_on_temporary
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/member_call_on_temporary_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_member_call_on_temporary PROPERTIES
        DEPENDS krc_link_member_call_on_temporary)
    krc_executed_rows_end(KR32)
endif()

# C++ debug parity. The other debug fixtures link and stop; this one reads the records
# back and requires the class's methods and type to be named, which is what "parity for
# C and C++" means in the M8 checklist.
add_test(NAME krc_link_debug_cxx_class
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_cxx_class.cpp
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
add_test(NAME krc_debug_cxx_class
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_linked.kr32)
set_tests_properties(krc_debug_cxx_class PROPERTIES
    PASS_REGULAR_EXPRESSION "function Counter::add"
    DEPENDS krc_link_debug_cxx_class)

# A class's field layout must survive into the image, not only its method names. The
# member record is what a debugger reads to show `value_` inside a `Counter`.
add_test(NAME krc_debug_cxx_members
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_linked.kr32)
set_tests_properties(krc_debug_cxx_members PROPERTIES
    PASS_REGULAR_EXPRESSION "member value_ offset=0 type=i32"
    DEPENDS krc_link_debug_cxx_class)

# A local's record: name, frame offset, type and size. This is what a debugger reads to
# show `counter` while stopped in main.
add_test(NAME krc_debug_cxx_variables
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_linked.kr32)
set_tests_properties(krc_debug_cxx_variables PROPERTIES
    PASS_REGULAR_EXPRESSION "variable main\\.counter offset=8 type=Counter"
    DEPENDS krc_link_debug_cxx_class)

# A line record maps an address to a source line. Line records are the largest part of
# an image and were the only kind the dump never printed, so nothing asserted them.
add_test(NAME krc_debug_cxx_lines
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_linked.kr32)
set_tests_properties(krc_debug_cxx_lines PROPERTIES
    PASS_REGULAR_EXPRESSION "source=0 line=15"
    DEPENDS krc_link_debug_cxx_class)

# FileOpen.cpp opens the host's native file dialog, so it links and cannot be run
# automatically: the dialog blocks waiting for input, which was measured rather than
# assumed. It reached the syntax-only list because it was recorded as failing on an
# implicit declaration of sys_open_dialog; that function is declared in stdio.h and
# implemented in fileio.s, and the file links.
add_test(NAME krc_link_FileOpen
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/corpus/extracted/tier2/FileOpen.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/FileOpen_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)

# The C half of "the debugger works for C and C++". krc_link_debug_struct only linked,
# so nothing had ever asserted that a C struct's fields and a C local reach KDBG.
add_test(NAME krc_debug_c_struct
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_struct_linked.kr32)
set_tests_properties(krc_debug_c_struct PROPERTIES
    PASS_REGULAR_EXPRESSION "member b offset=4 type=i32"
    DEPENDS krc_link_debug_struct)
add_test(NAME krc_debug_c_variable
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_struct_linked.kr32)
set_tests_properties(krc_debug_c_variable PROPERTIES
    PASS_REGULAR_EXPRESSION "variable main\\.pair offset=8 type=Pair"
    DEPENDS krc_link_debug_struct)

# docs/symbols.md states that a `Line` record exists only while an instruction is at
# the line, and that a line whose code a pass removed is absent rather than mapped
# onto a neighbour. At -O1 that is observable: E5 eliminates the single-`br` block a
# `continue;` or `break;` lowers to, so both jump lines lose their address while the
# statements around them keep theirs. The -O0 twin pins that the level, not the
# fixture, is what removes them.
add_test(NAME krc_link_debug_folded_lines_o0
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DLEVEL=-O0
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_folded_lines.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_folded_lines_o0_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
add_test(NAME krc_link_debug_folded_lines_o1
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DLEVEL=-O1
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_folded_lines.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_folded_lines_o1_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
add_test(NAME krc_debug_o0_jump_only_lines
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DIMAGE=${KRC_TEST_OUTPUT_DIR}/debug_folded_lines_o0_linked.kr32
            -DSOURCE=debug_folded_lines.c
            -DPRESENT_LINES=17,19,25,27
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckLineRecords.cmake)
set_tests_properties(krc_debug_o0_jump_only_lines PROPERTIES
    DEPENDS krc_link_debug_folded_lines_o0)
add_test(NAME krc_debug_o1_jump_only_lines
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DIMAGE=${KRC_TEST_OUTPUT_DIR}/debug_folded_lines_o1_linked.kr32
            -DSOURCE=debug_folded_lines.c
            -DABSENT_LINES=17,25
            -DPRESENT_LINES=19,27
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckLineRecords.cmake)
set_tests_properties(krc_debug_o1_jump_only_lines PROPERTIES
    DEPENDS krc_link_debug_folded_lines_o1)

# The same assertions on images compiled at -O1 (docs/plan-o1-debugger.md W3a).
# Optimisation must not cost the debugger its records: function, member, variable, type
# and line data have to survive it. Each twin links its own image at -O1 rather than
# reusing the default-level one, because the optimised image is the subject.
#
# The names twin is here and the paths twin is not: `krld --source-root` rewrites source
# paths after code generation, so a level cannot change that answer, and a twin would
# assert nothing new. The name twin can fail, because level-specific code can drop a
# function record.
add_test(NAME krc_link_debug_cxx_class_o1
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DLEVEL=-O1
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_cxx_class.cpp
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_o1_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
add_test(NAME krc_debug_cxx_class_o1
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_o1_linked.kr32)
set_tests_properties(krc_debug_cxx_class_o1 PROPERTIES
    PASS_REGULAR_EXPRESSION "function Counter::add"
    DEPENDS krc_link_debug_cxx_class_o1)
add_test(NAME krc_debug_cxx_members_o1
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_o1_linked.kr32)
set_tests_properties(krc_debug_cxx_members_o1 PROPERTIES
    PASS_REGULAR_EXPRESSION "member value_ offset=0 type=i32"
    DEPENDS krc_link_debug_cxx_class_o1)
add_test(NAME krc_debug_cxx_variables_o1
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_o1_linked.kr32)
set_tests_properties(krc_debug_cxx_variables_o1 PROPERTIES
    PASS_REGULAR_EXPRESSION "variable main\\.counter offset=8 type=Counter"
    DEPENDS krc_link_debug_cxx_class_o1)
add_test(NAME krc_debug_cxx_lines_o1
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_cxx_class_o1_linked.kr32)
set_tests_properties(krc_debug_cxx_lines_o1 PROPERTIES
    PASS_REGULAR_EXPRESSION "source=0 line=15"
    DEPENDS krc_link_debug_cxx_class_o1)
add_test(NAME krc_link_debug_struct_o1
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DLEVEL=-O1
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_struct.c
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_struct_o1_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
add_test(NAME krc_debug_c_struct_o1
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_struct_o1_linked.kr32)
set_tests_properties(krc_debug_c_struct_o1 PROPERTIES
    PASS_REGULAR_EXPRESSION "member b offset=4 type=i32"
    DEPENDS krc_link_debug_struct_o1)
add_test(NAME krc_debug_c_variable_o1
    COMMAND $<TARGET_FILE:krc> --dump-symbols
            ${KRC_TEST_OUTPUT_DIR}/debug_struct_o1_linked.kr32)
set_tests_properties(krc_debug_c_variable_o1 PROPERTIES
    PASS_REGULAR_EXPRESSION "variable main\\.pair offset=8 type=Pair"
    DEPENDS krc_link_debug_struct_o1)
add_test(NAME krc_debug_names_o1
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DLEVEL=-O1
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/debug_names.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DIO=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/fileio.s
            -DEH=${PROJECT_SOURCE_DIR}/targets/kr32/runtime/eh.s
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/debug_names_o1.kr32
            "-DEXPECT=function Widget::Widget;function Widget::~Widget;function Widget::size;function Widget::doubled;function Counter::bump;function Counter::value;function helper"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDebugNames.cmake)

# The two invariants a debugger's answer depends on (W3b), over a corpus image at -O1:
# every line address inside some function, and every variable inside the frame its
# function claims. The image is the tier-1 printf program linked with the staged
# runtime, which the -O1 execution test already builds -- 10,081 lines and 693
# variables, so a defect has somewhere to show up.
add_test(NAME krc_debug_invariants_o1
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DIMAGE=${KRC_TEST_OUTPUT_DIR}/tier1_printf_o1_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDebugInvariants.cmake)
set_tests_properties(krc_debug_invariants_o1 PROPERTIES
    DEPENDS krc_link_tier1_printf_o1)

# Copy construction of a class that declares a destructor and an explicit constructor.
# This shape selected the wrong constructor (arity alone matched `explicit Counter(int)`),
# and once the copy path was taken it skipped destructor registration, so two objects ran
# one destructor. Both are pinned here.
add_test(NAME krc_link_copy_with_destructor
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/copy_with_destructor.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/copy_with_destructor_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_copy_with_destructor
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/copy_with_destructor_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_copy_with_destructor PROPERTIES
        DEPENDS krc_link_copy_with_destructor)
    krc_executed_rows_end(KR32)
endif()


# An empty tuple as a local. Its record is the empty primary, which declares no
# constructor of its own; the call used to bind to the partial specialisation's pattern
# constructor, which is only ever declared, so the image failed with
# `undefined symbol 'tuple_ctor_0_value'`.
add_test(NAME krc_link_empty_tuple_local
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/empty_tuple_local.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/empty_tuple_local_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_empty_tuple_local
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/empty_tuple_local_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_empty_tuple_local PROPERTIES
        DEPENDS krc_link_empty_tuple_local)
    krc_executed_rows_end(KR32)
endif()


# A character literal has the type char in C++ and a character constant has the type int in
# C. Both are asserted at compile time and checked at run time, because the typing change
# that made `make_tuple(41, 'a')` deduce `tuple<int, char>` is otherwise exercised only
# indirectly by the tier2 fixture. The C case asserts against sizeof(int) rather than a
# literal: int is two bytes on KR16 and four on KR32.
# Per-element parameter widths. Every expanded parameter of a pack function template used
# to take the head element's type, so a value wider than the head was narrowed silently.
# These cases have to run: a compile-only test cannot see a narrowed value.
# A value template parameter deduced from an argument. These have to run: the previous
# behaviour was a compile error, so only an executed image proves the binding has the right
# value rather than merely the right shape.
# The four shapes the value-parameter deduction has to handle: by value, through a pointer,
# across two parameters, and alongside a pack. Run, not merely compiled -- a wrong binding is
# a wrong number, which only an executed image can see.
add_test(NAME krc_link_nontype_deduction_shapes
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nontype_deduction_shapes.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nontype_deduction_shapes_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_nontype_deduction_shapes
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/nontype_deduction_shapes_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_nontype_deduction_shapes PROPERTIES
        DEPENDS krc_link_nontype_deduction_shapes)
    krc_executed_rows_end(KR32)
endif()


add_test(NAME krc_link_nontype_deduction
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nontype_deduction.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nontype_deduction_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_nontype_deduction
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/nontype_deduction_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_nontype_deduction PROPERTIES
        DEPENDS krc_link_nontype_deduction)
    krc_executed_rows_end(KR32)
endif()


add_test(NAME krc_link_make_tuple_widths
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/make_tuple_widths.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/make_tuple_widths_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_make_tuple_widths
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/make_tuple_widths_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_make_tuple_widths PROPERTIES
        DEPENDS krc_link_make_tuple_widths)
    krc_executed_rows_end(KR32)
endif()


add_test(NAME krc_link_char_literal_type
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/char_literal_type.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/char_literal_type_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_char_literal_type
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/char_literal_type_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_char_literal_type PROPERTIES
        DEPENDS krc_link_char_literal_type)
    krc_executed_rows_end(KR32)
endif()


add_test(NAME krc_link_char_literal_type_c
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/char_literal_type_c.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/char_literal_type_c_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_char_literal_type_c
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/char_literal_type_c_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_char_literal_type_c PROPERTIES
        DEPENDS krc_link_char_literal_type_c)
    krc_executed_rows_end(KR32)
endif()


# `make_tuple` returns a tuple by value from a function template whose signature carries
# the class template's pack. It works because the parser no longer emits a space before
# the ellipsis in an expression template-id, the pack's element types are bound, and a
# constructor call records the type it resolved to for code generation.
add_test(NAME krc_link_make_tuple
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/make_tuple.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/make_tuple_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_make_tuple
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/make_tuple_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_make_tuple PROPERTIES
        DEPENDS krc_link_make_tuple)
    krc_executed_rows_end(KR32)
endif()

# <vector>: element insertion and removal. `insert` shifts the elements at and
# after the position by assignment and grows with reserve; `erase` shifts the
# survivors down and destroys each removed element exactly once. The fixture
# counts a record element's constructions, assignments and destructors, so a
# raw field copy or a missing destructor fails it, and it checks both a middle
# insert and the reallocation of a full vector.
add_test(NAME krc_link_vector_insert_erase
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/vector_insert_erase.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/vector_insert_erase_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_vector_insert_erase
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/vector_insert_erase_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_vector_insert_erase PROPERTIES
        DEPENDS krc_link_vector_insert_erase)
    krc_executed_rows_end(KR32)
endif()

# The same fixture on KR232: libc_full supplies malloc/free, and the link is
# larger than a 16-bit branch reaches, so every unit is built with --far-calls.
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_vector_insert_erase_kr232
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/vector_insert_erase.cpp
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DFAR_CALLS=1
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_vector_insert_erase_kr232
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# The growth slice of <vector>: `at` checked access, `resize` (value- and
# fill-initialised), zero-argument `emplace_back`, and the fill and range
# `insert` forms. The fixture counts a record element's constructions,
# assignments and destructors, so a raw field copy, a missing destructor or an
# out-of-place append fails it, and it checks fill/range insert against
# repeated single inserts and the reallocation of a full vector. It calls `at`,
# so on KR232 the exception runtime is linked even though it never throws.
add_test(NAME krc_link_vector_resize_emplace_insert
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/vector_resize_emplace_insert.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/vector_resize_emplace_insert_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_vector_resize_emplace_insert
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/vector_resize_emplace_insert_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_vector_resize_emplace_insert PROPERTIES
        DEPENDS krc_link_vector_resize_emplace_insert)
    krc_executed_rows_end(KR32)
endif()
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_vector_resize_emplace_insert_kr232
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/vector_resize_emplace_insert.cpp
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DEXTRA_FAR=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/eh.s
                -DFAR_CALLS=1
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_vector_resize_emplace_insert_kr232
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# The bound-checked accessor's error path: `at` throws `std::out_of_range` on a
# bad index for both the mutable and the const receiver, the handler hierarchy
# (out_of_range, logic_error, exception) catches it, and the vector is usable
# afterwards. `operator[]` stays unchecked, so it has no out-of-range result to
# observe. A program that can throw links the exception runtime on both targets.
add_test(NAME krc_link_vector_at_out_of_range
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/vector_at_out_of_range.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/vector_at_out_of_range_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_vector_at_out_of_range
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/vector_at_out_of_range_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_vector_at_out_of_range PROPERTIES
        DEPENDS krc_link_vector_at_out_of_range)
    krc_executed_rows_end(KR32)
endif()
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_vector_at_out_of_range_kr232
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/vector_at_out_of_range.cpp
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DEXTRA_FAR=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/eh.s
                -DFAR_CALLS=1
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_vector_at_out_of_range_kr232
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# The <string> mutation and search slice: `push_back`, `pop_back`, the three
# `find` overloads with `npos`, and `compare`. The fixture keeps the expected
# bytes in `strcmp` comparisons because comparing a string with a prvalue
# std::string operand is a separate open IRGen defect.
add_test(NAME krc_link_string_mutation_search
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/string_mutation_search.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/string_mutation_search_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_string_mutation_search
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/string_mutation_search_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_string_mutation_search PROPERTIES
        DEPENDS krc_link_string_mutation_search)
    krc_executed_rows_end(KR32)
endif()
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_string_mutation_search_kr232
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/string_mutation_search.cpp
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DFAR_CALLS=1
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_string_mutation_search_kr232
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# The target macro names the target being compiled for. It was once recorded here as
# missing because a probe used the uppercase spelling; the descriptor defines "__kr32__"
# and "__kr16__". This fixture fails to compile if neither is defined, so a descriptor
# that loses its macro cannot pass silently.
add_test(NAME krc_link_target_macro
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/target_macro.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/target_macro_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_target_macro
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/target_macro_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_target_macro PROPERTIES
        DEPENDS krc_link_target_macro)
    krc_executed_rows_end(KR32)
endif()


# A nested function-like macro invocation expands its argument before substitution, so
# DOUBLE(DOUBLE(10)) is 40. Stringize and paste keep the raw argument, which is the part
# of substitution that must not pre-expand.
add_test(NAME krc_link_nested_macro
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/nested_macro.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/nested_macro_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_nested_macro
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/nested_macro_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_nested_macro PROPERTIES
        DEPENDS krc_link_nested_macro)
    krc_executed_rows_end(KR32)
endif()


# An explicit specialization is instantiated for the type it specialises, and a type
# without one still gets the primary. Three guards each rejected specializations before
# this: registration, the arity check, and the binding loop that crashed the compiler.
add_test(NAME krc_link_explicit_specialization
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/explicit_specialization.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/explicit_specialization_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_explicit_specialization
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/explicit_specialization_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_explicit_specialization PROPERTIES
        DEPENDS krc_link_explicit_specialization)
    krc_executed_rows_end(KR32)
endif()


# A member call on a temporary of a variadic class template. The constructor style names
# its class with an identifier carrying template-id labels; ignoring them returned the
# pattern's type, so the instance's methods were never collected.
add_test(NAME krc_link_variadic_temporary
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/variadic_temporary.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/variadic_temporary_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_variadic_temporary
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/variadic_temporary_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_variadic_temporary PROPERTIES
        DEPENDS krc_link_variadic_temporary)
    krc_executed_rows_end(KR32)
endif()


# The determinism tests compile the same input twice and compare the bytes, so they
# cannot run alongside another test that is also invoking the compiler.

# Aggregate returns on KR16 (ADR 0048). The destination travels as a hidden stack argument
# because no general-purpose register is free there.

# make_unique on KR16, which needed aggregate returns to work.

    # G10: `.global` is the spelling the back ends emit; `.globl` is accepted as
    # the alias every other assembler in the family already took.
    add_test(NAME krc_asm_globl_alias
        COMMAND $<TARGET_FILE:krc> image --target=kr32 --entry=entry --flat
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/globl_alias.s"
                -o "${KRC_TEST_OUTPUT_DIR}/globl_alias.bin")
    set_tests_properties(krc_asm_globl_alias PROPERTIES
        PASS_REGULAR_EXPRESSION "linked 1 object")

    # G4: a suffixless -o gets the target's extension, --flat gets .flat, and a
    # suffix naming another target is refused rather than obeyed.
    add_test(NAME krc_image_output_suffix
        COMMAND $<TARGET_FILE:krc> image --target=kr32 --entry=entry --flat
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/globl_alias.s"
                -o "${KRC_TEST_OUTPUT_DIR}/named")
    set_tests_properties(krc_image_output_suffix PROPERTIES
        PASS_REGULAR_EXPRESSION "named\\.flat")

    add_test(NAME krc_image_output_extension
        COMMAND $<TARGET_FILE:krc> image --target=kr32 --entry=entry
                "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/globl_alias.s"
                -o "${KRC_TEST_OUTPUT_DIR}/container")
    set_tests_properties(krc_image_output_extension PROPERTIES
        PASS_REGULAR_EXPRESSION "container\\.kr32")

    # The two link front ends share the linker, so they share its placement and
    # size-report surface: --layout moves .text to the same address, --print-size
    # prints the same lines, and the container bytes match.
    add_test(NAME krc_image_layout_and_print_size_match_krld
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/globl_alias.s
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_image_layout_and_print_size_match_krld
                -P ${CMAKE_CURRENT_SOURCE_DIR}/CheckImageLinkParity.cmake)

    # LNK-01 regression rows (BUILD-INT, accepted LNK-01). The scripts live in
    # krc/tests/cmake/ and need only krc and krld, not a VM executable, so these
    # are unguarded rows and do not change the ExecutedRows count.
    add_test(NAME krc_krld_sym_refusal_writes_nothing
        COMMAND ${CMAKE_COMMAND}
                -DKRLD=$<TARGET_FILE:krld>
                -DKRC=$<TARGET_FILE:krc>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_krld_sym_refusal_writes_nothing
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckSymRefusalOrder.cmake)

    add_test(NAME krc_layout_below_base_is_refused
        COMMAND ${CMAKE_COMMAND}
                -DKRLD=$<TARGET_FILE:krld>
                -DKRC=$<TARGET_FILE:krc>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_layout_below_base_is_refused
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckLayoutBelowBase.cmake)

    add_test(NAME krc_default_link_base_is_0x200
        COMMAND ${CMAKE_COMMAND}
                -DKRLD=$<TARGET_FILE:krld>
                -DKRC=$<TARGET_FILE:krc>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_default_link_base_is_0x200
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckDefaultLinkBase.cmake)

    # LNK-02 regression rows (BUILD-INT, accepted LNK-02): a single -o with
    # multiple -c/-S inputs must be refused without output, and krc / krc image /
    # krld share the Q5 exit-status convention. Both rows need only krc and krld.
    add_test(NAME krc_one_output_multiple_inputs_refused
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_one_output_multiple_inputs_refused
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckOneOutputMultipleInputs.cmake)

    add_test(NAME krc_exit_code_convention
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_exit_code_convention
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckExitCodeConvention.cmake)

    # LNK-03 Low-sweep row (BUILD-INT, accepted LNK-03): --base=0/empty --entry=/
    # --json misuse are usage errors, and default_sysroot prefers the layout
    # beside the executable over the baked build-tree path.
    add_test(NAME krc_tool_low_sweep
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_tool_low_sweep
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckToolLowSweep.cmake)

    # H5: one committed listing per target, rebuilt from that target's runtime
    # source and compared byte for byte. Editing the committed listing by hand
    # fails here, which is what makes it a description of the machine rather than
    # a note somebody once wrote down.
    foreach(listing_target IN ITEMS  kr32 kr216 kr232)
        add_test(NAME krc_listing_drift_${listing_target}
            COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DTARGET=${listing_target}
                -DSOURCE=${PROJECT_SOURCE_DIR}/targets/${listing_target}/runtime/crt0.s
                -DEXPECT=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/listing/${listing_target}-crt0.lst
                -DWORK=${KRC_TEST_OUTPUT_DIR}/listing-${listing_target}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckListingDrift.cmake)
    endforeach()
    # H2/H3: a listing is a file, and its name follows D5. Three rows, one per
    # naming rule: bare -l beside the source, -l with an explicit name, and -c -l
    # with an output name, which takes the output name plus .lst.
    add_test(NAME krc_list_names_beside_source
        COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            # Each listing row owns its work directory: the compiler derives the
            # listing's name inside the directory it runs in, so one shared
            # directory would let a concurrent row remove or rewrite its output.
            -DWORK=${KRC_TEST_OUTPUT_DIR}/listing-names
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/globl_alias.s
            "-DARGS=-l;--target=kr32"
            -DEXPECT_FILE=${KRC_TEST_OUTPUT_DIR}/listing-names/globl_alias.lst
            "-DEXPECT_TEXT=; target kr32"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckListing.cmake)

    add_test(NAME krc_list_honours_explicit_name
        COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DWORK=${KRC_TEST_OUTPUT_DIR}/listing-explicit
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/globl_alias.s
            "-DARGS=-l;named.lst;--target=kr32"
            -DEXPECT_FILE=${KRC_TEST_OUTPUT_DIR}/listing-explicit/named.lst
            "-DEXPECT_TEXT=entry:"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckListing.cmake)

    # H2: the linked listing is the composed document. The addresses are the ones
    # the linker placed, not offsets, and the header says which base that is.
    add_test(NAME krc_list_linked_image
        COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DWORK=${KRC_TEST_OUTPUT_DIR}/listing-linked
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/globl_alias.s
            "-DARGS=image;--target=kr32;--entry=entry;-o;app.kr32;-l"
            -DEXPECT_FILE=${KRC_TEST_OUTPUT_DIR}/listing-linked/app.kr32.lst
            "-DEXPECT_TEXT=linked image, base"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckListing.cmake)
    add_test(NAME krc_list_takes_the_output_name
        COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DWORK=${KRC_TEST_OUTPUT_DIR}/listing-output
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate.c
            "-DARGS=-c;-l;-o;prog.kr32;--target=kr32"
            -DEXPECT_FILE=${KRC_TEST_OUTPUT_DIR}/listing-output/prog.kr32.lst
            "-DEXPECT_TEXT=; target kr32"
            -P ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/CheckListing.cmake)

    # krc-test-compiler: examples/krc-test-compiler.c is a krc-only example, so
    # every row compiles it with krc, never a host compiler. The program and the
    # KR32 runtime are each built at -O0 and -O1, giving four images; all four
    # are executed and the assembly each one emits must be byte-identical. That
    # makes the example an optimiser regression for both halves at once rather
    # than a smoke test. Every run uses the same guest argument names, so the
    # argument comments in the four outputs also match.
    set(test_compiler_suffixes)
    foreach(test_compiler_combo IN ITEMS o0-o0 o1-o0 o0-o1 o1-o1 o2-o0 o2-o1)
        string(REPLACE "-" ";" test_compiler_parts "${test_compiler_combo}")
        list(GET test_compiler_parts 0 test_compiler_program)
        list(GET test_compiler_parts 1 test_compiler_runtime)
        if(test_compiler_program STREQUAL "o1")
            set(test_compiler_program_flag "-O1")
        else()
            set(test_compiler_program_flag "-O0")
        endif()
        if(test_compiler_runtime STREQUAL "o1")
            set(test_compiler_libc ${PROJECT_SOURCE_DIR}/targets/kr32/runtime/libc.c)
            set(test_compiler_libc_level "-O1")
        else()
            set(test_compiler_libc ${KRC_STAGE_RUNTIME}/libkrcrt.kro)
            set(test_compiler_libc_level "")
        endif()
        set(test_compiler_suffix prog_${test_compiler_program}_rt_${test_compiler_runtime})
        list(APPEND test_compiler_suffixes "${test_compiler_suffix}")
        set(test_compiler_program_flag_${test_compiler_suffix} "${test_compiler_program_flag}")
        set(test_compiler_libc_${test_compiler_suffix} "${test_compiler_libc}")
        set(test_compiler_libc_level_${test_compiler_suffix} "${test_compiler_libc_level}")
    endforeach()

    foreach(test_compiler_suffix IN LISTS test_compiler_suffixes)
        add_test(NAME krc_link_test_compiler_${test_compiler_suffix}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCE=${PROJECT_SOURCE_DIR}/examples/krc-test-compiler.c
                    -DLIBC=${test_compiler_libc_${test_compiler_suffix}}
                    -DLIBC_LEVEL=${test_compiler_libc_level_${test_compiler_suffix}}
                    -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                    -DLEVEL=${test_compiler_program_flag_${test_compiler_suffix}}
                    -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/test_compiler_${test_compiler_suffix}_linked.kr32
                    -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    endforeach()

    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        foreach(test_compiler_suffix IN LISTS test_compiler_suffixes)
            krc_configure_fs_root(test_compiler_${test_compiler_suffix})
            set(test_compiler_root_${test_compiler_suffix} "${KRC_FS_ROOT}")
            file(COPY
                 "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/krc-test-compiler-input.c"
                 DESTINATION "${KRC_FS_ROOT}")
            add_test(NAME krc_run_test_compiler_${test_compiler_suffix}
                COMMAND ${CMAKE_COMMAND}
                        -DVM=${KRC_KR32_VM}
                        -DIMAGE=${KRC_TEST_OUTPUT_DIR}/test_compiler_${test_compiler_suffix}_linked.kr32
                        -DFS_ROOT=${KRC_FS_ROOT}
                        "-DARGS=krc-test-compiler-input.c;-o;compiled.s"
                        -DEXPECT_EXIT=0
                        "-DEXPECT_OUTPUT=wrote compiled[.]s"
                        -DEXPECT_FILE=${KRC_FS_ROOT}/compiled.s
                        "-DEXPECT_FILE_TEXT=[.]global fact"
                        -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
            set_tests_properties(krc_run_test_compiler_${test_compiler_suffix} PROPERTIES
                DEPENDS krc_link_test_compiler_${test_compiler_suffix})
        endforeach()
        # The program-only and runtime-only rows are compared against the baseline
        # that uses neither -O1, so each half's contribution is pinned separately.
        foreach(test_compiler_suffix IN LISTS test_compiler_suffixes)
            if(NOT test_compiler_suffix STREQUAL "prog_o0_rt_o0" AND
               NOT test_compiler_suffix MATCHES "^prog_o2_")
                add_test(NAME krc_test_compiler_${test_compiler_suffix}_matches_baseline
                    COMMAND ${CMAKE_COMMAND} -E compare_files
                            ${test_compiler_root_prog_o0_rt_o0}/compiled.s
                            ${test_compiler_root_${test_compiler_suffix}}/compiled.s)
                set_tests_properties(
                    krc_test_compiler_${test_compiler_suffix}_matches_baseline PROPERTIES
                    DEPENDS "krc_run_test_compiler_prog_o0_rt_o0;krc_run_test_compiler_${test_compiler_suffix}")
            endif()
        endforeach()
        krc_executed_rows_end(KR32)
    endif()

    # The example games. Each source is compiled and linked by krc for KR32 and
    # then run with a scripted session; no host compiler sees them. The games
    # seed themselves with a constant, so the hand and galaxy are the same on
    # every run and the input file pins the commands, not the cards.
    foreach(game IN ITEMS tictactoe blackjack startrek)
        add_test(NAME krc_link_${game}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCE=${PROJECT_SOURCE_DIR}/examples/${game}.cpp
                    -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                    -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                    -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/game_${game}.kr32
                    -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    endforeach()

    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_tictactoe
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/game_tictactoe.kr32
                    -DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/games/tictactoe.txt
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=The computer wins[.].*Thanks for playing[.]"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_tictactoe PROPERTIES DEPENDS krc_link_tictactoe)

        add_test(NAME krc_run_blackjack
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/game_blackjack.kr32
                    -DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/games/blackjack.txt
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=Bet doubled to .20[.]00.*Dealer busts[.] You win[.]"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_blackjack PROPERTIES DEPENDS krc_link_blackjack)

        add_test(NAME krc_run_startrek
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/game_startrek.kr32
                    -DINPUT_FILE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/games/startrek.txt
                    -DMAX_STEPS=50000000
                    -DEXPECT_EXIT=0
                    "-DEXPECT_OUTPUT=Klingons remaining 20.*Status report.*Shields now at 100.*You have resigned"
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_startrek PROPERTIES DEPENDS krc_link_startrek)
        krc_executed_rows_end(KR32)
    endif()

    # krc-test-compiler on KR232. The VM gives a guest no files and no command
    # line, so the example's console mode reads this source and prints the
    # assembly to the console. The emulator queues only 16 input bytes, which is
    # exactly the source below; KR16 and KR216 cannot link the compiler at all.
    if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_test_compiler_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${PROJECT_SOURCE_DIR}/examples/krc-test-compiler.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DFAR_CALLS=1
                    "-DINPUT=int f(){}"
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_test_compiler_kr232
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=global f"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

        add_test(NAME krc_run_startrek_kr232
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${PROJECT_SOURCE_DIR}/examples/startrek.kr232.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DFAR_CALLS=1
                    -DMAX_STEPS=5000000
                    "-DINPUT=xxx"
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/startrek_kr232
                    -DEXPECT_EXIT=0
                    "-DEXPECT_TRANSCRIPT=Super Star Trek"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
        krc_executed_rows_end(KR232)
    endif()

    # A class declared in a header with its members defined in another
    # translation unit. The caller must see the declarations and link to the
    # out-of-line definitions.
    add_test(NAME krc_link_cross_tu_member_declaration
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_member/main.cpp
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_member/device.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cross_tu_member.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_cross_tu_member_declaration
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cross_tu_member.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cross_tu_member_declaration PROPERTIES
            DEPENDS krc_link_cross_tu_member_declaration)
        krc_executed_rows_end(KR32)
    endif()

    # A polymorphic class declared in a header, implemented in a second
    # translation unit, and used through a base pointer in a third.
    add_test(NAME krc_link_cross_tu_virtual_dispatch
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_virtual/main.cpp
                -DEXTRA_SOURCES=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/cpp/cross_tu_virtual/sensor.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cross_tu_virtual.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_cross_tu_virtual_dispatch
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cross_tu_virtual.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_cross_tu_virtual_dispatch PROPERTIES
            DEPENDS krc_link_cross_tu_virtual_dispatch)
        krc_executed_rows_end(KR32)
    endif()

    # The multi-file OO game, driven by its 4096-byte script. The script runs
    # every computer report, scans, damage, shields, navigation and weapons.
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_startrekng_kr32_script
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM_TARGET=kr32
                    -DRUN_MAIN=main_script.cpp
                    -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/examples/startrekng
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/startrekng_kr32
                    -DKRC_STAGE_RUNTIME=${KRC_STAGE_RUNTIME}
                    -DVM=${KRC_KR32_VM}
                    -DMAX_STEPS=50000000
                    "-DEXPECT=Mission ended"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunStartrekng.cmake)
        krc_executed_rows_end(KR32)
    endif()
    if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_startrekng_kr232_script
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM_TARGET=kr232
                    -DRUN_MAIN=main_script.cpp
                    -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/examples/startrekng
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/startrekng_kr232
                    -DVM=${KRC_KR232_VM}
                    -DMAX_STEPS=200000000
                    "-DEXPECT=Mission ended"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunStartrekng.cmake)
        krc_executed_rows_end(KR232)
    endif()

    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_startrekng_kr32_o2_script
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM_TARGET=kr32
                    -DLEVEL=-O2
                    -DRUN_MAIN=main_script.cpp
                    -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/examples/startrekng
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/startrekng_kr32_o2
                    -DKRC_STAGE_RUNTIME=${KRC_STAGE_RUNTIME}
                    -DVM=${KRC_KR32_VM}
                    -DMAX_STEPS=50000000
                    "-DEXPECT=Mission ended"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunStartrekng.cmake)
        krc_executed_rows_end(KR32)
    endif()
    if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_startrekng_kr232_o2_script
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM_TARGET=kr232
                    -DLEVEL=-O2
                    -DRUN_MAIN=main_script.cpp
                    -DSOURCE_DIR=${PROJECT_SOURCE_DIR}/examples/startrekng
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/startrekng_kr232_o2
                    -DVM=${KRC_KR232_VM}
                    -DMAX_STEPS=200000000
                    "-DEXPECT=Mission ended"
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunStartrekng.cmake)
        krc_executed_rows_end(KR232)
    endif()

# By-value aggregate argument ownership (ADR 0066): the caller copy-constructs the
# parameter object exactly once, the callee owns it and destroys it at exit, the
# argument source stays untouched, and a prvalue argument is elided. One source
# runs on KR32, KR232 and KR216; KR16 links it by the same rule as the other
# aggregate fixtures.
add_test(NAME krc_link_aggregate_argument_ownership
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_argument_ownership.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/aggregate_argument_ownership_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_aggregate_argument_ownership
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/aggregate_argument_ownership_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_aggregate_argument_ownership PROPERTIES
        DEPENDS krc_link_aggregate_argument_ownership)
    krc_executed_rows_end(KR32)
endif()


if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_aggregate_argument_ownership_kr232
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_argument_ownership.cpp
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_aggregate_argument_ownership_kr232
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

if(KRC_KR216_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR216_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_aggregate_argument_ownership_kr216
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR216_VM}
                -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/aggregate_argument_ownership.cpp
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_aggregate_argument_ownership_kr216
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
    krc_executed_rows_end(KR216)
endif()

# A global's address must be its type's alignment: a `double` after a `char`
# global is the interior case, and the section base counts too, so a fixed
# `.align 4` plus a four-aligned `.data` base fails even when the padding is
# right. The fixture tests the address low bits at run time on every target that
# has a 64-bit float. KR16 is absent because floating point is deferred there.
add_test(NAME krc_link_global_alignment
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_alignment.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/global_alignment_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_global_alignment
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/global_alignment_linked.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_global_alignment PROPERTIES
        DEPENDS krc_link_global_alignment)
    krc_executed_rows_end(KR32)
endif()
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_global_alignment_kr232
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_alignment.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_global_alignment_kr232
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()
if(KRC_KR216_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR216_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_global_alignment_kr216
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR216_VM}
                -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/global_alignment.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_global_alignment_kr216
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
    krc_executed_rows_end(KR216)
endif()

# SYS 64, the family millisecond sleep (ADR 0081). The guest API is
# `void sleep(unsigned long milliseconds)` from <stdlib.h>; the host releases the
# CPU for the duration, so the guest retires only the call path. The fixture
# checks sleep(0), sleep(20) and a retired-instruction budget that a guest-side
# spin loop would exceed, and prints "sleep ok". KR32 and KR216 link their usual
# runtime; KR232 is checked on both its full runtime and its minimal kernel
# runtime (libc.c + crt0.s's weak krc_sys_sleep fallback).
add_test(NAME krc_link_kr32_sleep
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/sleep_guest.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/sleep_guest_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr32_sleep
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/sleep_guest_linked.kr32
                -DEXPECT_EXIT=0
                -DEXPECT_OUTPUT=sleep ok
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_kr32_sleep PROPERTIES
        DEPENDS krc_link_kr32_sleep)
    krc_executed_rows_end(KR32)
endif()
if(KRC_KR216_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR216_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr216_sleep
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR216_VM}
                -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/sleep_guest.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_sleep
                -DEXPECT_EXIT=0
                -DEXPECT_TRANSCRIPT=sleep ok
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
    krc_executed_rows_end(KR216)
endif()
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr232_sleep
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/sleep_guest.c
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                -DFAR_CALLS=1
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_sleep
                -DEXPECT_EXIT=0
                -DEXPECT_TRANSCRIPT=sleep ok
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    add_test(NAME krc_run_kr232_sleep_kernel
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/sleep_kernel.c
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc.c
                -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_sleep_kernel
                -DEXPECT_EXIT=0
                -DEXPECT_TRANSCRIPT=sleep ok
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# The common display device on kr32 (docs/display-abi.md, SYS 60): the guest API
# links against the staged runtime (LinkRuntime adds display.kro and
# display_call.s), runs every command wrapper, and the executed row reads its
# console line. The guest's exit status is its failed-check count.
add_test(NAME krc_link_kr32_display
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/guest_display_kr32.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DMAP=${KRC_TEST_OUTPUT_DIR}/guest_display_kr32_linked.map
            "-DEXPECT_MAP=.text.display_puts;.text.main;.text.rand"
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/guest_display_kr32_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr32_display
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/guest_display_kr32_linked.kr32
                -DEXPECT_EXIT=0
                -DEXPECT_OUTPUT=kr32 display ok
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_kr32_display PROPERTIES
        DEPENDS krc_link_kr32_display)
    krc_executed_rows_end(KR32)
endif()

# The cross-VM display ABI edge rules (krcm/docs/display-abi.md §5.2, §6, §8.1): the same
# fixture is built for kr32, kr216 and kr232 and returns its failed-check count, so a
# status that drifts on one machine fails that machine's row.
add_test(NAME krc_link_display_errata_kr32
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/display_errata.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/display_errata_kr32_linked.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_display_errata_kr32
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/display_errata_kr32_linked.kr32
                -DEXPECT_EXIT=0
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_display_errata_kr32 PROPERTIES
        DEPENDS krc_link_display_errata_kr32)
    krc_executed_rows_end(KR32)
endif()

# Register-preservation audit for kr232. The compiler keeps its callee-saved
# homes in R8/R9/R10/R12, and the runtime treats R9/R10 as the set a call must
# preserve,
# so which registers survive each call form is an executed contract rather than a
# comment. Each assembly `main` puts sentinels in those registers, crosses one
# boundary, and compares them afterwards, exiting 42 only when they came back
# unchanged; a failure names the boundary and register in decimal.
#
# One row per form, because each is a different mechanism:
#   direct_call  generated `call rel16` into another translation unit (leaf and
#                nested callee, the external boundary)
#   far_call     the `ld r7,#target; call r7` relaxation and its ownership of R7
#   syscall      the SYS trap frame and the user-mode `__kr232_syscall`
#                trampoline over it, with a trap-9 handler that clobbers R8-R10
#   runtime      fileio/display entries, which push nothing and must not clobber
#                R8-R10
#   exception    throw/catch: the unwinder owns R8-R10 while it runs, and the pad
#                function's prologue/epilogue must keep the caller's R9/R10
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr232_preserve_direct_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/kr232_preserve_direct_call.s
                -DEXTRA=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_preserve_callee.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/kr232_preserve_direct_call
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

    add_test(NAME krc_run_kr232_preserve_far_call
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/kr232_preserve_far_call.s
                -DFAR_CALLS=ON
                -DWORK=${KRC_TEST_OUTPUT_DIR}/kr232_preserve_far_call
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

    add_test(NAME krc_run_kr232_preserve_syscall
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/kr232_preserve_syscall.s
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/syscall.s
                -DWORK=${KRC_TEST_OUTPUT_DIR}/kr232_preserve_syscall
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

    # fileio_full.s provides putchar/krc_sys_write/krc_sys_time; crt0.s's weak
    # __krc_memory_request is overridden by the full runtime's strong one.
    add_test(NAME krc_run_kr232_preserve_runtime
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/kr232_preserve_runtime.s
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DWORK=${KRC_TEST_OUTPUT_DIR}/kr232_preserve_runtime
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

    # eh.s must be assembled without --far-calls: its frame walk keeps R8/R9
    # across `call __krc_eh_lookup`, and the far veneer would clobber R8. The
    # program and the C++ probe are wide because libc_full is larger than rel16.
    add_test(NAME krc_run_kr232_preserve_exception
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/kr232_preserve_exception.s
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                "-DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s;${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_preserve_exception.cpp"
                -DEXTRA_FAR=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/eh.s
                -DFAR_CALLS=1
                -DWORK=${KRC_TEST_OUTPUT_DIR}/kr232_preserve_exception
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# KR32 LL/SC/FENCE assembler and executed atomic surface. The assembler row
# proves the symbolic relocation path; the run rows execute the C11/C++ and
# __builtin_* surface through the runtime on the KR32 VM.
add_test(NAME krc_asm_kr32_atomics
    COMMAND $<TARGET_FILE:krc> image --target=kr32 --entry=entry --flat
            "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/asm/kr32_atomics.s"
            -o "${KRC_TEST_OUTPUT_DIR}/kr32_atomics.kr32")
set_tests_properties(krc_asm_kr32_atomics PROPERTIES
    PASS_REGULAR_EXPRESSION "linked 1 object")
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr32_atomics
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_atomics.kr32
                -DEXPECT_EXIT=7
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_kr32_atomics PROPERTIES
        DEPENDS krc_asm_kr32_atomics)
    krc_executed_rows_end(KR32)
endif()

foreach(atomic_fixture atomic_builtins atomic_llsc_loop atomic_qualifiers atomic_header atomic_pointer atomic_llong atomic_wide_builtins atomic_float atomic_wide_live atomic_aggregate atomic_padding)
    add_test(NAME krc_link_${atomic_fixture}_kr32
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/${atomic_fixture}.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/${atomic_fixture}_kr32.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_${atomic_fixture}_kr32
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/${atomic_fixture}_kr32.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_${atomic_fixture}_kr32 PROPERTIES
            DEPENDS krc_link_${atomic_fixture}_kr32)
        krc_executed_rows_end(KR32)
    endif()
endforeach()

foreach(atomic_fixture atomic_syscall_compile)
    add_test(NAME krc_link_${atomic_fixture}_kr32
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/${atomic_fixture}.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/${atomic_fixture}_kr32.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_${atomic_fixture}_kr32
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/${atomic_fixture}_kr32.kr32
                    -DEXPECT_EXIT=0
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_${atomic_fixture}_kr32 PROPERTIES
            DEPENDS krc_link_${atomic_fixture}_kr32)
        krc_executed_rows_end(KR32)
    endif()
endforeach()

foreach(atomic_fixture cxx_atomic cxx_atomic_aggregate cxx_atomic_long_double kr32_thread atomic_reference)
    add_test(NAME krc_link_${atomic_fixture}_kr32
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/${atomic_fixture}.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/${atomic_fixture}_kr32.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_${atomic_fixture}_kr32
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/${atomic_fixture}_kr32.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_${atomic_fixture}_kr32 PROPERTIES
            DEPENDS krc_link_${atomic_fixture}_kr32)
        krc_executed_rows_end(KR32)
    endif()
endforeach()

# The aggregate atomic surface's rejections. Copy construction and copy
# assignment of std::atomic are deleted for scalar and aggregate instances (the
# copy is selected over the value constructor/assignment by exact type match);
# a fetch operation has no meaning for an aggregate representation; and a
# non-trivially-copyable record is not an atomic value type. The last fixture
# also pins G-224: it instantiates std::atomic<Owned> inside a function, and the
# failed instance's Type/RecordInfo graph is released at teardown (the
# sanitize suite runs this compiler under ASan and would report the leak).
add_test(NAME krc_cxx_atomic_copy_ctor_deleted
    COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krc>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atomic_copy_ctor_deleted.cpp
            "-DEXPECT=call to deleted constructor 'atomic__int::atomic__int'"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

add_test(NAME krc_cxx_atomic_aggregate_copy_ctor_deleted
    COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krc>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atomic_aggregate_copy_ctor_deleted.cpp
            "-DEXPECT=call to deleted constructor 'atomic__Pair::atomic__Pair'"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

# Copy assignment is diagnosed by code generation, which is why these checks
# compile to objects.
add_test(NAME krc_cxx_atomic_copy_assign_deleted
    COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krc>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atomic_copy_assign_deleted.cpp
            -DOBJECT=${KRC_TEST_OUTPUT_DIR}/atomic_copy_assign_deleted.kro
            "-DEXPECT=call to deleted assignment operator 'atomic__int::operator='"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

add_test(NAME krc_cxx_atomic_aggregate_copy_assign_deleted
    COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krc>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atomic_aggregate_copy_assign_deleted.cpp
            -DOBJECT=${KRC_TEST_OUTPUT_DIR}/atomic_aggregate_copy_assign_deleted.kro
            "-DEXPECT=call to deleted assignment operator 'atomic__Pair::operator='"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

add_test(NAME krc_c_atomic_aggregate_fetch_rejected
    COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krc>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atomic_aggregate_fetch.c
            "-DEXPECT=atomic fetch builtin '__atomic_fetch_add' requires an integer, floating or pointer pointee"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

add_test(NAME krc_cxx_atomic_nontrivial_aggregate_rejected
    COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krc>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atomic_nontrivial_aggregate.cpp
            "-DEXPECT=atomic builtin '__atomic_load_n' does not support 'struct Owned'"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

# A user-provided copy constructor is non-trivial, so std::atomic<UserCopy> is
# rejected; a deleted copy constructor or a converting member is accepted (see
# test_sema.cpp and cxx_atomic_aggregate.cpp).
add_test(NAME krc_cxx_atomic_user_copy_rejected
    COMMAND ${CMAKE_COMMAND}
            -DEXE=$<TARGET_FILE:krc>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/atomic_user_copy_rejected.cpp
            "-DEXPECT=atomic builtin '__atomic_load_n' does not support 'struct UserCopy'"
            -P ${PROJECT_SOURCE_DIR}/cmake/CheckDiagnostic.cmake)

# G-227: data member access on a record returned by a call reads the returned
# value's temporary. The C fixture covers a direct call, a nested member and
# the C11 atomic_load macro (a call returning the aggregate image); the C++
# fixture adds a member call, a member call on a call-result base, a
# reference-returning call (read and write reach the referent) and a member
# store through a returned temporary.
add_test(NAME krc_link_record_return_member_kr32
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/record_return_member.c
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/record_return_member_kr32.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_record_return_member_kr32
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/record_return_member_kr32.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_record_return_member_kr32 PROPERTIES
        DEPENDS krc_link_record_return_member_kr32)
    krc_executed_rows_end(KR32)
endif()

add_test(NAME krc_link_cxx_record_return_member_kr32
    COMMAND ${CMAKE_COMMAND}
            -DKRC=$<TARGET_FILE:krc>
            -DKRLD=$<TARGET_FILE:krld>
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cxx_record_return_member.cpp
            -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
            -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
            -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/cxx_record_return_member_kr32.kr32
            -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_cxx_record_return_member_kr32
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/cxx_record_return_member_kr32.kr32
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_cxx_record_return_member_kr32 PROPERTIES
        DEPENDS krc_link_cxx_record_return_member_kr32)
    krc_executed_rows_end(KR32)
endif()

# Review #2/#6: the KR216 CMP immediate sign-encoding regression. A word in
# 0xFF80..0xFFFF is compared as its signed #imm8 spelling, so the encoder must
# choose 0xC9 (CMP Rd,#s8) for negative values rather than 0xCA (CMP Rd,#u8).
# Baseline krc exits 1 on this fixture; the fixed compiler returns 42.
if(KRC_KR216_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR216_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr216_cmp_immediate
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR216_VM}
                -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/cmp_immediate_kr216.c
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_cmp_immediate
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
    krc_executed_rows_end(KR216)
endif()

# Review #3: KR32 allocation homes. The fixture pins parameter homes across
# reassignment, values crossing branches/loops without calls, values crossing a
# call (callee-saved R8-R10 or frame), and caller-saved refusal across calls.
# Run at -O0, -O1 and -O2: the coalescing/cross-block policy is gated by level.
foreach(alloc_level IN ITEMS o2 o1 o0)
    if(alloc_level STREQUAL "o2")
        set(alloc_suffix "")
        set(alloc_flag "-O2")
    elseif(alloc_level STREQUAL "o1")
        set(alloc_suffix "_o1")
        set(alloc_flag "-O1")
    else()
        set(alloc_suffix "_o0")
        set(alloc_flag "-O0")
    endif()
    add_test(NAME krc_link_kr32_allocation_homes${alloc_suffix}
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr32_allocation_homes.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DLEVEL=${alloc_flag}
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_allocation_homes${alloc_suffix}.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_kr32_allocation_homes${alloc_suffix}
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_allocation_homes${alloc_suffix}.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_kr32_allocation_homes${alloc_suffix} PROPERTIES
            DEPENDS krc_link_kr32_allocation_homes${alloc_suffix})
        krc_executed_rows_end(KR32)
    endif()
endforeach()

# New review #1/#3: KR232 constant-offset GEP loads fold into [Rb+d] and
# allocated homes feed loads/ALU/compare/store operands directly. The fixture
# reads through frame, global, loaded-pointer, alloca, short and signed-byte
# member offsets plus threaded arithmetic; exit 42 means all values matched.
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr232_folded_addressing
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr232_folded_addressing.c
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                -DFAR_CALLS=1
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_folded_addressing
                -DEXPECT_EXIT=42
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# Members.cpp review #2: KR32 member addressing. Constant-offset and zero-offset
# member GEPs fold into [Rb+disp] for loads and stores instead of materialising
# ADD addresses; the fixture exits 42 at O0, O1 and O2.
foreach(member_level IN ITEMS o2 o1 o0)
    if(member_level STREQUAL "o2")
        set(member_suffix "")
        set(member_flag "-O2")
    elseif(member_level STREQUAL "o1")
        set(member_suffix "_o1")
        set(member_flag "-O1")
    else()
        set(member_suffix "_o0")
        set(member_flag "-O0")
    endif()
    add_test(NAME krc_link_kr32_member_offsets${member_suffix}
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/kr32_member_offsets.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DLEVEL=${member_flag}
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_member_offsets${member_suffix}_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
        krc_executed_rows_begin()
        add_test(NAME krc_run_kr32_member_offsets${member_suffix}
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_member_offsets${member_suffix}_linked.kr32
                    -DEXPECT_EXIT=42
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_kr32_member_offsets${member_suffix} PROPERTIES
            DEPENDS krc_link_kr32_member_offsets${member_suffix})
        krc_executed_rows_end(KR32)
    endif()
endforeach()

# Members.cpp review #4/#5: the full members example under KR232 exercises the
# folded member addresses, pointer-home coalescing and the new block layout; its
# transcript is checked alongside exit 0.
if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    add_test(NAME krc_run_kr232_members
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${PROJECT_SOURCE_DIR}/examples/members.cpp
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                -DFAR_CALLS=1
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_members
                -DEXPECT_EXIT=0
                -DEXPECT_TRANSCRIPT=List contents: 10 20 30
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# ---------------------------------------------------------------------------
# Shared family heap: KR32, KR216 and KR232 run the same
# targets/common/runtime/heap.inc over the linker's __heap_start..__heap_end.
# The fixtures pin the byte-level contracts the three targets share: an 8-byte
# header (4 on KR216) with 8-byte requests (2 on KR216), split remainders,
# left/right/both coalescing, top absorption, and `_heapwalk` accounting for
# the free list and the separate top region. The KR216 rows already in the
# KR216 block (free list, calloc/realloc, exhaustion, C++, GC pruning) stay as
# the target's original evidence; these rows add the shared-source coverage on
# all three machines.
# ---------------------------------------------------------------------------
if(KRC_KR32_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR32_VM}"))
    krc_executed_rows_begin()
    # family, calloc and exhaustion are the same C fixture on each target.
    foreach(heap_fixture IN ITEMS family calloc exhaustion reuse stress guard free_scaling)
        add_test(NAME krc_link_kr32_shared_heap_${heap_fixture}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/heap_${heap_fixture}.c
                    -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                    -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                    -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_heap_${heap_fixture}_linked.kr32
                    -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
        add_test(NAME krc_run_kr32_shared_heap_${heap_fixture}
            COMMAND ${CMAKE_COMMAND}
                    -DVM=${KRC_KR32_VM}
                    -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_heap_${heap_fixture}_linked.kr32
                    -DEXPECT_EXIT=42
                    -DMAX_STEPS=40000000
                    -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
        set_tests_properties(krc_run_kr32_shared_heap_${heap_fixture} PROPERTIES
            DEPENDS krc_link_kr32_shared_heap_${heap_fixture})
    endforeach()

    # C++ new/delete, vector and string churn on the shared heap.
    add_test(NAME krc_link_kr32_shared_heap_cpp
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/heap_cpp.cpp
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_heap_cpp_linked.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_run_kr32_shared_heap_cpp
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_heap_cpp_linked.kr32
                -DEXPECT_EXIT=42
                -DMAX_STEPS=60000000
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_kr32_shared_heap_cpp PROPERTIES
        DEPENDS krc_link_kr32_shared_heap_cpp)

    # GC pruning: a program that never allocates keeps no allocator text. The
    # KR32 backend puts all of libc's data (including the two allocator statics)
    # in one `.data` section, so this row checks the allocator entry points; the
    # KR216 and KR232 rows additionally check that heap_next/free_head disappear.
    add_test(NAME krc_link_kr32_shared_heap_gc_pruned
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/puts.c
                -DLIBC=${KRC_STAGE_RUNTIME}/libkrcrt.kro
                -DRUNTIME=${KRC_STAGE_RUNTIME}/crt0.s
                -DGC_SECTIONS=ON
                "-DEXPECT_MAP=.text.puts"
                "-DREJECT_MAP=.text.malloc;.text.free;.text.calloc;.text.realloc"
                -DOUTPUT=${KRC_TEST_OUTPUT_DIR}/kr32_heap_gc_pruned.kr32
                -P ${PROJECT_SOURCE_DIR}/cmake/LinkRuntime.cmake)
    add_test(NAME krc_run_kr32_shared_heap_gc_pruned
        COMMAND ${CMAKE_COMMAND}
                -DVM=${KRC_KR32_VM}
                -DIMAGE=${KRC_TEST_OUTPUT_DIR}/kr32_heap_gc_pruned.kr32
                -DEXPECT_EXIT=0
                -P ${PROJECT_SOURCE_DIR}/cmake/RunKr32Image.cmake)
    set_tests_properties(krc_run_kr32_shared_heap_gc_pruned PROPERTIES
        DEPENDS krc_link_kr32_shared_heap_gc_pruned)
    krc_executed_rows_end(KR32)
endif()

if(KRC_KR216_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR216_VM}"))
    krc_executed_rows_begin()
    foreach(heap_fixture IN ITEMS family calloc exhaustion reuse stress guard free_scaling)
        add_test(NAME krc_run_kr216_shared_heap_${heap_fixture}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR216_VM}
                    -DRUNTIME=${PROJECT_SOURCE_DIR}/targets/kr216/runtime
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/heap_${heap_fixture}.c
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr216_shared_heap_${heap_fixture}
                    -DEXPECT_EXIT=42
                    -DMAX_STEPS=20000000
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr216.cmake)
    endforeach()
    krc_executed_rows_end(KR216)
endif()

if(KRC_KR232_VM AND (KRC_VMS_ARE_TARGETS OR EXISTS "${KRC_KR232_VM}"))
    krc_executed_rows_begin()
    foreach(heap_fixture IN ITEMS family calloc exhaustion reuse stress guard free_scaling)
        add_test(NAME krc_run_kr232_shared_heap_${heap_fixture}
            COMMAND ${CMAKE_COMMAND}
                    -DKRC=$<TARGET_FILE:krc>
                    -DKRLD=$<TARGET_FILE:krld>
                    -DVM=${KRC_KR232_VM}
                    -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                    -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/heap_${heap_fixture}.c
                    -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                    -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                    -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                    -DFAR_CALLS=ON
                    -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_shared_heap_${heap_fixture}
                    -DEXPECT_EXIT=42
                    -DMAX_STEPS=40000000
                    -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    endforeach()

    # C++ churn through libc_full's malloc/free.
    add_test(NAME krc_run_kr232_shared_heap_cpp
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/heap_cpp.cpp
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                -DFAR_CALLS=ON
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_shared_heap_cpp
                -DEXPECT_EXIT=42
                -DMAX_STEPS=80000000
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)

    # GC pruning: an image that only prints drops every allocator entry point.
    # The allocator's data globals share libc's single .data section with the
    # standard FILE objects, so GC keeps that section (and those data symbols)
    # even though stdout never calls the allocator; reject the code symbols.
    add_test(NAME krc_run_kr232_shared_heap_gc_pruned
        COMMAND ${CMAKE_COMMAND}
                -DKRC=$<TARGET_FILE:krc>
                -DKRLD=$<TARGET_FILE:krld>
                -DVM=${KRC_KR232_VM}
                -DCRT0=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/crt0.s
                -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/fixtures/c/puts.c
                -DLIBC=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/libc_full.c
                -DEXTRA=${PROJECT_SOURCE_DIR}/targets/kr232/runtime/fileio_full.s
                -DINCLUDE=${KRC_STAGE_SYSROOT}/kr232/include
                -DFAR_CALLS=ON
                -DWORK=${KRC_TEST_OUTPUT_DIR}/krc_run_kr232_shared_heap_gc_pruned
                -DEXPECT_EXIT=0
                "-DEXPECT_TRANSCRIPT=hello from puts"
                "-DEXPECT_MAP=.text.puts"
                "-DREJECT_MAP=.text.malloc;.text.free;.text.calloc;.text.realloc"
                -DMAX_STEPS=5000000
                -P ${PROJECT_SOURCE_DIR}/cmake/BuildAndRunKr232.cmake)
    krc_executed_rows_end(KR232)
endif()

# Report the executed-row total; errors if a VM-backed row was dropped from a
# merged-root or VM-configured build, warns for a standalone configure.
krc_report_executed_rows()

# Rows measured at >=60 s on the x64 sanitizer host, minus the named kept
# representatives in scripts/extended-tests-policy.json. The names live in one
# reviewable list, maintained from CTest cost data by
# scripts/update-extended-tests.ps1; the `extended` label applies on every host
# and full/nightly gates include every row. Only this directory's tests are
# labelled here (krc_ and krld_); debugger and vm/kr232 read the same list for
# their own prefixes.
set(KR_X64_EXTENDED_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/x64-extended-tests.txt")
if(EXISTS "${KR_X64_EXTENDED_FILE}")
    file(STRINGS "${KR_X64_EXTENDED_FILE}" KR_X64_EXTENDED_TESTS)
    foreach(_kr_x64_extended_test IN LISTS KR_X64_EXTENDED_TESTS)
        if(_kr_x64_extended_test MATCHES "^(krc_|krld_)")
            if(TEST ${_kr_x64_extended_test})
                set_property(TEST ${_kr_x64_extended_test} APPEND PROPERTY LABELS "extended")
            else()
                message(WARNING "x64-extended list names unknown krc test '${_kr_x64_extended_test}'")
            endif()
        endif()
    endforeach()
endif()

# Rows measured at >=60 s on the ARM64 sanitizer host (bitwhiz) at 0545a83
# after the x64 `extended` rows are removed, minus the same named kept
# representatives. The names live in one reviewable list so the routine gate
# and its row-count section stay in step; `-Full` / nightly gates include every row.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    set(KR_ARM64_EXTENDED_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/arm64-extended-tests.txt")
    if(EXISTS "${KR_ARM64_EXTENDED_FILE}")
        file(STRINGS "${KR_ARM64_EXTENDED_FILE}" KR_ARM64_EXTENDED_TESTS)
        foreach(_kr_arm64_extended_test IN LISTS KR_ARM64_EXTENDED_TESTS)
            if(_kr_arm64_extended_test MATCHES "^(krc_|krld_)")
                if(TEST ${_kr_arm64_extended_test})
                    set_property(TEST ${_kr_arm64_extended_test} APPEND PROPERTY LABELS "arm64-extended")
                else()
                    message(WARNING "arm64-extended list names unknown krc test '${_kr_arm64_extended_test}'")
                endif()
            endif()
        endforeach()
    endif()
endif()
