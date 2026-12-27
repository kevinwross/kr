# Counting for the VM-backed rows around the executed tests (T3 / M-38).
#
# An "executed row" is a test that launches one of the in-tree VM executables
# (krc_run_* and the other tests that take -DVM=...). In tests/CMakeLists.txt
# each group of executed rows sits inside a guard on the matching KRC_KR*_VM
# variable, together with the compile/link/dump rows those executions depend on.
# When a VM is missing the guard is false, the rows are never registered, and
# ctest stays green over a smaller suite. The expected counts therefore count
# every VM-guarded row: the executed rows plus the 30 compile/link/dump rows
# that cannot be usefully exercised without the VM either (637 in all).
#
# krc_executed_rows_begin() and krc_executed_rows_end(<VM>) wrap each guard.
# The delta in the current directory's read-only TESTS property is the number of
# rows the block registered, including rows expanded from a foreach loop.
# krc_report_executed_rows() then compares the totals with the expected counts
# below and either reports the executed-row summary or fails the configure.
#
# Update the expected counts when a BUILD-INT request adds or removes an executed
# row (the same edit that changes scripts/row-counts.tsv).
set(KRC_EXECUTED_ROWS_EXPECTED_KR32 299)
set(KRC_EXECUTED_ROWS_EXPECTED_KR216 127)
set(KRC_EXECUTED_ROWS_EXPECTED_KR232 211)

set(KRC_EXECUTED_ROWS_REGISTERED 0)
set(KRC_EXECUTED_ROWS_REGISTERED_KR32 0)
set(KRC_EXECUTED_ROWS_REGISTERED_KR216 0)
set(KRC_EXECUTED_ROWS_REGISTERED_KR232 0)

macro(krc_executed_rows_begin)
    get_property(_krc_executed_tests_before DIRECTORY PROPERTY TESTS)
    list(LENGTH _krc_executed_tests_before _krc_executed_rows_before)
endmacro()

macro(krc_executed_rows_end vm)
    get_property(_krc_executed_tests_after DIRECTORY PROPERTY TESTS)
    list(LENGTH _krc_executed_tests_after _krc_executed_rows_after)
    math(EXPR _krc_executed_rows_delta
        "${_krc_executed_rows_after} - ${_krc_executed_rows_before}")
    if(_krc_executed_rows_delta GREATER 0)
        math(EXPR KRC_EXECUTED_ROWS_REGISTERED
            "${KRC_EXECUTED_ROWS_REGISTERED} + ${_krc_executed_rows_delta}")
        math(EXPR KRC_EXECUTED_ROWS_REGISTERED_${vm}
            "${KRC_EXECUTED_ROWS_REGISTERED_${vm}} + ${_krc_executed_rows_delta}")
    endif()
endmacro()

# A standalone component configure deliberately has no VM entries and registers
# no executed rows; it is allowed with a warning, or can be made an error by
# setting KRC_REQUIRE_EXECUTED_ROWS=ON. The merged root never takes that path.
option(KRC_REQUIRE_EXECUTED_ROWS
       "Fail the configure when executed rows are not all registered" OFF)

function(krc_report_executed_rows)
    math(EXPR _krc_expected_total
        "${KRC_EXECUTED_ROWS_EXPECTED_KR32} + ${KRC_EXECUTED_ROWS_EXPECTED_KR216} + ${KRC_EXECUTED_ROWS_EXPECTED_KR232}")

    set(_krc_unavailable)
    set(_krc_unconfigured)
    set(_krc_explicit_missing)
    foreach(_krc_vm IN ITEMS KR32 KR216 KR232)
        if("${KRC_${_krc_vm}_VM}" STREQUAL "")
            list(APPEND _krc_unavailable ${_krc_vm})
            list(APPEND _krc_unconfigured ${_krc_vm})
        else()
            if(NOT KRC_VMS_ARE_TARGETS AND NOT EXISTS "${KRC_${_krc_vm}_VM}")
                list(APPEND _krc_unavailable ${_krc_vm})
                list(APPEND _krc_explicit_missing "${_krc_vm}=${KRC_${_krc_vm}_VM}")
            endif()
        endif()
    endforeach()

    set(_krc_want "${_krc_expected_total}")
    set(_krc_got "${KRC_EXECUTED_ROWS_REGISTERED}")
    if(_krc_got EQUAL _krc_want)
        message(STATUS
            "executed rows: ${_krc_got}/${_krc_want} registered "
            "(kr32 ${KRC_EXECUTED_ROWS_REGISTERED_KR32}, "
            "kr216 ${KRC_EXECUTED_ROWS_REGISTERED_KR216}, "
            "kr232 ${KRC_EXECUTED_ROWS_REGISTERED_KR232})")
        return()
    endif()

    set(_krc_summary "")
    foreach(_krc_vm IN ITEMS KR32 KR216 KR232)
        string(APPEND _krc_summary
            " ${_krc_vm}=${KRC_EXECUTED_ROWS_REGISTERED_${_krc_vm}}/${KRC_EXECUTED_ROWS_EXPECTED_${_krc_vm}}")
    endforeach()
    math(EXPR _krc_skipped "${_krc_want} - ${_krc_got}")

    set(_krc_why "the expected executed-row count is out of date (registered ${_krc_got}, expected ${_krc_want}; per VM:${_krc_summary}); update krc/cmake/ExecutedRows.cmake when adding or removing an executed row")
    if(_krc_unavailable)
        string(REPLACE ";" ", " _krc_unavailable_text "${_krc_unavailable}")
        set(_krc_why "VM-backed rows were not registered: unavailable VM(s) ${_krc_unavailable_text}; registered ${_krc_got} of ${_krc_want} rows (${_krc_skipped} skipped; per VM:${_krc_summary})")
    endif()
    if(_krc_explicit_missing)
        string(REPLACE ";" ", " _krc_explicit_missing_text "${_krc_explicit_missing}")
        string(APPEND _krc_why "; KRC_KR*_VM points at a path that does not exist: ${_krc_explicit_missing_text} (a stale CMake cache is the usual cause; reconfigure from a clean cache)")
    endif()

    # The merged-root configure always promises all three VM targets; a missing
    # one is a broken configure, not a green subset. Likewise a VM path that was
    # configured but does not resolve, or a count that disagrees with the table,
    # must not pass silently. The only accepted non-fatal case is a standalone
    # component configure with no VM entries at all, and it is loud.
    set(_krc_standalone_no_vm OFF)
    list(LENGTH _krc_unconfigured _krc_unconfigured_count)
    if(NOT KRC_VMS_ARE_TARGETS AND NOT _krc_explicit_missing AND _krc_unconfigured_count EQUAL 3)
        set(_krc_standalone_no_vm ON)
    endif()

    if(_krc_standalone_no_vm AND NOT KRC_REQUIRE_EXECUTED_ROWS)
        message(WARNING
            "executed rows skipped: ${_krc_why}. "
            "This configure registers no VM-backed rows, so a green ctest does not cover them; "
            "configure the merged root (or set KRC_KR32_VM/KRC_KR216_VM/KRC_KR232_VM) to run them. "
            "Set KRC_REQUIRE_EXECUTED_ROWS=ON to make this an error.")
        return()
    endif()

    message(FATAL_ERROR "krc executed rows: ${_krc_why}")
endfunction()
