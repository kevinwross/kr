# Installs the build tree into a private prefix and builds a separate CMake project against
# the installed package. This is the consumer evidence for krc-vmcli: find_package must
# resolve, the imported target must carry the headers, and the header-only parser must
# compile, run and reject a bad command line.
#
# Required: BUILD_DIR, WORK; optional CONFIG (the multi-config configuration to install/build).

foreach(required BUILD_DIR WORK)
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
project(krc_vmcli_consumer LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(krcm CONFIG REQUIRED)
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE krcm::vmcli)
]])

file(WRITE "${WORK}/consumer/main.cpp" [[
#include <array>
#include <string_view>

#include <krcm/vmcli/help.h>
#include <krcm/vmcli/parse.h>
#include <krcm/vmcli/schema.h>
#include <krcm/vmcli/spec.h>
#include <krcm/vmcli/version.h>

int main() {
    if (krcm::vmcli::kSurface != "krvm surface 1") return 1;
    const krcm::vmcli::VmSpec& vm = krcm::vmcli::kVms[0];
    std::array<std::string_view, 4> argv{"image.kr32", "--max-steps", "0", "--max-step"};
    const krcm::vmcli::ParseResult result = krcm::vmcli::parse(vm, argv);
    if (result.code != krcm::vmcli::ParseCode::UnknownOption) return 2;
    if (result.error.suggestion != "--max-steps") return 3;
    if (krcm::vmcli::help_text(vm).empty()) return 4;
    if (krcm::vmcli::schema_json().empty()) return 5;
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

execute_process(COMMAND "${executable}" RESULT_VARIABLE result)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "the consumer failed with ${result}")
endif()

message(STATUS "the installed krc-vmcli package configured, built and ran a consumer")
