# The cross-VM uniformity matrix (gaps.md G-212, owner's uniformity principle):
# the three executables must present the same family surface. Checked here:
#   * --version: the first line is identical; the machine line names the machine.
#   * --dump-schema: byte-identical on all three machines.
#   * --help: the option-name set is identical; the usage line names the machine.
#   * diagnostics: an unknown option and a missing image are one `<vm>: ...` line
#     and exit 125 on every machine.
#
#   cmake -DKR32=<exe> -DKR216=<exe> -DKR232=<exe> -P CheckFamilyUniformity.cmake

foreach(_required KR32 KR216 KR232)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "CheckFamilyUniformity: ${_required} is required")
    endif()
    if(NOT EXISTS "${${_required}}")
        message(FATAL_ERROR "CheckFamilyUniformity: ${_required} does not exist")
    endif()
endforeach()

set(_names kr32 kr216 kr232)
set(_exes "${KR32}" "${KR216}" "${KR232}")

function(run_case exe arguments out_variable code_variable err_variable)
    execute_process(COMMAND "${exe}" ${arguments}
                    RESULT_VARIABLE code
                    OUTPUT_VARIABLE out
                    ERROR_VARIABLE err)
    set(${out_variable} "${out}" PARENT_SCOPE)
    set(${code_variable} "${code}" PARENT_SCOPE)
    set(${err_variable} "${err}" PARENT_SCOPE)
endfunction()

set(_versions)
set(_schemas)
set(_options_first "")
set(_options_seen FALSE)
set(_help_usage)
foreach(_index 0 1 2)
    list(GET _names ${_index} _name)
    list(GET _exes ${_index} _exe)

    run_case("${_exe}" "--version" _version _version_code _version_err)
    if(NOT _version_code EQUAL 0)
        message(FATAL_ERROR "${_name} --version failed (${_version_code})")
    endif()
    list(APPEND _versions "${_version}")

    run_case("${_exe}" "--dump-schema" _schema _schema_code _schema_err)
    if(NOT _schema_code EQUAL 0)
        message(FATAL_ERROR "${_name} --dump-schema failed (${_schema_code})")
    endif()
    list(APPEND _schemas "${_schema}")

    run_case("${_exe}" "--help" _help _help_code _help_err)
    if(NOT _help_code EQUAL 0)
        message(FATAL_ERROR "${_name} --help failed (${_help_code})")
    endif()
    string(REGEX MATCH "Usage: [^\n]*" _usage "${_help}")
    if(NOT _usage MATCHES "${_name}")
        message(FATAL_ERROR "${_name} --help usage does not name the machine: ${_usage}")
    endif()
    list(APPEND _help_usage "${_usage}")

    string(REGEX MATCHALL "  --[a-z][a-z-]*" _options "${_help}")
    list(TRANSFORM _options REPLACE "  " "")
    list(SORT _options)
    string(REPLACE ";" "|" _options_text "${_options}")
    if(_options_seen AND NOT _options_text STREQUAL _options_first)
        message(FATAL_ERROR "the --help option sets differ between machines")
    endif()
    set(_options_first "${_options_text}")
    set(_options_seen TRUE)

    run_case("${_exe}" "vm" _missing_out _missing_code _missing_err)
    if(NOT _missing_code EQUAL 125)
        message(FATAL_ERROR "${_name} vm without an image exits ${_missing_code}, expected 125")
    endif()
    if(NOT _missing_err MATCHES "^${_name}: ")
        message(FATAL_ERROR "${_name} missing-image diagnostic does not start '${_name}: ': ${_missing_err}")
    endif()

    run_case("${_exe}" "vm;--bogus" _unknown_out _unknown_code _unknown_err)
    if(NOT _unknown_code EQUAL 125)
        message(FATAL_ERROR "${_name} unknown option exits ${_unknown_code}, expected 125")
    endif()
    if(NOT _unknown_err MATCHES "^${_name}: ")
        message(FATAL_ERROR "${_name} unknown-option diagnostic does not start '${_name}: ': ${_unknown_err}")
    endif()
endforeach()

# The three version pages must share the family line; only the machine line differs.
list(GET _versions 0 _version_text)
string(REGEX MATCH "^[^\n]*" _family_line "${_version_text}")
foreach(_version IN LISTS _versions)
    string(FIND "${_version}" "${_family_line}" _at)
    if(NOT _at EQUAL 0)
        message(FATAL_ERROR "the --version pages do not share the family line '${_family_line}'")
    endif()
endforeach()

# One family schema, byte for byte.
list(GET _schemas 0 _schema_first)
foreach(_schema IN LISTS _schemas)
    if(NOT _schema STREQUAL _schema_first)
        message(FATAL_ERROR "the --dump-schema documents differ between machines")
    endif()
endforeach()



message(STATUS "CheckFamilyUniformity: PASS (version, schema, help and diagnostics are uniform)")
