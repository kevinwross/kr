# The `krvm surface 1` diagnostic table for kr232 (docs/vm-cli.md, "Diagnostic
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
    # Every run is headless: presentation is on by default, so automation opts out
    # with --display=null even where the run stops before a presenter is created.
    # Unknown options and the two-edit suggestion.
    "vm|image.kr232|--display=null|--bogus@2@kr232: unknown option '--bogus'"
    "vm|image.kr232|--display=null|--max-step@2@kr232: unknown option '--max-step'{SEMI} did you mean '--max-steps'?"
    # A foreign namespace is named even when the other VM declares nothing, and an
    # unknown name inside kr232's own namespace stays an unknown option.
    "vm|image.kr232|--display=null|--kr16.raw@2@kr232: '--kr16.raw' is a kr16 option, not valid for kr232"
    "vm|image.kr232|--display=null|--kr232.raw@2@kr232: unknown option '--kr232.raw'"
    "vm|image.kr232|--display=null|--kr216.display-dump@2@kr232: '--kr216.display-dump' is a kr216 option, not valid for kr232"
    # Values: a bad enum, a missing value, the missing image, an extra positional.
    "vm|image.kr232|--display=null|--exit-policy|strict@2@kr232: invalid value for '--exit-policy': 'strict' (expected one of legacy|family)"
    "vm|image.kr232|--display=null|--max-steps@2@kr232: option '--max-steps' needs a value (<n>)"
    "vm|--display=null@2@kr232: vm needs an image path"
    "vm|--display=null|one.kr232|two.kr232@2@kr232: unexpected argument 'two.kr232'{SEMI} the image is the only positional argument"
    # The executable-level command word is still checked by hand.
    "--bogus@2@kr232: unknown command '--bogus'{SEMI} try 'kr232 --help'"

    # Deprecation warnings. The run stops at the unreadable image after the option
    # loop, so the warning sentence is the only output the alias adds.
    "vm|image.kr232|--display=null|--frame-hash@2@kr232: '--frame-hash' is deprecated{SEMI} use '--kr232.frame-hash' (removed at next major release)\nkr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--transcript|--input|hey!@2@kr232: '--transcript' is deprecated{SEMI} use '--kr232.transcript' (removed at next major release)\nkr232: '--input' is deprecated{SEMI} use '--display-input' (removed at next major release)\nkr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--user|program.kr232@2@kr232: '--user' is deprecated{SEMI} use '--kr232.user' (removed at next major release)\nkr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--inputfile|missing.txt@2@kr232: '--inputfile' is deprecated{SEMI} use '--display-inputfile' (removed at next major release)\nkr232: cannot read 'missing.txt'"
    # --quiet suppresses the deprecation sentence and nothing else, before or after
    # the deprecated spelling.
    "vm|image.kr232|--display=null|--quiet|--frame-hash@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--frame-hash|--quiet@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--quiet|--transcript|--input|hey!@2@kr232: cannot read 'image.kr232'"
    "vm|image.kr232|--display=null|--quiet|--inputfile|missing.txt@2@kr232: cannot read 'missing.txt'"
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
