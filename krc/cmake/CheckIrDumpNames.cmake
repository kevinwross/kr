# Runs `krc --dump-ir` and fails if the dump prints an empty `@` or `%` name.
#
# An inlined clone used to have its name cleared, so the dump printed its result
# as a statement with no `%name =` and every use of it as a bare `%`. The check
# also requires at least one clone-qualified name, so a row that stops exercising
# inlining cannot pass by inspecting a dump with no clones in it.
#
# Required: KRC, SOURCE
# Optional: KRC_ARGS (extra compiler flags, e.g. `-Os`)

if(NOT DEFINED KRC OR NOT DEFINED SOURCE)
    message(FATAL_ERROR "KRC and SOURCE are required")
endif()

set(extra_args)
if(DEFINED KRC_ARGS AND NOT KRC_ARGS STREQUAL "")
    separate_arguments(extra_args UNIX_COMMAND "${KRC_ARGS}")
endif()

execute_process(
    COMMAND "${KRC}" ${extra_args} --dump-ir "${SOURCE}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE dump
    ERROR_VARIABLE errors)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "krc --dump-ir failed: ${errors}")
endif()
if(dump STREQUAL "")
    message(FATAL_ERROR "krc --dump-ir printed nothing")
endif()

string(REGEX MATCH "%[^A-Za-z0-9_.]" bad_percent "${dump}")
string(REGEX MATCH "@[^A-Za-z0-9_.]" bad_at "${dump}")
if(NOT bad_percent STREQUAL "" OR NOT bad_at STREQUAL "")
    message(FATAL_ERROR
        "the IR dump prints an empty name: found '${bad_percent}${bad_at}'")
endif()

if(NOT dump MATCHES "\\.inline\\.")
    message(FATAL_ERROR
        "the IR dump names no inlined clone, so it does not exercise inlining")
endif()
