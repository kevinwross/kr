# Folds installed text assets to LF in place.
#
# The release archive must be byte-identical whether it is built from a checkout
# whose working tree carries legacy CRLF text (the main checkout with
# core.autocrlf=true) or from a fresh LF worktree. Binary assets (.kro, .ttf,
# host executables and archives) are never touched; every other installed file
# is text and is written in canonical form: LF line endings and a final LF.
# file(CONFIGURE) always terminates with a newline, so the few source files that
# lack a final newline gain one (the only content change).
#
# The docs normalizer (NormalizeInstalledDocs.cmake, run earlier in a full
# install) already folds and link-rewrites share/doc/kr; this pass covers the
# rest of the installed source text: include/** (krc/krcm headers and the
# generated version stamp), share/krc/sysroot/** (headers, .c/.s/.inc sources,
# extensionless C++ headers) and the text assets under share/krcm/**. The
# CMake-generated package files under lib/cmake/** are not folded here: they are
# written by CMake itself (CRLF on Windows) and are already independent of the
# checkout's EOL state; release.ps1/release.sh fold them to LF at pack time so every text
# entry in the archive is LF. Re-normalizing docs is harmless.
#
# file(CONFIGURE ... NEWLINE_STYLE UNIX) writes the bytes as-is, including LF on
# Windows, but it substitutes @NAME@ patterns. Install assets must carry their
# bytes verbatim, so a file containing an @NAME@ pattern is refused loudly
# rather than silently rewritten; rename the marker (or extend this script) if
# an installed text asset ever needs one.
#
# Inputs (set by the generated install script):
#   KR_TEXT_DESTINATIONS  absolute directories to normalize (DESTDIR + prefix)

if(NOT DEFINED KR_TEXT_DESTINATIONS)
    message(FATAL_ERROR "NormalizeInstalledText.cmake: KR_TEXT_DESTINATIONS is required")
endif()

set(_kr_text_binary_extensions
    ".a" ".bin" ".dll" ".exe" ".gif" ".ico" ".jpg" ".kro" ".lib" ".o" ".obj"
    ".otf" ".pdb" ".png" ".ppm" ".so" ".ttc" ".ttf" ".wav" ".woff" ".woff2"
    ".zip")

# Build the CR/LF characters explicitly: CMake string escapes do not reliably
# carry a bare CR through string(FIND)/string(REPLACE) on every version.
string(ASCII 13 _kr_text_cr)
string(ASCII 10 _kr_text_lf)

set(_kr_text_normalized 0)
set(_kr_text_checked 0)
set(_kr_text_skipped_binary 0)
foreach(_dir IN LISTS KR_TEXT_DESTINATIONS)
    if(NOT EXISTS "${_dir}")
        continue()
    endif()
    file(GLOB_RECURSE _files LIST_DIRECTORIES false "${_dir}/*")
    foreach(_path IN LISTS _files)
        get_filename_component(_name "${_path}" NAME)
        get_filename_component(_ext "${_path}" EXT)
        string(TOLOWER "${_ext}" _ext_lower)
        if(_ext_lower IN_LIST _kr_text_binary_extensions)
            math(EXPR _kr_text_skipped_binary "${_kr_text_skipped_binary} + 1")
            continue()
        endif()
        # file(READ) folds CRLF to LF for the string, so inspect the raw bytes
        # first: read as HEX, look for 0d at a byte boundary (an even offset;
        # "(^|..)" matches the start or a whole preceding byte pair), and note
        # whether the file ends with a newline (0a, or 0d for a lone CR).
        # Canonical installed text is LF-only and newline-terminated, so the
        # CRLF and LF checkouts produce identical bytes even for the few files
        # that lack a final newline in the source tree (file(CONFIGURE) always
        # terminates with a newline).
        file(READ "${_path}" _raw_hex HEX)
        string(LENGTH "${_raw_hex}" _raw_len)
        if(_raw_len EQUAL 0)
            math(EXPR _kr_text_checked "${_kr_text_checked} + 1")
            continue()
        endif()
        string(REGEX MATCH "(^|..)0d" _cr_match "${_raw_hex}")
        math(EXPR _tail_at "${_raw_len} - 2")
        string(SUBSTRING "${_raw_hex}" ${_tail_at} 2 _raw_tail)
        set(_ends_newline FALSE)
        if(_raw_tail STREQUAL "0a" OR _raw_tail STREQUAL "0d")
            set(_ends_newline TRUE)
        endif()
        if(_cr_match STREQUAL "" AND _ends_newline)
            math(EXPR _kr_text_checked "${_kr_text_checked} + 1")
            continue()
        endif()
        file(READ "${_path}" _content)
        string(REGEX MATCH "@[A-Za-z_][A-Za-z0-9_]*@" _at_match "${_content}")
        if(NOT _at_match STREQUAL "")
            message(FATAL_ERROR
                "NormalizeInstalledText: ${_path} contains '${_at_match}'; "
                "file(CONFIGURE) would substitute it. Installed text assets must "
                "stay byte-faithful: rename the marker or extend this normalizer.")
        endif()
        # file(READ) already folded CRLF; this also folds any lone CR.
        string(REPLACE "${_kr_text_cr}${_kr_text_lf}" "${_kr_text_lf}" _content "${_content}")
        string(REPLACE "${_kr_text_cr}" "${_kr_text_lf}" _content "${_content}")
        string(LENGTH "${_content}" _content_len)
        if(_content_len GREATER 0)
            math(EXPR _last_at "${_content_len} - 1")
            string(SUBSTRING "${_content}" ${_last_at} 1 _last_char)
            if(NOT _last_char STREQUAL "${_kr_text_lf}")
                set(_content "${_content}${_kr_text_lf}")
            endif()
        endif()
        file(CONFIGURE OUTPUT "${_path}" CONTENT "${_content}" @ONLY NEWLINE_STYLE UNIX)
        math(EXPR _kr_text_normalized "${_kr_text_normalized} + 1")
        math(EXPR _kr_text_checked "${_kr_text_checked} + 1")
    endforeach()
endforeach()

message(STATUS
    "Normalized installed text assets: ${_kr_text_normalized} file(s) folded to LF, "
    "${_kr_text_checked} text file(s) checked, ${_kr_text_skipped_binary} binary file(s) skipped")
