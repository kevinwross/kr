# Checks the size tier's contract on the emitted object: the `.text` section at
# the candidate level is not larger than at the baseline level, and is strictly
# smaller when the fixture is one whose policy the size tier changes.
#
# The measurement reads the KRO object's section table (docs/object.md, frozen
# v1): `.text` is every section with type `text` (1), so a target that emits one
# section per function sums them. `-O2` and `-Os` share the IR pipeline, so the
# only reason the two differ is the size policy; a fixture where they do not
# differ is a measurement of "no regression", not of the policy.
#
# Required: KRC, SOURCE, WORK, LEVEL_BASELINE, LEVEL_CANDIDATE
# Optional: KRC_TARGET (kr32 is the default)
#           EXPECT_SMALLER (the candidate must be strictly smaller, not equal)
#           EMIT_OBJECT (pass --emit-object; required for a KR16 object)

if(NOT DEFINED KRC OR NOT DEFINED SOURCE OR NOT DEFINED WORK OR
   NOT DEFINED LEVEL_BASELINE OR NOT DEFINED LEVEL_CANDIDATE)
    message(FATAL_ERROR
        "KRC, SOURCE, WORK, LEVEL_BASELINE and LEVEL_CANDIDATE are required")
endif()
file(MAKE_DIRECTORY "${WORK}")

set(target_args)
if(DEFINED KRC_TARGET AND NOT KRC_TARGET STREQUAL "")
    list(APPEND target_args "--target=${KRC_TARGET}")
endif()
set(emit_args)
if(DEFINED EMIT_OBJECT AND EMIT_OBJECT)
    list(APPEND emit_args --emit-object)
endif()

function(compile_level level output)
    execute_process(
        COMMAND "${KRC}" -c ${target_args} ${emit_args} "${level}" "${SOURCE}"
                -o "${output}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE stdout
        ERROR_VARIABLE stderr)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR
            "compilation failed at ${level}: ${stderr}${stdout}")
    endif()
endfunction()

# One little-endian integer of `bytes` at `offset` of the object.
function(read_little_endian object offset bytes out)
    set(value 0)
    set(weight 1)
    set(at ${offset})
    math(EXPR last "${offset} + ${bytes} - 1")
    while(at LESS_EQUAL last)
        file(READ "${object}" byte_hex OFFSET ${at} LIMIT 1 HEX)
        math(EXPR byte "0x${byte_hex}")
        math(EXPR value "${value} + ${byte} * ${weight}")
        math(EXPR weight "${weight} * 256")
        math(EXPR at "${at} + 1")
    endwhile()
    set(${out} ${value} PARENT_SCOPE)
endfunction()

# The sum of the sizes of every `text` section in the object.
function(text_bytes object out)
    read_little_endian("${object}" 24 4 sections)
    if(sections EQUAL 0)
        message(FATAL_ERROR "${object} has no sections")
    endif()
    set(total 0)
    set(index 0)
    while(index LESS sections)
        math(EXPR record "120 + ${index} * 64")
        math(EXPR type_offset "${record} + 4")
        math(EXPR size_offset "${record} + 24")
        read_little_endian("${object}" ${type_offset} 2 type)
        if(type EQUAL 1)
            read_little_endian("${object}" ${size_offset} 8 size)
            math(EXPR total "${total} + ${size}")
        endif()
        math(EXPR index "${index} + 1")
    endwhile()
    if(total EQUAL 0)
        message(FATAL_ERROR "${object} has no text section")
    endif()
    set(${out} ${total} PARENT_SCOPE)
endfunction()

set(baseline_object "${WORK}/baseline.kro")
set(candidate_object "${WORK}/candidate.kro")
compile_level("${LEVEL_BASELINE}" "${baseline_object}")
compile_level("${LEVEL_CANDIDATE}" "${candidate_object}")
text_bytes("${baseline_object}" baseline_bytes)
text_bytes("${candidate_object}" candidate_bytes)

if(candidate_bytes GREATER baseline_bytes)
    message(FATAL_ERROR
        "${LEVEL_CANDIDATE} text is ${candidate_bytes} bytes, larger than "
        "${LEVEL_BASELINE}'s ${baseline_bytes}: ${SOURCE}")
endif()
if(DEFINED EXPECT_SMALLER AND EXPECT_SMALLER AND
   candidate_bytes EQUAL baseline_bytes)
    message(FATAL_ERROR
        "${LEVEL_CANDIDATE} text equals ${LEVEL_BASELINE}'s "
        "${baseline_bytes} bytes: the size policy did not change this fixture")
endif()
math(EXPR delta "${baseline_bytes} - ${candidate_bytes}")
message(STATUS
    "size: ${LEVEL_BASELINE} ${baseline_bytes} bytes, ${LEVEL_CANDIDATE} "
    "${candidate_bytes} bytes (${delta} bytes smaller): ${SOURCE}")
