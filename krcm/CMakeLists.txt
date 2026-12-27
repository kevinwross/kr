cmake_minimum_required(VERSION 3.28)
project(krcm VERSION 0.2.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
# Vendored copies of the root cmake modules, so a krcm-only checkout configures
# standalone. CheckThirdPartyConsistency keeps the copies identical to the root
# files.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/CompilerWarnings.cmake)
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/Sanitizers.cmake)

option(KRC_BUILD_TESTS "Build the krcm test rows" ON)
option(KRC_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer (GCC/Clang)" OFF)
if(WIN32)
    set(KRC_PRESENTER_SDL2_DEFAULT OFF)
else()
    set(KRC_PRESENTER_SDL2_DEFAULT ON)
endif()
option(KRC_PRESENTER_SDL2 "Build the presenter's SDL2 window backend" ${KRC_PRESENTER_SDL2_DEFAULT})

# `krcm::display` is the shared host display device and framebuffer core
# (docs/display-abi.md). It depends only on the standard library, so a VM or a
# debugger links it without the compiler.
add_library(krcm_display STATIC
    src/display/display_service.cpp
    src/display/surface.cpp
    src/display/text_display.cpp
)
add_library(krcm::display ALIAS krcm_display)
set_target_properties(krcm_display PROPERTIES
    OUTPUT_NAME krcm-display
    EXPORT_NAME display
)
target_include_directories(krcm_display PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(krcm_display PUBLIC cxx_std_20)
krc_apply_warnings(krcm_display)
krc_apply_sanitizers(krcm_display)

# `krcm::presenter` is the shared host presenter (ADR 0074): a neutral event loop
# over one window, presenting either a VM's committed frame through a FrameView
# or a krcm::display::TextDisplay, with the dirty-cell diff, aspect fit and the
# package's own bitmap font. The null window is always built; exactly one platform
# backend is added, Win32 on Windows and SDL2 on Linux.
set(KRC_PRESENTER_BACKEND null)
set(_krcm_presenter_sources
    src/presenter/content.cpp
    src/presenter/frame.cpp
    src/presenter/glyphs.cpp
    src/presenter/presenter.cpp
    src/presenter/text_window.cpp
    src/presenter/window.cpp
    src/presenter/window_null.cpp)
set(_krcm_presenter_link_libraries krcm::display)
set(_krcm_presenter_installable OFF)
if(WIN32)
    if(KRC_PRESENTER_SDL2)
        message(FATAL_ERROR
            "KRC_PRESENTER_SDL2=ON is not supported on Windows: the presenter uses "
            "the Win32 backend and ships no SDL2 DLL (ADR 0074). Configure with "
            "-DKRC_PRESENTER_SDL2=OFF.")
    endif()
    list(APPEND _krcm_presenter_sources src/presenter/window_win32.cpp)
    list(APPEND _krcm_presenter_link_libraries user32 gdi32)
    set(KRC_PRESENTER_BACKEND win32)
    set(_krcm_presenter_installable ON)
elseif(KRC_PRESENTER_SDL2)
    find_package(SDL2 CONFIG QUIET)
    if(NOT TARGET SDL2::SDL2)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(KRC_PRESENTER_PKG_SDL2 REQUIRED IMPORTED_TARGET sdl2)
        add_library(SDL2::SDL2 INTERFACE IMPORTED)
        set_target_properties(SDL2::SDL2 PROPERTIES
            INTERFACE_LINK_LIBRARIES PkgConfig::KRC_PRESENTER_PKG_SDL2)
    endif()
    list(APPEND _krcm_presenter_sources src/presenter/window_sdl2.cpp)
    list(APPEND _krcm_presenter_link_libraries SDL2::SDL2)
    set(KRC_PRESENTER_BACKEND sdl2)
    set(_krcm_presenter_installable ON)
else()
    message(STATUS
        "KRC_PRESENTER_SDL2=OFF: krcm-presenter is null-only and is not installed. "
        "The installed Linux package always carries the SDL2 backend (ADR 0074); "
        "install libsdl2-dev to build it.")
endif()

add_library(krcm_presenter STATIC ${_krcm_presenter_sources})
add_library(krcm::presenter ALIAS krcm_presenter)
set_target_properties(krcm_presenter PROPERTIES
    OUTPUT_NAME krcm-presenter
    EXPORT_NAME presenter
)
target_include_directories(krcm_presenter PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(krcm_presenter PUBLIC ${_krcm_presenter_link_libraries})
target_compile_features(krcm_presenter PUBLIC cxx_std_20)
if(WIN32)
    target_compile_definitions(krcm_presenter PRIVATE KRC_PRESENTER_HAS_WIN32=1)
elseif(KRC_PRESENTER_SDL2)
    target_compile_definitions(krcm_presenter PRIVATE KRC_PRESENTER_HAS_SDL2=1)
endif()
krc_apply_warnings(krcm_presenter)
krc_apply_sanitizers(krcm_presenter)
message(STATUS "krcm-presenter: ${KRC_PRESENTER_BACKEND} window backend")

# `krcm::vmcli` is the header-only `krvm surface 1` model (ADR 0074): the option
# tables, the strict parser, the generated help and the schema document.
add_library(krcm_vmcli INTERFACE)
add_library(krcm::vmcli ALIAS krcm_vmcli)
set_target_properties(krcm_vmcli PROPERTIES EXPORT_NAME vmcli)
target_include_directories(krcm_vmcli INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(krcm_vmcli INTERFACE cxx_std_20)
# Surface 2 (`cli-contract.md`): the family command and option model, the strict
# parser, the help text and the schema document. Data and pure functions only;
# the driver that owns main() is krcm::app, built next.
add_library(krcm_surface2 STATIC
    src/surface2/help.cpp
    src/surface2/parse.cpp
    src/surface2/schema.cpp
    src/surface2/spec.cpp
)
add_library(krcm::surface2 ALIAS krcm_surface2)
set_target_properties(krcm_surface2 PROPERTIES
    OUTPUT_NAME krcm-surface2
    EXPORT_NAME surface2
)
target_include_directories(krcm_surface2 PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_compile_features(krcm_surface2 PUBLIC cxx_std_20)
krc_apply_warnings(krcm_surface2)
krc_apply_sanitizers(krcm_surface2)
# `krcm::app` is the surface-2 driver: the process flow that resolves the machine,
# pre-scans help/version/schema, parses, configures, runs, formats stats and maps
# the Stop to a status. `krcm::app_entry` is the one object with main(); a VM
# executable links it, a library does not.
add_library(krcm_app STATIC
    src/app/app.cpp
    src/app/reader.cpp
)
add_library(krcm::app ALIAS krcm_app)
set_target_properties(krcm_app PROPERTIES
    OUTPUT_NAME krcm-app
    EXPORT_NAME app
)
target_include_directories(krcm_app PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(krcm_app PUBLIC krcm::surface2)
target_compile_features(krcm_app PUBLIC cxx_std_20)
krc_apply_warnings(krcm_app)
krc_apply_sanitizers(krcm_app)

add_library(krcm_app_entry STATIC src/app/entry.cpp)
add_library(krcm::app_entry ALIAS krcm_app_entry)
set_target_properties(krcm_app_entry PROPERTIES
    OUTPUT_NAME krcm-app-entry
    EXPORT_NAME app_entry
)
target_link_libraries(krcm_app_entry PUBLIC krcm::app)
target_compile_features(krcm_app_entry PUBLIC cxx_std_20)
krc_apply_warnings(krcm_app_entry)
krc_apply_sanitizers(krcm_app_entry)

# The package: one export set, `krcm::display`, `krcm::presenter` and `krcm::vmcli`.
set(KRC_PRESENTER_FONTS_INSTALL_REL "${CMAKE_INSTALL_DATADIR}/krcm/presenter/fonts")
set(KRCM_INSTALL_TARGETS krcm_display krcm_vmcli krcm_surface2 krcm_app)
if(_krcm_presenter_installable)
    list(APPEND KRCM_INSTALL_TARGETS krcm_presenter)
endif()
install(TARGETS ${KRCM_INSTALL_TARGETS}
    EXPORT krcmTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
install(DIRECTORY include/krcm DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
if(_krcm_presenter_installable)
    install(DIRECTORY src/presenter/fonts/
        DESTINATION "${KRC_PRESENTER_FONTS_INSTALL_REL}"
        PATTERN "__pycache__" EXCLUDE
        PATTERN "*.pyc" EXCLUDE)
endif()
install(EXPORT krcmTargets
    NAMESPACE krcm::
    FILE krcm-targets.cmake
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/krcm"
)
configure_package_config_file(
    cmake/krcm-config.cmake.in
    "${CMAKE_CURRENT_BINARY_DIR}/krcm-config.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/krcm"
)
write_basic_package_version_file(
    "${CMAKE_CURRENT_BINARY_DIR}/krcm-config-version.cmake"
    VERSION "${PROJECT_VERSION}"
    COMPATIBILITY SameMajorVersion
)
install(FILES
    "${CMAKE_CURRENT_BINARY_DIR}/krcm-config.cmake"
    "${CMAKE_CURRENT_BINARY_DIR}/krcm-config-version.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/krcm"
)

if(KRC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
