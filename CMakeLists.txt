cmake_minimum_required(VERSION 3.28)

# The merged KR tree: one configure builds the host layer (krcm) and the compiler
# (krc). Components are directories the registry names; each one also builds
# standalone with its own project() so a component change can be checked without
# the whole tree.
project(kr VERSION 0.2.0 LANGUAGES CXX)

# The canonical place for the current executables: a Release build puts the five
# shipped binaries in bin/ and a Debug build puts them in bin/debug/, so "the
# build's binaries" is always under the repository root rather than a configuration
# directory deep in build/.
set(KR_BIN_DIR "${CMAKE_SOURCE_DIR}/bin" CACHE PATH
    "Where a Release build places the current executables")
set(KR_ROOT_DIR "${CMAKE_SOURCE_DIR}")


# MSVC embeds the build time in objects, archives and PE headers by default, so two
# builds of the same source differ. /Brepro makes those fields content-derived; the
# release verifier compares two builds byte for byte (migration.md P6).
if(MSVC)
    add_compile_options(/Brepro)
    add_link_options(/Brepro)
    string(APPEND CMAKE_STATIC_LINKER_FLAGS " /Brepro")
endif()
include(CTest)
include(cmake/KrLayout.cmake)

# ASan/UBSan is a whole-configure switch: the instrumented static libraries need
# the instrumented runtime at every link, including the links of targets whose
# component did not opt in itself. The flags are global here and duplicated by
# krc_apply_sanitizers(), which is harmless.
if(KRC_SANITIZE)
    if(MSVC)
        message(FATAL_ERROR
            "KRC_SANITIZE is supported on GCC/Clang only (use the Linux sanitize preset; "
            "the Windows dev host has no x64 MSVC ASan runtime and MSVC has no UBSan; "
            "see docs/sanitizer-platform-gap.md)")
    endif()
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

# The compiler's executed rows run the in-tree VM executables. The entries are
# generator expressions, resolved when the tests are generated; the krc suite
# treats a non-path entry as configured (KRC_VMS_ARE_TARGETS).
# (KRC_BUILD_TESTS is declared by the krc component, so this is not gated on it:
# an empty entry simply registers no executed row.)
set(KRC_VMS_ARE_TARGETS ON CACHE BOOL "" FORCE)
if(KR_WITH_KR32)
    set(KRC_KR32_VM "$<TARGET_FILE:kr32>" CACHE FILEPATH "" FORCE)
endif()
if(KR_WITH_KR216)
    set(KRC_KR216_VM "$<TARGET_FILE:kr216>" CACHE FILEPATH "" FORCE)
endif()
if(KR_WITH_KR232)
    set(KRC_KR232_VM "$<TARGET_FILE:kr232>" CACHE FILEPATH "" FORCE)
    set(KRC_KR232_BLANK_IMAGE
        "${CMAKE_BINARY_DIR}/vm/kr232/fixtures/blank-flip.kr232"
        CACHE FILEPATH "" FORCE)
endif()

foreach(component IN LISTS KR_COMPONENTS)
    add_subdirectory("${component}")
endforeach()

# The cross-VM uniformity matrix (gaps.md G-212): same family surface, names and
# diagnostics on all three machines.
if(TARGET kr32 AND TARGET kr216 AND TARGET kr232)
    add_test(NAME family_uniformity
        COMMAND ${CMAKE_COMMAND}
                -DKR32=$<TARGET_FILE:kr32>
                -DKR216=$<TARGET_FILE:kr216>
                -DKR232=$<TARGET_FILE:kr232>
                -P "${KR_ROOT_DIR}/cmake/CheckFamilyUniformity.cmake")
    set_tests_properties(family_uniformity PROPERTIES LABELS "integration")
endif()

# The surviving vendored copies must not drift (gaps.md G-202): the components keep
# standalone-build copies, this row keeps them one version.
add_test(NAME third_party_consistency
    COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${CMAKE_SOURCE_DIR}
            -P "${KR_ROOT_DIR}/cmake/CheckThirdPartyConsistency.cmake")
set_tests_properties(third_party_consistency PROPERTIES LABELS "integration")

# The default presets fill their collection: Release -> bin/, Debug -> bin/debug/.
# Check builds (clang, sanitizer) set KR_BIN_COLLECT=OFF so they never overwrite it.
option(KR_BIN_COLLECT "Copy the shipped executables into the tree bin/ collections" ON)
if(KR_BIN_COLLECT)
# The collections stage the staged target sysroot, so they depend on every target
# that writes into it (the collections must not copy a partially staged tree).
set(_kr_bin_deps kr32 kr216 kr232 krc krld)
foreach(_kr_staged IN ITEMS krc_target_runtime_kr32 krc_target_runtime_kr232 krc_target_runtime_kr216)
    if(TARGET ${_kr_staged})
        list(APPEND _kr_bin_deps ${_kr_staged})
    endif()
