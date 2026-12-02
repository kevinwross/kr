# The `--dump-schema` document (docs/vm-cli.md, "`--dump-schema`"): every VM prints
# the same family document, byte-stable, described by docs/vm-cli.schema.json and
# pinned by tests/fixtures/vmcli/surface1.json in the compiler checkout.
#
# MODE=golden   run it twice, require identical bytes, and compare by SHA-256 with
#               the golden (not through an in-memory string: CMake normalises
#               newlines in a captured variable, which would hide a Windows
#               text-mode CRLF and make the "byte-identical" claim untrue).
# MODE=validate write the document and validate it against the JSON schema with
#               tools/check-vmcli-schema.mjs (Node, like the ISA lint elsewhere in
#               the family).
#
# Required: VM, WORK, MODE
#   MODE=golden also needs GOLDEN
#   MODE=validate also needs NODE, SCHEMA and VALIDATOR

foreach(required VM WORK MODE)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "${required} is required")
    endif()
endforeach()
file(MAKE_DIRECTORY "${WORK}")
set(document_path "${WORK}/vmcli-schema.json")

execute_process(COMMAND "${VM}" vm --dump-schema
                OUTPUT_FILE "${document_path}"
                ERROR_VARIABLE error
                RESULT_VARIABLE code)
if(NOT code EQUAL 0)
    message(FATAL_ERROR "--dump-schema exited ${code}: ${error}")
endif()
if(NOT error STREQUAL "")
    message(FATAL_ERROR "--dump-schema wrote to stderr:\n${error}")
endif()
file(SIZE "${document_path}" document_size)
if(document_size EQUAL 0)
    message(FATAL_ERROR "--dump-schema printed nothing")
endif()

if(MODE STREQUAL "golden")
    if(NOT DEFINED GOLDEN OR NOT EXISTS "${GOLDEN}")
        message(FATAL_ERROR
            "the schema golden is missing: '${GOLDEN}'. It lives in the compiler "
            "checkout (tests/fixtures/vmcli/surface1.json); set KR216_VMCLI_GOLDEN.")
    endif()
    # A second run must be byte-identical: the document has no timestamps, paths or
    # locale-dependent formatting, and a harness reads one binary's output.
    set(second_path "${WORK}/vmcli-schema-second.json")
    execute_process(COMMAND "${VM}" vm --dump-schema
                    OUTPUT_FILE "${second_path}"
                    ERROR_VARIABLE second_error
                    RESULT_VARIABLE second_code)
    if(NOT second_code EQUAL 0 OR NOT second_error STREQUAL "")
        message(FATAL_ERROR "the second --dump-schema run failed: ${second_error}")
    endif()
    file(SHA256 "${document_path}" actual_hash)
    file(SHA256 "${second_path}" second_hash)
    if(NOT actual_hash STREQUAL second_hash)
        message(FATAL_ERROR "two --dump-schema runs printed different bytes")
    endif()
    file(SHA256 "${GOLDEN}" expected_hash)
    if(NOT actual_hash STREQUAL expected_hash)
        message(FATAL_ERROR
            "--dump-schema does not equal the golden ${GOLDEN} byte for byte "
            "(sha256 ${actual_hash}, expected ${expected_hash}); the family document "
            "is a reviewed diff, not a per-VM one")
    endif()
    message(STATUS "--dump-schema equals the golden byte for byte (sha256 ${actual_hash})")
elseif(MODE STREQUAL "validate")
    foreach(required NODE SCHEMA VALIDATOR)
        if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
            message(FATAL_ERROR "${required} is required for MODE=validate")
        endif()
    endforeach()
    if(NOT EXISTS "${SCHEMA}")
        message(FATAL_ERROR "the JSON schema is missing: ${SCHEMA}")
    endif()
    if(NOT EXISTS "${VALIDATOR}")
        message(FATAL_ERROR "the schema validator is missing: ${VALIDATOR}")
    endif()
    execute_process(COMMAND "${NODE}" "${VALIDATOR}" "${SCHEMA}" "${document_path}"
                    OUTPUT_VARIABLE validation
                    ERROR_VARIABLE validation_error
                    RESULT_VARIABLE validation_code)
    if(NOT validation_code EQUAL 0)
        message(FATAL_ERROR
            "the --dump-schema document does not satisfy ${SCHEMA}:\n"
            "${validation}${validation_error}")
    endif()
    message(STATUS "${validation}")
else()
    message(FATAL_ERROR "MODE must be 'golden' or 'validate', not '${MODE}'")
endif()
