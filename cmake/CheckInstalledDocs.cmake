# Installs the docs component into a scratch prefix and verifies that the
# installed copies are release-ready:
#   - every shipped document is present;
#   - no installed document carries a CR (the install normalizes to LF);
#   - every markdown link target is a same-document anchor or the basename of an
#     installed document (no unresolved repo-relative links survive);
#   - the two rewrite forms are present: a link to another shipped document and
#     a flattened `(source tree: ...)` reference.
#
# Required: BUILD_DIR, WORK, CONFIG (may be empty for single-config generators),
#           SOURCE_DIR.

foreach(required BUILD_DIR WORK SOURCE_DIR)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "CheckInstalledDocs.cmake: ${required} is not set")
    endif()
endforeach()
if(NOT DEFINED CONFIG)
    set(CONFIG "")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
set(_configuration_args)
if(NOT CONFIG STREQUAL "")
    list(APPEND _configuration_args --config "${CONFIG}")
endif()
execute_process(
    COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}"
            --prefix "${WORK}/prefix" --component docs ${_configuration_args}
    OUTPUT_VARIABLE _install_output
    ERROR_VARIABLE _install_error
    RESULT_VARIABLE _install_result)
if(NOT _install_result EQUAL 0)
    message(FATAL_ERROR
        "installing the docs component failed (${_install_result}):\n"
        "${_install_output}${_install_error}")
endif()

set(_dest "${WORK}/prefix/share/doc/kr")
set(_documents
    LICENSE
    THIRD_PARTY_NOTICES.md
    README.md
    migration.md
    cli-contract.md
    gaps.md
    dbg-command.md
    KR32ProgrammersReference.md
    KR232ProgrammersReference.md
    KR216ProgrammersReference.md
    KrcKrldUserGuide.md
    KRDbgUserGuide.md)
foreach(_name IN LISTS _documents)
    if(NOT EXISTS "${_dest}/${_name}")
        message(FATAL_ERROR
            "the installed docs are missing ${_name} (expected in ${_dest})")
    endif()
endforeach()

set(_link_count 0)
foreach(_name IN LISTS _documents)
    file(READ "${_dest}/${_name}" _text)
    string(FIND "${_text}" "\r" _cr_at)
    if(NOT _cr_at EQUAL -1)
        message(FATAL_ERROR
            "${_name} was installed with a CR; the install must fold line endings to LF")
    endif()
    if(NOT _name MATCHES "\\.md$")
        continue()
    endif()
    string(REGEX MATCHALL "\\[[^]\n]*\\]\\([^)\n]*\\)" _links "${_text}")
    foreach(_link IN LISTS _links)
        if(NOT _link MATCHES "^\\[([^]]*)\\]\\(([^)]*)\\)$")
            continue()
        endif()
        set(_target "${CMAKE_MATCH_2}")
        if(_target MATCHES "^#" OR _target MATCHES "^[A-Za-z][A-Za-z0-9+.-]*:")
            continue()
        endif()
        if(NOT EXISTS "${_dest}/${_target}")
            message(FATAL_ERROR
                "${_name}: link '${_link}' does not resolve to an installed document in "
                "${_dest}; the install-time link normalization missed it")
        endif()
        math(EXPR _link_count "${_link_count} + 1")
    endforeach()
endforeach()

# Both rewrite forms, checked at their documented homes so a no-op normalizer
# cannot pass by leaving every link alone.
file(READ "${_dest}/KrcKrldUserGuide.md" _guide)
string(FIND "${_guide}" "[README.md](README.md)" _shipped_link)
if(_shipped_link EQUAL -1)
    message(FATAL_ERROR
        "KrcKrldUserGuide.md: the shipped-document link was not flattened to a basename")
endif()
string(FIND "${_guide}" "object.md (source tree: \`krc/docs/object.md\`)" _source_ref)
if(_source_ref EQUAL -1)
    message(FATAL_ERROR
        "KrcKrldUserGuide.md: the non-shipped link was not flattened to a source-tree reference")
endif()
file(READ "${_dest}/KR32ProgrammersReference.md" _reference)
string(FIND "${_reference}" "](KrcKrldUserGuide.md)" _cross_link)
if(_cross_link EQUAL -1)
    message(FATAL_ERROR
        "KR32ProgrammersReference.md: the KrcKrldUserGuide link was not rewritten to its installed basename")
endif()

message(STATUS
    "installed docs: ${_documents} verified, ${_link_count} links resolve, LF and normalization forms present")
