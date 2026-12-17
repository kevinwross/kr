# Verifies that the source pane renders identically from an LF and a CRLF
# checkout of the same sources.
#
# The kr232 breakpoint golden renders the fixture's source text at run time.
# The renderer folds the line ending (source_text.h), so a tree checked out
# before the repository's LF policy must produce the committed hash just like an
# LF tree. Two copies of session.kr232's recorded sources are written under
# WORK, one LF and one CRLF, and the real krdbg_demo binary is run against each
# with --source-root.
#
# Parameters: DEMO, IMAGE, HASH_FILE, REPO_ROOT, WORK.

foreach(required DEMO IMAGE HASH_FILE REPO_ROOT WORK)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "check_source_eol.cmake: ${required} is not set")
    endif()
endforeach()

file(READ "${HASH_FILE}" expected)
string(STRIP "${expected}" expected)
if(NOT expected MATCHES "^[0-9A-Fa-f]+$")
    message(FATAL_ERROR
        "${HASH_FILE} does not carry a frame hash (contents: '${expected}')")
endif()

file(MAKE_DIRECTORY "${WORK}")

# The four sources recorded by session.kr232's debug data.
set(_sources
    "krc/targets/kr232/runtime/crt0.s"
    "krc/tests/fixtures/c/kr232_session.c"
    "krc/targets/kr232/runtime/cons.c"
    "krc/targets/kr232/runtime/gfx.c")

foreach(tree IN ITEMS lf crlf)
    set(_root "${WORK}/${tree}")
    file(REMOVE_RECURSE "${_root}")
    if(tree STREQUAL "crlf")
        set(_newline CRLF)
    else()
        set(_newline UNIX)
    endif()
    foreach(relative IN LISTS _sources)
        file(READ "${REPO_ROOT}/${relative}" text)
        string(REPLACE "\r\n" "\n" text "${text}")
        string(REPLACE "\r" "\n" text "${text}")
        get_filename_component(_dir "${_root}/${relative}" DIRECTORY)
        file(MAKE_DIRECTORY "${_dir}")
        # NEWLINE_STYLE is explicit: file(WRITE) would convert LF to CRLF on
        # Windows and turn a CRLF tree into CR CR LF. @ONLY is safe because no
        # fixture source carries an @NAME@ substitution pattern.
        file(CONFIGURE OUTPUT "${_root}/${relative}" CONTENT "${text}"
            @ONLY NEWLINE_STYLE ${_newline})
        # file(READ) folds CRLF on Windows, so inspect the raw bytes to prove the
        # two trees really carry the endings this case is testing.
        file(READ "${_root}/${relative}" _written_hex HEX)
        string(FIND "${_written_hex}" "0d0a" _crlf_at)
        if(tree STREQUAL "lf" AND NOT _crlf_at EQUAL -1)
            message(FATAL_ERROR "${relative} in the LF tree still carries CRLF")
        endif()
        if(tree STREQUAL "crlf" AND _crlf_at EQUAL -1)
            message(FATAL_ERROR "${relative} in the CRLF tree carries no CRLF")
        endif()
    endforeach()
endforeach()

foreach(tree IN ITEMS lf crlf)
    execute_process(
        COMMAND "${DEMO}" --headless --kr232 "${IMAGE}" --break-line 5
                --no-stop-at-main --source-root "${WORK}/${tree}"
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error
        RESULT_VARIABLE result)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR
            "krdbg_demo failed (${result}) on the ${tree} source tree:\n${error}${output}")
    endif()
    if(NOT output MATCHES "frame hash ([0-9A-Fa-f]+)")
        message(FATAL_ERROR
            "no frame hash in the ${tree} source tree run:\n${output}${error}")
    endif()
    set(_hash "${CMAKE_MATCH_1}")
    message(STATUS "eol: ${tree} source tree renders frame ${_hash}")
    if(NOT _hash STREQUAL expected)
        message(FATAL_ERROR
            "the ${tree} source tree rendered ${_hash}, expected ${expected} (${HASH_FILE}).\n"
            "The source pane must not depend on the checkout's line endings; check that the "
            "source loader strips CR and that the golden is the LF-state hash.")
    endif()
endforeach()

message(STATUS "eol: LF and CRLF source trees both render ${expected}")