endforeach()
add_custom_target(kr_bin ALL
    COMMAND ${CMAKE_COMMAND}
            -DCONFIG=$<CONFIG>
            "-DSOURCES=$<TARGET_FILE:kr32>;$<TARGET_FILE:kr216>;$<TARGET_FILE:kr232>;$<TARGET_FILE:krc>;$<TARGET_FILE:krld>"
            "-DBIN_DIR=${KR_BIN_DIR}"
            "-DSYSROOT=${KRC_SYSROOT}"
            "-DKRC_TARGETS=${CMAKE_SOURCE_DIR}/krc/targets"
            -P "${KR_ROOT_DIR}/cmake/CopyConfigBinaries.cmake"
    DEPENDS ${_kr_bin_deps}
    VERBATIM)
endif()

# Deleting a VM component must fail the configure rather than silently shrinking
# the compiler's executed suite into a green subset (migration §7.4).
if(KRC_BUILD_TESTS)
    foreach(_kr_vm IN ITEMS kr32 kr216 kr232)
        if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vm/${_kr_vm}/CMakeLists.txt" AND
           NOT TARGET ${_kr_vm})
            message(FATAL_ERROR
                "the ${_kr_vm} component is in the tree but not built; the compiler's executed rows require all three VMs")
        endif()
    endforeach()
endif()

# The release archive carries the contracts and the licence set beside the
# binaries (migration.md P6). The install is flat, so the source tree's relative
# links are normalized at install time: links between installed documents become
# basenames, and links to anything else become "(source tree: path)" references.
set(KR_DOC_INSTALL_FILES
    "LICENSE"
    "THIRD_PARTY_NOTICES.md"
    "README.md"
    "migration.md"
    "cli-contract.md"
    "gaps.md"
    "docs/dbg-command.md"
    "vm/kr32/docs/KR32ProgrammersReference.md"
    "vm/kr232/docs/KR232ProgrammersReference.md"
    "vm/kr216/docs/KR216ProgrammersReference.md"
    "krc/docs/KrcKrldUserGuide.md"
    "debugger/docs/KRDbgUserGuide.md"
    "debugger/docs/http-debug-api.md")
set(_kr_doc_install_paths)
foreach(_kr_doc IN LISTS KR_DOC_INSTALL_FILES)
    list(APPEND _kr_doc_install_paths "${CMAKE_CURRENT_SOURCE_DIR}/${_kr_doc}")
endforeach()
install(FILES ${_kr_doc_install_paths}
    DESTINATION "share/doc/kr"
    COMPONENT docs)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/InstallDocs.cmake.in"
    "${CMAKE_BINARY_DIR}/InstallDocs.cmake"
    @ONLY)
install(SCRIPT "${CMAKE_BINARY_DIR}/InstallDocs.cmake" COMPONENT docs)

# The release archive is built from the installed prefix, while the source
# checkout may carry legacy CRLF text (`core.autocrlf=true` on the main working
# tree) or tracked LF text (a fresh worktree). Fold every installed text asset
# to LF at install time so the archive bytes are identical across checkout EOL
# states: headers (including the generated version stamp), the sysroot sources,
# presenter text and docs (docs are link-rewritten and folded above;
# re-normalizing is harmless). Binary assets (.kro, .ttf, host
# executables/archives) are skipped. CMake-generated package files under
# lib/cmake keep CMake's own output here (CRLF on Windows, already independent
# of checkout EOL) and release.ps1/release.sh fold them to LF while packing the archive.
# This runs after all component installs; it is part of a full install.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/cmake/InstallTextAssets.cmake.in"
    "${CMAKE_BINARY_DIR}/InstallTextAssets.cmake"
    @ONLY)
install(SCRIPT "${CMAKE_BINARY_DIR}/InstallTextAssets.cmake")

# The installed docs are verified as a row: every link resolves to an installed
# document, both rewrite forms are present, and every file is LF. Only a
# multi-config generator needs the --config argument at install time.
if(CMAKE_CONFIGURATION_TYPES)
    set(_kr_docs_install_config "$<CONFIG>")
else()
    set(_kr_docs_install_config "")
endif()
add_test(NAME docs_install_links
    COMMAND ${CMAKE_COMMAND}
        -DBUILD_DIR=${CMAKE_BINARY_DIR}
        -DWORK=${CMAKE_BINARY_DIR}/docs-install-check
        -DCONFIG=${_kr_docs_install_config}
        -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
        -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CheckInstalledDocs.cmake")
set_tests_properties(docs_install_links PROPERTIES LABELS "integration")
