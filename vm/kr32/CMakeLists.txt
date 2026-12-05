cmake_minimum_required(VERSION 3.28)
project(kr32 VERSION 0.3.0 LANGUAGES CXX)

option(KR32_BUILD_TESTS "Build tests" ON)
option(KR32_EMBED_OS "Embed the default KR32OS BIOS and kernel" ON)
option(KR32_WARNINGS_AS_ERRORS "Treat compile-time warnings as errors" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(GNUInstallDirs)

# In the merged tree the host layer and the compiler are in-tree targets. A
# standalone configure of this component finds their packages instead.
if(NOT TARGET krcm::display)
    find_package(krcm CONFIG REQUIRED)
endif()
if(NOT TARGET krc::toolchain)
    find_package(krc-toolchain CONFIG REQUIRED)
endif()

# The OS images are a build product: kr32os/build.ps1 or build.sh compiles the
# guest OS with krc and links the containers, and tools/embed_os turns them into
# generated/os/embedded_os.cpp.
option(KR32_CHECK_OS_IMAGES "Rebuild the OS images and require reproducible bytes" ON)
option(KR32_WITH_PRESENTER "Build the host display on krcm::presenter" ON)
set(KRG_KRC "" CACHE FILEPATH "krc executable used to build the OS images")
set(KRG_KRLD "" CACHE FILEPATH "krld executable (resolved with krc)")
set(KRG_TOOLCHAIN "krc" CACHE STRING "Program build path: krc (this tree has one path)")
set_property(CACHE KRG_TOOLCHAIN PROPERTY STRINGS krc)
if(NOT KRG_TOOLCHAIN STREQUAL "krc")
  message(FATAL_ERROR
    "KRG_TOOLCHAIN must be 'krc' in this tree: guest code here is built by krc")
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/KrGuest.cmake")
set(KR32_KRC_DEPENDENCY "")
if(TARGET krc)
    # Merged-tree build: the guest toolchain is the compiler in this configure.
    set(KRG_KRC "$<TARGET_FILE:krc>")
    set(KRG_KRLD "$<TARGET_FILE:krld>")
    set(KR32_KRC_DEPENDENCY krc)
    set(KR32_IN_TREE_KRC ON)
else()
    set(KRG_LEGACY_KRC "${KR32_KRC}")
    set(KRG_LEGACY_KRLD "${KR32_KRLD}")
    if(KR32_EMBED_OS)
        krguest_find_toolchain()
    endif()
endif()

# The staged target sysroot and runtime: the in-tree krc registers the same two
# cache paths, so the OS build and the test-image tool read them without an
# installed package.
if((KR32_EMBED_OS OR KR32_BUILD_TESTS) AND NOT KRC_SYSROOT)
    message(FATAL_ERROR
        "KRC_SYSROOT is not set: the in-tree krc did not register its staged sysroot. "
        "Configure krc before this component (the merged root does).")
endif()
if(KRC_SYSROOT)
    message(STATUS "KR32: KRC_SYSROOT=${KRC_SYSROOT}")
endif()
if(KRC_KR32_RUNTIME_DIR)
    message(STATUS "KR32: KRC_KR32_RUNTIME_DIR=${KRC_KR32_RUNTIME_DIR}")
endif()

add_library(kr32_warnings INTERFACE)
if(MSVC)
    target_compile_options(kr32_warnings INTERFACE /W4 /permissive- /Zc:__cplusplus /utf-8)
    if(KR32_WARNINGS_AS_ERRORS)
        target_compile_options(kr32_warnings INTERFACE /WX)
    endif()
    target_compile_options(kr32_warnings INTERFACE
        /experimental:deterministic
        "/pathmap:${PROJECT_SOURCE_DIR}=/src")
else()
    target_compile_options(kr32_warnings INTERFACE -Wall -Wextra -Wpedantic -ffp-contract=off)
    if(KR32_WARNINGS_AS_ERRORS)
        target_compile_options(kr32_warnings INTERFACE -Werror)
    endif()
    target_compile_options(kr32_warnings INTERFACE
        "-ffile-prefix-map=${PROJECT_SOURCE_DIR}=/src"
        "-fdebug-prefix-map=${PROJECT_SOURCE_DIR}=/src")
endif()

function(kr32_add_library name)
    add_library(${name} STATIC ${ARGN})
    target_include_directories(${name} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    target_link_libraries(${name} PRIVATE kr32_warnings)
    target_compile_features(${name} PUBLIC cxx_std_20)
endfunction()

kr32_add_library(kr32_core src/core/encoding.cpp src/core/machine.cpp src/core/devices.cpp)
add_library(kr32::core ALIAS kr32_core)
set_target_properties(kr32_core PROPERTIES EXPORT_NAME core)

kr32_add_library(kr32_container src/container/container.cpp)
target_link_libraries(kr32_container PUBLIC kr32_core)

kr32_add_library(kr32_dis src/dis/disassembler.cpp)
target_link_libraries(kr32_dis PUBLIC kr32_core kr32_container)

kr32_add_library(kr32_host src/vm/host.cpp src/vm/display_bridge.cpp)
# The host serves the common display device (SYS 60): the device model, the
# command dispatcher and the line editor are the shared krc-display library. The
# canonical-block marshalling lives in display_bridge.cpp so the debugger adapter
# serves SYS 60 through the same code.
target_link_libraries(kr32_host PUBLIC kr32_core krcm::display)

# The built-in debugger is gone; fault_report stays because the trap rows get
# their labels and unwinding from it (migration P2.3).
kr32_add_library(kr32_debug src/debug/debug.cpp src/debug/fault_report.cpp)
target_link_libraries(kr32_debug PUBLIC kr32_core kr32_container kr32_host)

kr32_add_library(kr32_vm src/vm/vm.cpp)
target_link_libraries(kr32_vm PUBLIC kr32_core kr32_host kr32_container)

set(KR32_OS_IMAGE_DIR "${CMAKE_CURRENT_BINARY_DIR}/os-images")
if(KR32_EMBED_OS)
    file(GLOB_RECURSE KR32_OS_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/*.c"
        "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/*.h"
        "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/*.s"
        "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/*.S"
        "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/*.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/*.ps1"
        "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/*.sh")
    set(KR32_OS_IMAGES
        "${KR32_OS_IMAGE_DIR}/bios.kr32"
        "${KR32_OS_IMAGE_DIR}/kernel.kr32")
    if(WIN32)
        find_program(KR32_PWSH NAMES pwsh powershell)
        if(NOT KR32_PWSH)
            message(FATAL_ERROR
                "no PowerShell was found to run kr32os/build.ps1, which builds the "
                "embedded OS images with ${KRG_KRC}")
        endif()
        add_custom_command(
            OUTPUT ${KR32_OS_IMAGES}
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${KR32_OS_IMAGE_DIR}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${KR32_OS_IMAGE_DIR}"
            COMMAND "${KR32_PWSH}" -NoProfile -ExecutionPolicy Bypass
                    -File "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/build.ps1"
                    -Krc "${KRG_KRC}" -Out "${KR32_OS_IMAGE_DIR}"
            DEPENDS ${KR32_OS_SOURCES} ${KR32_KRC_DEPENDENCY}
            COMMENT "Building KR32OS images with ${KRG_KRC}"
            VERBATIM)
    else()
        add_custom_command(
            OUTPUT ${KR32_OS_IMAGES}
            COMMAND ${CMAKE_COMMAND} -E rm -rf "${KR32_OS_IMAGE_DIR}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${KR32_OS_IMAGE_DIR}"
            COMMAND ${CMAKE_COMMAND} -E env
                    "KRC=${KRG_KRC}" "KR32OS_BUILD_DIR=${KR32_OS_IMAGE_DIR}"
                    bash "${CMAKE_CURRENT_SOURCE_DIR}/kr32os/build.sh"
            DEPENDS ${KR32_OS_SOURCES} ${KR32_KRC_DEPENDENCY}
            COMMENT "Building KR32OS images with ${KRG_KRC}"
            VERBATIM)
    endif()
endif()
set(KR32_EMBEDDED_OS_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/os")
set(KR32_EMBEDDED_OS_SOURCE "${KR32_EMBEDDED_OS_DIR}/embedded_os.cpp")
file(MAKE_DIRECTORY "${KR32_EMBEDDED_OS_DIR}")

add_executable(kr32_embed_os tools/embed_os/main.cpp)
target_compile_features(kr32_embed_os PRIVATE cxx_std_20)

set(KR32_EMBED_OS_ARGS --output "${KR32_EMBEDDED_OS_SOURCE}")
set(KR32_EMBED_OS_DEPENDS kr32_embed_os)
if(KR32_EMBED_OS)
    list(APPEND KR32_EMBED_OS_ARGS
        --bios "${KR32_OS_IMAGE_DIR}/bios.kr32"
        --kernel "${KR32_OS_IMAGE_DIR}/kernel.kr32")
    list(APPEND KR32_EMBED_OS_DEPENDS ${KR32_OS_IMAGES})
else()
    list(APPEND KR32_EMBED_OS_ARGS --empty)
endif()
add_custom_command(
    OUTPUT "${KR32_EMBEDDED_OS_SOURCE}"
    COMMAND kr32_embed_os ${KR32_EMBED_OS_ARGS}
    DEPENDS ${KR32_EMBED_OS_DEPENDS}
    COMMENT "Generating embedded KR32OS images"
    VERBATIM)
kr32_add_library(kr32_os_images "${KR32_EMBEDDED_OS_SOURCE}")

if(KR32_BUILD_TESTS)
    add_executable(kr32_krc_image tools/krc_image/main.cpp)
    target_link_libraries(kr32_krc_image PRIVATE krc::toolchain kr32_warnings)
    target_compile_features(kr32_krc_image PRIVATE cxx_std_20)
    target_compile_definitions(kr32_krc_image PRIVATE
        KRC_SYSROOT="${KRC_SYSROOT}"
        KRC_KR32_RUNTIME_DIR="${KRC_KR32_RUNTIME_DIR}"
        KR32_GUEST_INCLUDE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/include")
    if(TARGET krc_stage_sysroot)
        add_dependencies(kr32_krc_image krc_stage_sysroot)
    endif()
    if(TARGET krc_target_runtime_kr32)
        add_dependencies(kr32_krc_image krc_target_runtime_kr32)
    endif()
    set(KR32_TEST_IMAGE_DIR "${PROJECT_BINARY_DIR}/test-images")
    file(MAKE_DIRECTORY "${KR32_TEST_IMAGE_DIR}")
    add_custom_target(kr32_test_images ALL
        COMMENT "Building the krc test images")
    function(kr32_add_test_image name source cxx)
        set(image "${KR32_TEST_IMAGE_DIR}/${name}.kr32")
        set(arguments --source "${source}" --output "${image}")
        if(cxx)
            list(APPEND arguments --cxx)
        endif()
        add_custom_command(
            OUTPUT "${image}"
            COMMAND kr32_krc_image ${arguments}
            DEPENDS kr32_krc_image "${source}"
            COMMENT "Building test image ${name}.kr32"
            VERBATIM)
        add_custom_target("${name}_image" DEPENDS "${image}")
        add_dependencies(kr32_test_images "${name}_image")
    endfunction()

    function(kr32_add_mixed_test_image name c_source asm_source)
        set(image "${KR32_TEST_IMAGE_DIR}/${name}.kr32")
        add_custom_command(
            OUTPUT "${image}"
            COMMAND kr32_krc_image --source "${c_source}" --asm-source "${asm_source}"
                    --output "${image}"
            DEPENDS kr32_krc_image "${c_source}" "${asm_source}"
            COMMENT "Building test image ${name}.kr32"
            VERBATIM)
        add_custom_target("${name}_image" DEPENDS "${image}")
        add_dependencies(kr32_test_images "${name}_image")
    endfunction()
endif()

# The surface-2 application: krcm::app_entry owns main(), the VM fills typed
# options, and the engine, the commands and the OS-image path are linked behind it.
# The KDBG adapter belongs to the machine it debugs: it links kr32::core and its
# container/disassembler targets, and is defined before the executable that hosts it.
add_subdirectory(src/adapter)

# The in-VM debugger: the shared embedded entry compiled with only this machine's
# adapter. The VM executable links it for the `dbg` command.
if(KR_WITH_DEBUGGER)
    add_library(kr32_embed STATIC
        "${CMAKE_CURRENT_SOURCE_DIR}/../../debugger/apps/demo/main.cpp")
    target_include_directories(kr32_embed PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/../../debugger/include")
    target_compile_definitions(kr32_embed PRIVATE KRDBG_HAVE_KR32=1)
    target_link_libraries(kr32_embed PRIVATE
        krdbg_kr32 krdbg_ui krdbg_host ${KRDBG_PLATFORM_TARGET}
        krc::toolchain krdbg_warnings kr32_warnings)
endif()

add_library(kr32_app STATIC
    src/app.cpp
    src/commands.cpp
    src/display.cpp
    src/input_encoding.cpp
    src/vm_run.cpp
)
target_include_directories(kr32_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_include_directories(kr32_app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(kr32_app PUBLIC
    kr32_core
    kr32_container
    kr32_dis
    kr32_debug
    kr32_vm
    kr32_os_images
    kr32_warnings
    krcm::app
    krcm::presenter)

if(KR32_WITH_PRESENTER)
    target_compile_definitions(kr32_app PRIVATE KR32_HAS_PRESENTER=1)
else()
    target_compile_definitions(kr32_app PRIVATE KR32_HAS_PRESENTER=0)
endif()

add_executable(kr32 src/entry.cpp)
target_link_libraries(kr32 PRIVATE krcm::app_entry kr32_app)
target_compile_features(kr32 PRIVATE cxx_std_20)

if(KR_WITH_DEBUGGER)
    target_compile_definitions(kr32_app PRIVATE KR32_WITH_DEBUGGER=1)
    target_include_directories(kr32_app PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../debugger/include")
    target_link_libraries(kr32_app PUBLIC kr32_embed)
endif()

if(KR32_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

install(TARGETS kr32 RUNTIME DESTINATION bin)
