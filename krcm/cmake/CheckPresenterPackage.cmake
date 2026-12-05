# Installs the build tree into a private prefix and builds a separate CMake
# project against the installed package. This is the consumer evidence for
# krc-presenter: find_package must resolve, the imported target must carry the
# headers and the archive, the package must name the SDL2/Win32 backend it was
# built with, the font licence/provenance must be installed, and a headless
# null-backend consumer must build, run and write a screenshot.
#
# Required: BUILD_DIR, WORK, EXPECT_BACKEND ("win32", "sdl2" or "null"); optional
# CONFIG (the multi-config configuration to install/build).

cmake_policy(SET CMP0053 NEW)

foreach(required BUILD_DIR WORK EXPECT_BACKEND)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/consumer")
set(prefix "${WORK}/prefix")

set(install_command "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${prefix}")
if(DEFINED CONFIG AND NOT CONFIG STREQUAL "")
    list(APPEND install_command --config "${CONFIG}")
endif()
execute_process(COMMAND ${install_command}
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "cmake --install failed (${result}):\n${output}${error}")
endif()

file(WRITE "${WORK}/consumer/CMakeLists.txt" [[
cmake_minimum_required(VERSION 3.25)
project(krc_presenter_consumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(krcm CONFIG REQUIRED)
if(NOT KRC_PRESENTER_BACKEND STREQUAL "__EXPECTED_BACKEND__")
    message(FATAL_ERROR
        "the installed package names backend '${KRC_PRESENTER_BACKEND}', expected '__EXPECTED_BACKEND__'")
endif()
if(NOT EXISTS "${KRC_PRESENTER_FONTS_DIR}/OFL-JetBrainsMono.txt")
    message(FATAL_ERROR
        "the installed package does not ship the font licence at ${KRC_PRESENTER_FONTS_DIR}")
endif()
if(NOT EXISTS "${KRC_PRESENTER_FONTS_DIR}/README.md")
    message(FATAL_ERROR
        "the installed package does not ship the font provenance at ${KRC_PRESENTER_FONTS_DIR}")
endif()
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE krcm::presenter)
]])
file(READ "${WORK}/consumer/CMakeLists.txt" consumer_cmake)
string(REPLACE "__EXPECTED_BACKEND__" "${EXPECT_BACKEND}" consumer_cmake_text "${consumer_cmake}")
file(WRITE "${WORK}/consumer/CMakeLists.txt" "${consumer_cmake_text}")

file(WRITE "${WORK}/consumer/main.cpp" [[
#include <cstdint>
#include <string>

#include <krcm/display/display_abi.h>
#include <krcm/display/text_display.h>
#include <krcm/presenter/content.h>
#include <krcm/presenter/event.h>
#include <krcm/presenter/presenter.h>
#include <krcm/presenter/text_window.h>
#include <krcm/presenter/window.h>

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    using namespace krcm::presenter;
    if (std::string(backend_name(compiled_backend())) != argv[2]) return 3;
    if (!backend_available(Backend::Null)) return 4;
    if (embedded_glyphs().cell_width() != 8) return 5;
    if (embedded_glyphs().cell_height() != 16) return 6;
    if (EmbeddedGlyphSource::glyph_bitmap('A') == nullptr) return 7;
    if (EmbeddedGlyphSource::glyph_bitmap(0) != nullptr) return 8;
    if (display_key_code(Key::Left) != krcm::display::kKeyLeft) return 9;
    if (display_button_mask(MouseButton::Left) != krcm::display::kButtonLeft) return 10;
    if (fit_rect(640, 480, 1000, 400).width != 533) return 11;

    krcm::display::TextDisplay display(2, 3, krcm::display::kDefaultForeground,
                                      krcm::display::kDefaultBackground);
    display.put_string("Hi");
    PresenterConfig config;
    config.backend = Backend::Null;
    Presenter presenter(config);
    if (!presenter.valid()) return 12;
    // The shipped presentation default is the debugger DISPLAY scale: 130%, a
    // 10x21 cell, so the 3x2 grid composes 30x42.
    if (presenter.font_scale() != kDefaultFontScale) return 19;
    if (presenter.text_cell_width() != 10) return 20;
    if (presenter.text_cell_height() != 21) return 21;
    presenter.set_content(Content::of_text(display));
    if (!presenter.pump()) return 13;
    if (presenter.stats().presents != 1) return 14;
    if (presenter.presentation_width() != 30) return 15;
    if (presenter.presentation_height() != 42) return 16;
    if (presenter.presentation_hash() == 0) return 17;
    if (!presenter.screenshot_ppm(argv[1])) return 18;
    // The installed library carries the shared text-window resize policy too:
    // the 3x2 grid at 130% is 30x42, so applying the policy sizes the 640x480
    // window to the grid's natural size.
    TextWindowPolicy policy(presenter, display);
    policy.set_text(true);
    if (!policy.text()) return 22;
    policy.apply();
    if (presenter.window_width() != 30) return 23;
    if (presenter.window_height() != 42) return 24;
    return 0;
}
]])

