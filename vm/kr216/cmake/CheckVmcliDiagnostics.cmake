# The `krvm surface 1` diagnostic table for kr216 (docs/vm-cli.md, "Diagnostic
# wording" and "Deprecation policy"). Every row pins the exact one-line sentence,
# the exact status and an empty stdout, because scripts read these lines.
#
# The table is the data: `args@exit@stderr`, with `|` separating arguments, because
# a CMake list in a -D value would split on ';'. `{SEMI}` stands for a literal ';'
# inside the expected sentence, and `\n` starts a second line.
#
# The deprecation block also proves `--quiet`: the same alias prints its warning
# when the flag is absent, and only the run's own message when it is present, in
# either position.

if(NOT DEFINED VM)
    message(FATAL_ERROR "VM is required")
endif()

set(cases
    # Unknown options and the two-edit suggestion.
    "vm|image.kr216|--bogus@2@kr216: unknown option '--bogus'"
    "vm|image.kr216|--max-step@2@kr216: unknown option '--max-step'{SEMI} did you mean '--max-steps'?"
    # A foreign namespace is named even when the other VM declares nothing, and an
    # unknown name inside kr216's own namespace stays an unknown option.
    "vm|image.kr216|--kr16.raw@2@kr216: '--kr16.raw' is a kr16 option, not valid for kr216"
    "vm|image.kr216|--kr232.frame-hash@2@kr216: '--kr232.frame-hash' is a kr232 option, not valid for kr216"
    "vm|image.kr216|--kr216.raw@2@kr216: unknown option '--kr216.raw'"
    # Core rows this VM does not carry are unknown spellings, not silent no-ops:
    # --trace/--stats are scoped to kr32|kr232, --display-source to kr232, and
    # --base is each VM's loader contract (kr216 images carry their own addresses).
    "vm|image.kr216|--trace@2@kr216: unknown option '--trace'"
    "vm|image.kr216|--stats@2@kr216: unknown option '--stats'"
    "vm|image.kr216|--display-source|text@2@kr216: unknown option '--display-source'"
    "vm|image.kr216|--base|0x100@2@kr216: unknown option '--base'"
    # Values: a bad display mode, a bad enum, a missing value, the missing image, an
    # extra positional, and an address wider than the VM's 16-bit space (checked by
    # the VM after the family parser accepted the 32-bit value).
    "vm|image.kr216|--display=bogus@2@kr216: invalid value for '--display': 'bogus' (expected one of auto|window|headless|null)"
    "vm|image.kr216|--screenshot=@2@kr216: invalid value for '--screenshot': '' (expected a non-empty path)"
    "vm|image.kr216|--exit-policy|strict@2@kr216: invalid value for '--exit-policy': 'strict' (expected one of legacy|family)"
    "vm|image.kr216|--max-steps@2@kr216: option '--max-steps' needs a value (<n>)"
    "vm@2@kr216: vm needs an image path"
    "vm|one.kr216|two.kr216@2@kr216: unexpected argument 'two.kr216'{SEMI} the image is the only positional argument"
    "vm|image.kr216|--watch|0x10000@2@kr216: invalid value for '--watch': '0x10000' (out of range: at most 65535)"
    "vm|image.kr216|--break|65536@2@kr216: invalid value for '--break': '65536' (out of range: at most 65535)"

    # Deprecation warnings. The run stops at the unreadable image after the option
    # loop, so the warning sentence is the only output the alias adds.
    "vm|image.kr216|--max-instructions|5@2@kr216: '--max-instructions' is deprecated{SEMI} use '--max-steps' (removed at next major release)\nkr216: cannot open image.kr216"
    "vm|image.kr216|--display-dump@2@kr216: '--display-dump' is deprecated{SEMI} use '--kr216.display-dump' (removed at next major release)\nkr216: cannot open image.kr216"
    "vm|image.kr216|--dump-disassembly@2@kr216: '--dump-disassembly' is deprecated{SEMI} use '--kr216.dump-disassembly' (removed at next major release)\nkr216: cannot open image.kr216"
    "vm|image.kr216|--input|hey!@2@kr216: '--input' is deprecated{SEMI} use '--console-input' (removed at next major release)\nkr216: cannot open image.kr216"
    "vm|image.kr216|--inputfile|missing.txt@2@kr216: '--inputfile' is deprecated{SEMI} use '--console-inputfile' (removed at next major release)\nkr216: cannot open missing.txt"
    # --quiet suppresses the deprecation sentence and nothing else, before or after
    # the deprecated spelling.
    "vm|image.kr216|--quiet|--max-instructions|5@2@kr216: cannot open image.kr216"
    "vm|image.kr216|--max-instructions|5|--quiet@2@kr216: cannot open image.kr216"
    "vm|image.kr216|--quiet|--inputfile|missing.txt@2@kr216: cannot open missing.txt"
)

set(index 0)
foreach(entry IN LISTS cases)
    string(REPLACE "@" ";" fields "${entry}")
    list(GET fields 0 args)
    list(GET fields 1 expected_code)
    list(GET fields 2 expected_stderr_raw)
    string(REPLACE "{SEMI}" ";" expected_stderr "${expected_stderr_raw}")

    string(REPLACE "|" ";" argv "${args}")
    execute_process(COMMAND "${VM}" ${argv}
                    OUTPUT_VARIABLE output
                    ERROR_VARIABLE error
                    RESULT_VARIABLE code)
    if(NOT code EQUAL expected_code)
        message(FATAL_ERROR
            "case ${index}: expected exit ${expected_code}, got ${code}\n"
            "argv: ${args}\nstdout:\n${output}\nstderr:\n${error}")
    endif()
    set(expected "${expected_stderr}\n")
    if(NOT error STREQUAL expected)
        message(FATAL_ERROR
            "case ${index}: stderr mismatch for '${args}'\n"
            "expected:\n${expected}\nactual:\n${error}")
    endif()
    if(NOT output STREQUAL "")
        message(FATAL_ERROR "case ${index}: stdout should be empty, got:\n${output}")
    endif()
    math(EXPR index "${index} + 1")
endforeach()

message(STATUS "${index} diagnostic cases matched")
