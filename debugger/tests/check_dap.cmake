# Drives a real krdbg_demo binary over the Debug Adapter Protocol and asserts
# the transcript.
#
# The protocol runs on the process's own stdin/stdout, so the whole conversation
# is scripted in advance as one Content-Length framed transcript. The server is
# synchronous and answers requests in order, which makes a pre-written
# conversation deterministic: the only values the script has to predict are the
# ids the adapter allocates (frame ids start at 1, the first Locals scope gets
# variablesReference 100).
#
# The breakpoint line is looked up from the fixture source by token, never
# hard-coded, so a fixture regeneration that shifts lines does not silently
# turn this row into "set a breakpoint nowhere, then pass on the never-fired
# path": every expected event is asserted by substring.
#
# Parameters (all required unless noted):
#   DEMO         path to krdbg_demo
#   MODE         launch  - no image on the command line; the launch request
#                          names the image and the DAP loader loads it
#                attach  - the image is loaded by the command line; attach
#                          uses it
#   IMAGE        fixture container image
#   IMAGE_FLAG   VM selector for attach mode ("--kr32"/"--kr232")
#   SOURCE       fixture source file (absolute) used to find the break line
#   SOURCE_PATH  the path recorded in the image, as the client sends it
#   SOURCE_TAIL  the recorded path tail expected inside the resolved stack path
#   BREAK_TOKEN  unique token on the line to break on
#   FUNCTION     function expected at the top of the stack
#   VARIABLE     local expected in the Locals scope
#   EVAL_LITERAL integer literal to evaluate
#   SOURCE_TOKEN text expected in the `source` response content
#   RUN_TO_EXIT  ON when the guest runs to a clean halt after the breakpoint
#   REPO_ROOT    checkout root (the process working directory)
#   WORK         scratch directory
#   FRONTEND     optional: drive `<vm> dbg --dap` for this VM (kr32/kr216/
#                kr232) instead of `krdbg_demo --dap`. The VM takes an attach
#                image positionally and reads settings through KRDBG_SETTINGS,
#                because its surface has no --settings option.

foreach(required DEMO MODE IMAGE SOURCE SOURCE_PATH SOURCE_TAIL BREAK_TOKEN
                 FUNCTION VARIABLE EVAL_LITERAL SOURCE_TOKEN RUN_TO_EXIT
                 REPO_ROOT WORK)
    if(NOT DEFINED ${required})
        message(FATAL_ERROR "check_dap.cmake: ${required} is not set")
    endif()
endforeach()

file(TO_CMAKE_PATH "${IMAGE}" IMAGE_PATH)
file(TO_CMAKE_PATH "${REPO_ROOT}" REPO_ROOT_PATH)
file(MAKE_DIRECTORY "${WORK}")

# --- the breakpoint line ------------------------------------------------------
file(STRINGS "${SOURCE}" _source_lines)
set(_line 0)
set(_matches 0)
set(_break_line 0)
foreach(_text IN LISTS _source_lines)
    math(EXPR _line "${_line} + 1")
    string(FIND "${_text}" "${BREAK_TOKEN}" _position)
    if(NOT _position EQUAL -1)
        math(EXPR _matches "${_matches} + 1")
        set(_break_line "${_line}")
    endif()
endforeach()
if(NOT _matches EQUAL 1)
    message(FATAL_ERROR
        "check_dap.cmake: token '${BREAK_TOKEN}' occurs ${_matches} times in "
        "${SOURCE} (need exactly one)")
endif()
message(STATUS "dap: breakpoint token '${BREAK_TOKEN}' is line ${_break_line}")

# --- the scripted conversation ------------------------------------------------
set(_source_object
    "\"source\":{\"name\":\"${SOURCE_PATH}\",\"path\":\"${SOURCE_PATH}\"}")
set(_transcript "")
set(_sequence 0)
set(_seq_continue_first 0)

macro(dap_request command body)
    math(EXPR _sequence "${_sequence} + 1")
    if("${command}" STREQUAL "continue" AND "${_seq_continue_first}" EQUAL 0)
        set(_seq_continue_first "${_sequence}")
    endif()
    set(_payload
        "{\"seq\":${_sequence},\"type\":\"request\",\"command\":\"${command}\",\"arguments\":${body}}")
    string(LENGTH "${_payload}" _payload_length)
    string(APPEND _transcript
        "Content-Length: ${_payload_length}\r\n\r\n${_payload}")
    set(_seq_${command} "${_sequence}")
endmacro()

dap_request(initialize "{\"clientID\":\"krdbg-check\",\"clientName\":\"check_dap.cmake\",\"linesStartAt1\":true,\"columnsStartAt1\":true,\"pathFormat\":\"path\"}")
if(MODE STREQUAL "launch")
    dap_request(launch "{\"program\":\"${IMAGE_PATH}\",\"stopAtEntry\":true}")
else()
    dap_request(attach "{\"stopAtEntry\":true}")
endif()
dap_request(setBreakpoints "{${_source_object},\"breakpoints\":[{\"line\":${_break_line}}]}")
dap_request(configurationDone "{}")
dap_request(continue "{\"threadId\":1}")
dap_request(threads "{}")
dap_request(stackTrace "{\"threadId\":1}")
dap_request(scopes "{\"frameId\":1}")
dap_request(variables "{\"variablesReference\":100,\"frameId\":1}")
dap_request(evaluate "{\"expression\":\"${EVAL_LITERAL}\",\"frameId\":1,\"context\":\"watch\"}")
dap_request(evaluate "{\"expression\":\"$pc\",\"frameId\":1,\"context\":\"hover\"}")
dap_request(source "{${_source_object},\"sourceReference\":0}")
dap_request(next "{\"threadId\":1,\"granularity\":\"line\"}")
if(RUN_TO_EXIT)
    dap_request(continue "{\"threadId\":1}")
