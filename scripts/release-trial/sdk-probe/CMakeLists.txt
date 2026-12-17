cmake_minimum_required(VERSION 3.28)
project(sdk_probe LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# A minimal consumer of the installed krc/krcm packages. It configures, links
# the exported targets and runs from the release layout's sdk/ subtree (or from
# a flat install prefix).
find_package(krc CONFIG REQUIRED)
find_package(krcm CONFIG REQUIRED)
foreach(target IN ITEMS krc::toolchain krc::debug krcm::display krcm::presenter krcm::vmcli)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "the installed packages do not export ${target}")
    endif()
endforeach()
foreach(var IN ITEMS KRC_SYSROOT KRC_KR32_RUNTIME_DIR KRC_PRESENTER_FONTS_DIR)
    if(NOT EXISTS "${${var}}")
        message(FATAL_ERROR "${var} does not exist: ${${var}}")
    endif()
endforeach()
if(NOT EXISTS "${KRC_PRESENTER_FONTS_DIR}/OFL-JetBrainsMono.txt")
    message(FATAL_ERROR "the font licence is missing under ${KRC_PRESENTER_FONTS_DIR}")
endif()
message(STATUS "KRC_SYSROOT=${KRC_SYSROOT}")
message(STATUS "KRC_FONTS=${KRC_PRESENTER_FONTS_DIR}")

add_executable(sdk_probe main.cpp)
target_link_libraries(sdk_probe PRIVATE krcm::display krc::debug)
