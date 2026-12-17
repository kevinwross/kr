# Normalizes the documentation installed into the flat share/doc/kr directory.
#
# The source tree keeps its own relative links, which are correct where the
# documents sit. The install destination is flat, so every link is rewritten:
#   - a link whose resolved target is another installed document becomes a link
#     to that document's installed basename;
#   - a link to any other file becomes a plain reference,
#     `text (source tree: `repo/relative/path`)` (or `text (source tree)` when
#     the text is already the repo-relative path);
#   - same-document anchors and external URLs are left alone.
# Line endings are folded to LF so the installed copies are byte-identical on
# every host regardless of the checkout's legacy CRLF bytes.
#
# Inputs (set by the generated install script):
#   KR_DOC_ROOT         repository root
#   KR_DOC_DESTINATION  installed share/doc/kr directory (including DESTDIR)
#   KR_DOC_FILES        repo-relative paths of every installed document

if(NOT DEFINED KR_DOC_ROOT OR NOT DEFINED KR_DOC_DESTINATION OR
   NOT DEFINED KR_DOC_FILES)
    message(FATAL_ERROR
        "NormalizeInstalledDocs.cmake: KR_DOC_ROOT, KR_DOC_DESTINATION and "
        "KR_DOC_FILES are required")
endif()

set(_kr_shipped_paths ${KR_DOC_FILES})

function(_kr_rewrite_doc_links relative content out_var)
    get_filename_component(_base "${relative}" DIRECTORY)
    string(REGEX MATCHALL "\\[[^]\n]*\\]\\([^)\n]*\\)" _links "${content}")
    foreach(_link IN LISTS _links)
        if(NOT _link MATCHES "^\\[([^]]*)\\]\\(([^)]*)\\)$")
            continue()
        endif()
        set(_label "${CMAKE_MATCH_1}")
        set(_target "${CMAKE_MATCH_2}")
        # Same-document anchors and scheme-bearing URLs are already portable.
        if(_target MATCHES "^#" OR _target MATCHES "^[A-Za-z][A-Za-z0-9+.-]*:")
            continue()
        endif()
        set(_path "${_target}")
        set(_anchor "")
        string(FIND "${_path}" "#" _hash_at)
        if(NOT _hash_at EQUAL -1)
            string(SUBSTRING "${_path}" ${_hash_at} -1 _anchor)
            string(SUBSTRING "${_path}" 0 ${_hash_at} _path)
        endif()
        if(_path STREQUAL "")
            continue()
        endif()
        set(_trailing "")
        if(_path MATCHES "/$")
            set(_trailing "/")
        endif()
        string(REPLACE "\\" "/" _path "${_path}")
        if(_path MATCHES "^/")
            string(REGEX REPLACE "^/+" "" _path "${_path}")
            set(_combined "${_path}")
        else()
            set(_combined "${_base}/${_path}")
        endif()
        # Lexical resolution: the link is relative to the document's source
        # directory; the result is the repo-relative path the link names.
        string(REPLACE "/" ";" _segments "${_combined}")
        set(_resolved_segments "")
        foreach(_segment IN LISTS _segments)
            if(_segment STREQUAL "" OR _segment STREQUAL ".")
                continue()
            elseif(_segment STREQUAL "..")
                if(NOT _resolved_segments STREQUAL "")
                    list(POP_BACK _resolved_segments)
                endif()
            else()
                list(APPEND _resolved_segments "${_segment}")
            endif()
        endforeach()
        set(_resolved "")
        foreach(_segment IN LISTS _resolved_segments)
            if(_resolved STREQUAL "")
                set(_resolved "${_segment}")
            else()
                set(_resolved "${_resolved}/${_segment}")
            endif()
        endforeach()
        if(NOT _trailing STREQUAL "")
            set(_resolved "${_resolved}${_trailing}")
        endif()

        set(_shipped_name "")
        foreach(_candidate IN LISTS _kr_shipped_paths)
            if(_candidate STREQUAL _resolved)
                get_filename_component(_shipped_name "${_candidate}" NAME)
                break()
            endif()
        endforeach()
        if(NOT _shipped_name STREQUAL "")
            set(_replacement "[${_label}](${_shipped_name}${_anchor})")
        else()
            set(_plain_label "${_label}")
            if(_label MATCHES "^`(.*)`$")
                set(_plain_label "${CMAKE_MATCH_1}")
            endif()
            if(_plain_label STREQUAL _resolved)
                set(_replacement "${_label} (source tree)")
            else()
                set(_replacement
                    "${_label} (source tree: \`${_resolved}${_anchor}\`)")
            endif()
        endif()
        string(REPLACE "${_link}" "${_replacement}" content "${content}")
    endforeach()
    set(${out_var} "${content}" PARENT_SCOPE)
endfunction()

foreach(_relative IN LISTS KR_DOC_FILES)
    file(READ "${KR_DOC_ROOT}/${_relative}" _content)
    string(REPLACE "\r\n" "\n" _content "${_content}")
    string(REPLACE "\r" "\n" _content "${_content}")
    if(_relative MATCHES "\\.md$")
        _kr_rewrite_doc_links("${_relative}" "${_content}" _content)
    endif()
    get_filename_component(_name "${_relative}" NAME)
    # file(WRITE) converts LF to the host newline; file(CONFIGURE) with
    # NEWLINE_STYLE UNIX writes the bytes as they are. @ONLY is safe here
    # because no installed document contains an @NAME@ substitution pattern.
    file(CONFIGURE OUTPUT "${KR_DOC_DESTINATION}/${_name}"
        CONTENT "${_content}" @ONLY NEWLINE_STYLE UNIX)
endforeach()