set(configure_command "${CMAKE_COMMAND}" -S "${WORK}/consumer" -B "${WORK}/build"
    "-DCMAKE_PREFIX_PATH=${prefix}")
if(SANITIZE)
    list(APPEND configure_command
         "-DCMAKE_CXX_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer -g"
         "-DCMAKE_EXE_LINKER_FLAGS=-fsanitize=address,undefined")
endif()
if(DEFINED CONFIG AND NOT CONFIG STREQUAL "")
    list(APPEND configure_command "-DCMAKE_BUILD_TYPE=${CONFIG}")
endif()
if(DEFINED CMAKE_CXX_COMPILER AND NOT CMAKE_CXX_COMPILER STREQUAL "")
    list(APPEND configure_command "-DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}")
endif()
if(DEFINED CMAKE_CXX_FLAGS AND NOT CMAKE_CXX_FLAGS STREQUAL "")
    list(APPEND configure_command "-DCMAKE_CXX_FLAGS=${CMAKE_CXX_FLAGS}")
endif()
if(DEFINED CMAKE_EXE_LINKER_FLAGS AND NOT CMAKE_EXE_LINKER_FLAGS STREQUAL "")
    list(APPEND configure_command "-DCMAKE_EXE_LINKER_FLAGS=${CMAKE_EXE_LINKER_FLAGS}")
endif()
execute_process(COMMAND ${configure_command}
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "the consumer configure failed (${result}):\n${output}${error}")
endif()

set(build_command "${CMAKE_COMMAND}" --build "${WORK}/build")
if(DEFINED CONFIG AND NOT CONFIG STREQUAL "")
    list(APPEND build_command --config "${CONFIG}")
endif()
execute_process(COMMAND ${build_command}
                RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "the consumer build failed (${result}):\n${output}${error}")
endif()

if(WIN32)
    set(executable_suffix ".exe")
else()
    set(executable_suffix "")
endif()
set(candidates
    "${WORK}/build/${CONFIG}/consumer${executable_suffix}"
    "${WORK}/build/consumer${executable_suffix}")
set(executable "")
foreach(candidate IN LISTS candidates)
    if(EXISTS "${candidate}")
        set(executable "${candidate}")
        break()
    endif()
endforeach()
if(executable STREQUAL "")
    message(FATAL_ERROR "the consumer executable was not built; tried ${candidates}")
endif()

set(screenshot "${WORK}/consumer-screenshot.ppm")
execute_process(COMMAND "${executable}" "${screenshot}" "${EXPECT_BACKEND}"
                RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "the consumer failed with ${result}")
endif()
if(NOT EXISTS "${screenshot}")
    message(FATAL_ERROR "the consumer wrote no screenshot at ${screenshot}")
endif()
file(SIZE "${screenshot}" screenshot_size)
if(screenshot_size LESS 2000)
    message(FATAL_ERROR "the consumer screenshot is implausibly small (${screenshot_size} bytes)")
endif()

message(STATUS
    "the installed krc-presenter package configured, built and ran a headless consumer")
