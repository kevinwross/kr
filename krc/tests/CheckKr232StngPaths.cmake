# Runs one KR232 debugger contract row while assembling a throwaway installed
# prefix from the build products:
#
#   external stng: kr232_scenario_stng_project       -- build.cmake recipe
#   native stng:   kr232_scenario_stng_native_project -- project builder (G-226)
#   host build:    host_build_chain_*                 -- single-source chain
#   project:       project_builder_*                  -- project builder opt-out/far
#
# The prefix carries kr232/lib/debug-runtime/far, staged by the compiler build;
# the script fails before running the test if those far-call packages are absent.
# Using the debugger row as the oracle keeps the test's image load, source
# resolution and breakpoint checks rather than reducing the proof to "the link
# returned zero".
#
# Required: KRC, KRLD, SYSROOT, TEST_EXE, FILTER, WORK, DEBUGGER_DIR
cmake_minimum_required(VERSION 3.25)

foreach(required KRC KRLD SYSROOT TEST_EXE FILTER WORK DEBUGGER_DIR)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()

if(NOT EXISTS "${KRC}" OR NOT EXISTS "${KRLD}" OR NOT EXISTS "${TEST_EXE}")
    message(FATAL_ERROR "KRC, KRLD and TEST_EXE must name built files")
endif()
if(NOT IS_DIRECTORY "${SYSROOT}")
    message(FATAL_ERROR "SYSROOT must name the staged sysroot: ${SYSROOT}")
endif()
if(NOT EXISTS "${SYSROOT}/kr232/lib/debug-runtime/far/cons_user.kro")
    message(FATAL_ERROR
        "the staged far-call packages are missing under ${SYSROOT}/kr232/lib/debug-runtime/far")
endif()
set(catalog_targets "${SYSROOT}/../targets")
if(NOT IS_DIRECTORY "${catalog_targets}" OR
   NOT EXISTS "${catalog_targets}/kr232/catalog.json")
    message(FATAL_ERROR
        "the staged target catalogs are missing under ${catalog_targets}")
endif()

file(REMOVE_RECURSE "${WORK}")
set(prefix "${WORK}/prefix")
file(MAKE_DIRECTORY "${prefix}/bin")
file(COPY "${KRC}" DESTINATION "${prefix}/bin")
file(COPY "${KRLD}" DESTINATION "${prefix}/bin")
file(COPY "${SYSROOT}/" DESTINATION "${prefix}/share/krc/sysroot")
file(COPY "${catalog_targets}/" DESTINATION "${prefix}/share/krc/targets")

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env
            "KRDBG_KRC_PREFIX=${prefix}"
            "${TEST_EXE}" --filter "${FILTER}"
    WORKING_DIRECTORY "${DEBUGGER_DIR}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err)
message(STATUS "${out}${err}")
if(NOT result EQUAL 0)
    message(FATAL_ERROR "debugger row '${FILTER}' failed with exit code ${result}")
endif()
if(NOT out MATCHES "\\[ PASS \\] ${FILTER}")
    message(FATAL_ERROR
        "the debugger did not report '[ PASS ] ${FILTER}'; the row was skipped or renamed")
endif()