endif()
dap_request(disconnect "{\"terminateDebuggee\":true}")
set(_expected_requests "${_sequence}")
set(_seq_disconnect "${_sequence}")

string(LENGTH "${_transcript}" _transcript_bytes)
message(STATUS "dap: transcript ${_transcript_bytes} bytes, ${_sequence} requests")
file(WRITE "${WORK}/transcript.txt" "${_transcript}")

# --- run the real binary ------------------------------------------------------
if(DEFINED FRONTEND AND NOT FRONTEND STREQUAL "")
    # The shipped spelling: `<vm> dbg --dap`. The VM names its own target, takes
    # the attach image as its positional argument, and reads the settings path
    # from the environment.
    set(_demo_arguments dbg --dap --source-root "${REPO_ROOT_PATH}")
    if(MODE STREQUAL "attach")
        list(APPEND _demo_arguments "${IMAGE_PATH}")
    endif()
    set(ENV{KRDBG_SETTINGS} "${WORK}/settings.json")
else()
    set(_demo_arguments --dap --settings "${WORK}/settings.json"
        --source-root "${REPO_ROOT_PATH}")
    if(MODE STREQUAL "attach")
        list(APPEND _demo_arguments "${IMAGE_FLAG}" "${IMAGE_PATH}")
    endif()
endif()

execute_process(
    COMMAND "${DEMO}" ${_demo_arguments}
    INPUT_FILE "${WORK}/transcript.txt"
    OUTPUT_VARIABLE _output
    ERROR_VARIABLE _error
    RESULT_VARIABLE _result
    TIMEOUT 120)
if(NOT _result EQUAL 0)
    message(FATAL_ERROR
        "check_dap.cmake: krdbg_demo exited ${_result}\nstdout:\n${_output}\nstderr:\n${_error}")
endif()

# --- assertions ---------------------------------------------------------------
set(_checks 0)
function(check_transcript name needle)
    string(FIND "${_output}" "${needle}" _at)
    if(_at EQUAL -1)
        message(FATAL_ERROR
            "check_dap.cmake: ${name} missing from the transcript ('${needle}')\n"
            "stdout:\n${_output}\nstderr:\n${_error}")
    endif()
    math(EXPR _checks "${_checks} + 1")
    set(_checks "${_checks}" PARENT_SCOPE)
    message(STATUS "dap: ok ${name}")
endfunction()

check_transcript("initialize response"
    "\"request_seq\":${_seq_initialize},\"success\":true,\"command\":\"initialize\"")
check_transcript("initialize advertises configurationDone"
    "\"supportsConfigurationDoneRequest\":true")
check_transcript("initialize advertises readMemory"
    "\"supportsReadMemoryRequest\":true")
check_transcript("initialized event" "\"event\":\"initialized\"")
if(MODE STREQUAL "launch")
    check_transcript("launch response"
        "\"request_seq\":${_seq_launch},\"success\":true,\"command\":\"launch\"")
else()
    check_transcript("attach response"
        "\"request_seq\":${_seq_attach},\"success\":true,\"command\":\"attach\"")
endif()
check_transcript("breakpoint at the fixture line" "\"line\":${_break_line}")
check_transcript("breakpoint verified" "\"verified\":true")
check_transcript("configurationDone response"
    "\"request_seq\":${_seq_configurationDone},\"success\":true,\"command\":\"configurationDone\"")
check_transcript("stopped at entry" "\"reason\":\"entry\"")
check_transcript("continue response"
    "\"request_seq\":${_seq_continue_first},\"success\":true,\"command\":\"continue\"")
check_transcript("stopped on the breakpoint" "\"reason\":\"breakpoint\"")
check_transcript("hit breakpoint id reported" "\"hitBreakpointIds\":[1]")
check_transcript("threads listed"
    "\"request_seq\":${_seq_threads},\"success\":true,\"command\":\"threads\"")
check_transcript("stack frame in the fixture function" "\"name\":\"${FUNCTION}\"")
# The adapter resolves the recorded source path against the configured source
# root, so the frame carries a checkout-absolute path. Its tail is the recorded
# path, which proves the frame still names the fixture source.
check_transcript("stack frame names the fixture source" "${SOURCE_TAIL}")
check_transcript("Locals scope" "\"name\":\"Locals\"")
check_transcript("Registers scope" "\"name\":\"Registers\"")
check_transcript("locals contain the fixture variable" "\"name\":\"${VARIABLE}\"")
check_transcript("integer literal evaluate" "\"result\":\"${EVAL_LITERAL}\"")
check_transcript("register evaluate" "\"result\":\"0x")
check_transcript("source content served" "${SOURCE_TOKEN}")
check_transcript("step stopped event" "\"reason\":\"step\"")
if(RUN_TO_EXIT)
    check_transcript("guest exited" "\"event\":\"exited\"")
    check_transcript("terminated event" "\"event\":\"terminated\"")
endif()
check_transcript("disconnect response"
    "\"request_seq\":${_seq_disconnect},\"success\":true,\"command\":\"disconnect\"")
if(_output MATCHES "unsupported request")
    message(FATAL_ERROR "check_dap.cmake: a request was reported unsupported")
endif()

message(STATUS
    "dap: ${_checks} checks passed over ${_expected_requests} requests (${MODE})")
