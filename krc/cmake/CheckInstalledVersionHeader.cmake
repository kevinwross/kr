# Proves the installed compiler package can include krc/version.h, whose generated
# stamp is a separate header: the include must be installed beside the public
# headers, not only exist in the build tree (gaps.md G-115).
#
#   cmake -DBUILD_DIR=<build> -DWORK=<dir> -DCONFIG=<cfg> -DCXX=<compiler>
#         -DCXX_ID=<id> -P CheckInstalledVersionHeader.cmake

foreach(_required BUILD_DIR WORK CONFIG CXX CXX_ID)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "CheckInstalledVersionHeader: ${_required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
set(_prefix "${WORK}/prefix")

execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${_prefix}"
            --config "${CONFIG}"
    RESULT_VARIABLE _install_result
    OUTPUT_VARIABLE _install_output
    ERROR_VARIABLE _install_error)
if(NOT _install_result EQUAL 0)
    message(FATAL_ERROR "install failed (${_install_result}):\n${_install_output}${_install_error}")
endif()

foreach(_header version.h version_stamp.h)
    if(NOT EXISTS "${_prefix}/include/krc/${_header}")
        message(FATAL_ERROR "the installed prefix has no include/krc/${_header}")
    endif()
endforeach()

file(WRITE "${WORK}/main.cpp"
"#include \"krc/version.h\"
#include <iostream>
int main() { std::cout << krc::kVersionString << std::endl; return 0; }
")
if(CXX_ID STREQUAL "MSVC")
    set(_compile "${CXX}" /nologo /std:c++20 "/I${_prefix}/include" "${WORK}/main.cpp"
                 "/Fe${WORK}/probe.exe")
    set(_run "${WORK}/probe.exe")
else()
    set(_compile "${CXX}" -std=c++20 "-I${_prefix}/include" "${WORK}/main.cpp"
                 -o "${WORK}/probe")
    set(_run "${WORK}/probe")
endif()
execute_process(
    COMMAND ${_compile}
    RESULT_VARIABLE _compile_result
    OUTPUT_VARIABLE _compile_output
    ERROR_VARIABLE _compile_error)
if(NOT _compile_result EQUAL 0)
    message(FATAL_ERROR "including the installed krc/version.h failed (${_compile_result}):\n${_compile_output}${_compile_error}")
endif()
execute_process(COMMAND "${_run}" RESULT_VARIABLE _run_result OUTPUT_VARIABLE _version)
if(NOT _run_result EQUAL 0 OR _version STREQUAL "")
    message(FATAL_ERROR "the installed version.h probe did not run (${_run_result})")
endif()
message(STATUS "CheckInstalledVersionHeader: PASS (${_version})")
