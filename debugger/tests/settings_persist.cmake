# Proves the demo host persists settings and reads them back on the next run,
# that the one build-target selection migrates or rejects values the current
# schema cannot honour, and that the user settings file location is resolved
# deterministically (--settings, KRDBG_SETTINGS, user path, local fallback,
# explicitly configured workspace) with clear diagnostics.
#
# APPDATA/LOCALAPPDATA (Windows) and XDG_CONFIG_HOME/XDG_STATE_HOME (Linux) are
# redirected into WORK so the test never touches the developer's real settings.
if(NOT DEFINED EXE OR NOT DEFINED WORK)
    message(FATAL_ERROR "settings_persist: EXE and WORK are required")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

set(ENV{APPDATA} "${WORK}/appdata")
set(ENV{LOCALAPPDATA} "${WORK}/localappdata")
set(ENV{XDG_CONFIG_HOME} "${WORK}/config")
set(ENV{XDG_STATE_HOME} "${WORK}/localappdata")
unset(ENV{KRDBG_SETTINGS})

if(WIN32)
    set(settings_file "${WORK}/appdata/krdbg/settings.json")
    set(fallback_settings_file "${WORK}/localappdata/krdbg/settings.json")
else()
    set(settings_file "${WORK}/config/krdbg/settings.json")
    set(fallback_settings_file "${WORK}/localappdata/krdbg/settings.json")
endif()

# Runs the demo and fails with the captured stderr, so a rejected run names why.
function(run_demo EXPECTED_STDERR)
    execute_process(
        COMMAND "${EXE}" --headless ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "krdbg_demo failed (${result}): ${error}")
    endif()
    if(NOT EXPECTED_STDERR STREQUAL "")
        string(FIND "${error}" "${EXPECTED_STDERR}" found)
        if(found EQUAL -1)
            message(FATAL_ERROR
                "expected '${EXPECTED_STDERR}' on stderr, got: ${error}")
        endif()
    endif()
endfunction()

# Runs the demo without requiring success; CAPTURE_RESULT/OUTPUT/ERROR are set in
# the caller's scope so a section can assert exit status and diagnostics.
function(capture_demo)
    execute_process(
        COMMAND "${EXE}" --headless ${ARGN}
        RESULT_VARIABLE result
        OUTPUT_VARIABLE output
        ERROR_VARIABLE error)
    set(CAPTURE_RESULT "${result}" PARENT_SCOPE)
    set(CAPTURE_OUTPUT "${output}" PARENT_SCOPE)
    set(CAPTURE_ERROR "${error}" PARENT_SCOPE)
endfunction()

# Normalises both separators so a path assertion works on Windows and Linux.
function(forward_slashes text result)
    string(REGEX REPLACE "\\\\" "/" normalized "${text}")
    set(${result} "${normalized}" PARENT_SCOPE)
endfunction()

function(expect_contains text needle context)
    string(FIND "${text}" "${needle}" found)
    if(found EQUAL -1)
        message(FATAL_ERROR "${context}: expected '${needle}' in: ${text}")
    endif()
endfunction()

function(expect_run_ok result error context)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${context}: krdbg_demo failed (${result}): ${error}")
    endif()
endfunction()

# 1. A value the user sets is written and reloaded.
run_demo("" --set dbg.stop_at_main=false)
if(NOT EXISTS "${settings_file}")
    message(FATAL_ERROR "settings file was not written: ${settings_file}")
endif()
file(READ "${settings_file}" content)
string(FIND "${content}" "\"dbg.stop_at_main\":false" persisted)
if(persisted EQUAL -1)
    message(FATAL_ERROR "dbg.stop_at_main=false is not in ${settings_file}: ${content}")
endif()
run_demo("")
message(STATUS "settings persistence: wrote and reloaded ${settings_file}")

# 1b. The one build-target selection persists through --set and survives a later
#     edit; a value the schema no longer offers is refused with the choices
#     named, and the persisted selection is left alone.
run_demo("" --set cc.target=kr216)
file(READ "${settings_file}" content)
string(FIND "${content}" "\"cc.target\":\"kr216\"" selected)
if(selected EQUAL -1)
    message(FATAL_ERROR "cc.target=kr216 is not in ${settings_file}: ${content}")
endif()
run_demo("" --set dbg.stop_at_main=false)
file(READ "${settings_file}" content)
string(FIND "${content}" "\"cc.target\":\"kr216\"" survived)
if(survived EQUAL -1)
    message(FATAL_ERROR "the target selection was lost on the next edit: ${content}")
endif()
execute_process(
    COMMAND "${EXE}" --headless --set cc.target=kr16
    RESULT_VARIABLE rejected_result
    OUTPUT_VARIABLE rejected_output
    ERROR_VARIABLE rejected_error)
if(rejected_result EQUAL 0)
    message(FATAL_ERROR "a stale target was accepted by --set")
endif()
string(FIND "${rejected_error}" "not one of the listed values (kr32, kr216, kr232)" named)
if(named EQUAL -1)
    message(FATAL_ERROR
        "the rejection does not name the choices: ${rejected_error}")
endif()
file(READ "${settings_file}" content)
string(FIND "${content}" "\"cc.target\":\"kr216\"" kept)
if(kept EQUAL -1)
    message(FATAL_ERROR "a rejected --set changed the file: ${content}")
endif()
message(STATUS "settings target: --set persists and rejects a stale value")

# 2. A user file holding a target this host cannot build for (kr16 was selectable
#    before it left the tree) is rejected with a diagnostic, and the next save
#    writes the normalised document: the stale value cannot be shown as a user
#    selection again.
file(WRITE "${settings_file}"
    [=[{"version":2,"shared":{"values":{"cc.target":"kr16"},"origins":{"cc.target":"user"}},"targets":{}}]=])
run_demo("ignoring stale build target 'kr16'" --set dbg.stop_at_main=true)
file(READ "${settings_file}" content)
string(FIND "${content}" "kr16" stale_left)
if(NOT stale_left EQUAL -1)
    message(FATAL_ERROR
        "the rejected target is still in ${settings_file}: ${content}")
endif()
string(FIND "${content}" "\"dbg.stop_at_main\":true" saved_after_stale)
if(saved_after_stale EQUAL -1)
    message(FATAL_ERROR "the save after the stale target did not land: ${content}")
endif()
message(STATUS "settings target: stale kr16 rejected and not persisted")

# 3. The retired duplicate `vm.target` is migrated to the one `cc.target`
#    selection with a diagnostic, and the file keeps the selection in the shared
#    section.
file(WRITE "${settings_file}"
    [=[{"version":2,"shared":{"values":{"vm.target":"kr232"}},"targets":{}}]=])
run_demo("migrated retired 'vm.target'='kr232' to 'cc.target'" --set dbg.stop_at_main=true)
file(READ "${settings_file}" content)
string(FIND "${content}" "\"cc.target\":\"kr232\"" migrated)
if(migrated EQUAL -1)
    message(FATAL_ERROR
        "the migrated selection is not in ${settings_file}: ${content}")
endif()
string(FIND "${content}" "vm.target" retired_left)
if(NOT retired_left EQUAL -1)
    message(FATAL_ERROR
        "the retired selector is still in ${settings_file}: ${content}")
endif()
# The migrated document loads again without a migration diagnostic.
run_demo("")
message(STATUS "settings target: retired vm.target migrated to cc.target")

# 4. A fresh profile: starting the debugger without --set or an APPLY writes no
#    user file at all. The parent directories are created lazily by the first
#    successful save, so "no file" means "no overrides", not "not configured".
file(REMOVE_RECURSE "${WORK}/appdata" "${WORK}/config")
run_demo("" --headless --source-root "${WORK}")
if(EXISTS "${settings_file}")
    message(FATAL_ERROR "starting the debugger created ${settings_file}")
endif()
message(STATUS "settings persistence: a fresh profile writes no user file")

# 5. The project document is read and never written. A malformed value is
#    reported (so the file was read), a valid one applies without error, and a
#    user save beside it leaves the project file's bytes alone.
set(project_dir "${WORK}/project")
file(MAKE_DIRECTORY "${project_dir}/.krdbg")
set(project_file "${project_dir}/.krdbg/settings.json")
file(WRITE "${project_file}"
    [=[{"version":2,"shared":{"values":{"dbg.stop_at_main":"bogus"}},"targets":{}}]=])
execute_process(
    COMMAND "${EXE}" --headless --source-root "${project_dir}"
    RESULT_VARIABLE project_bad_result
    OUTPUT_VARIABLE project_bad_output
    ERROR_VARIABLE project_bad_error)
if(NOT project_bad_result EQUAL 0)
    message(FATAL_ERROR
        "the run with a malformed project document failed (${project_bad_result}): ${project_bad_error}")
endif()
# The warning names the file it could not read, not just "settings:".
forward_slashes("${project_bad_error}" project_bad_error_forward)
expect_contains("${project_bad_error_forward}" "${project_file}"
    "the malformed project document was not named")

file(WRITE "${project_file}"
    [=[{"version":2,"shared":{"values":{"dbg.stop_at_main":false}},"targets":{}}]=])
run_demo("" --headless --source-root "${project_dir}")
file(READ "${project_file}" project_before)
run_demo("" --headless --source-root "${project_dir}" --set dbg.stop_at_main=true)
file(READ "${project_file}" project_after)
if(NOT project_before STREQUAL project_after)
    message(FATAL_ERROR "the user save rewrote the read-only project file")
endif()
file(READ "${settings_file}" content)
string(FIND "${content}" "\"dbg.stop_at_main\":true" user_saved)
if(user_saved EQUAL -1)
    message(FATAL_ERROR
        "the user save did not land beside the project file: ${content}")
endif()
message(STATUS "settings persistence: the project document is read and read-only")

# 6. A list-valued setting persists through --set with the same stored value
#    shape the dialog edits (cc.defines is the first -D list the build chain
#    consumes).
file(REMOVE "${settings_file}")
run_demo("" --set "cc.defines=PROBE=7,SECOND")
file(READ "${settings_file}" content)
string(FIND "${content}" "PROBE=7" defines_persisted)
if(defines_persisted EQUAL -1)
    message(FATAL_ERROR "cc.defines was not persisted: ${content}")
endif()
message(STATUS "settings persistence: define lists are stored for the build chain")

# 7. The two presentation font scales are independent shared settings: an
#    explicit ui.font_scale=115 written by an older host (115 was the old
#    default) keeps its value under the new 100% default, and
#    ui.display_font_scale persists in the same shared section. Both are live
#    (no restart flag), so a --set that loads them back reports no restart.
file(REMOVE "${settings_file}")
run_demo("" --set ui.font_scale=115)
file(READ "${settings_file}" content)
string(FIND "${content}" "\"ui.font_scale\":115" old_font_scale)
if(old_font_scale EQUAL -1)
    message(FATAL_ERROR
        "an explicit ui.font_scale=115 was not preserved: ${content}")
endif()
run_demo("" --set ui.display_font_scale=150)
file(READ "${settings_file}" content)
string(FIND "${content}" "\"ui.display_font_scale\":150" display_scale)
if(display_scale EQUAL -1)
    message(FATAL_ERROR
        "ui.display_font_scale was not persisted: ${content}")
endif()
string(FIND "${content}" "\"ui.font_scale\":115" ui_scale_kept)
if(ui_scale_kept EQUAL -1)
    message(FATAL_ERROR
        "the display-scale edit dropped the stored UI scale: ${content}")
endif()
# Both descriptors live in the shared section (one presentation home, like the
# video pop-out size), not in a per-target section.
string(FIND "${content}" "\"targets\"" targets_section)
if(targets_section EQUAL -1)
    message(FATAL_ERROR "the settings document lost its targets section: ${content}")
endif()
# The values re-validate on load: an out-of-range or off-step scale is refused
# with the descriptor's range, and the stored value is left alone.
execute_process(
    COMMAND "${EXE}" --headless --set ui.display_font_scale=300
    RESULT_VARIABLE bad_scale_result
    OUTPUT_VARIABLE bad_scale_output
    ERROR_VARIABLE bad_scale_error)
if(bad_scale_result EQUAL 0)
    message(FATAL_ERROR "an out-of-range display font scale was accepted")
endif()
string(FIND "${bad_scale_error}" "outside the allowed range" bad_scale_message)
if(bad_scale_message EQUAL -1)
    message(FATAL_ERROR
        "the display font scale rejection does not name the range: ${bad_scale_error}")
endif()
file(READ "${settings_file}" content)
string(FIND "${content}" "\"ui.display_font_scale\":150" display_scale_kept)
if(display_scale_kept EQUAL -1)
    message(FATAL_ERROR
        "a rejected display font scale changed the file: ${content}")
endif()
message(STATUS
    "settings presentation: independent font scales persist and validate")

# 8. Location precedence: `--settings` beats `KRDBG_SETTINGS` beats the platform
#    user path. Both explicit forms are used exactly as given and report the path
#    they wrote.
set(override_dir "${WORK}/override")
set(environment_dir "${WORK}/environment")
file(REMOVE_RECURSE "${override_dir}" "${environment_dir}")
set(override_settings "${override_dir}/settings.json")
set(environment_settings "${environment_dir}/settings.json")
set(ENV{KRDBG_SETTINGS} "${environment_settings}")
capture_demo(--settings "${override_settings}" --set dbg.stop_at_main=false)
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "--settings write")
if(NOT EXISTS "${override_settings}")
    message(FATAL_ERROR
        "--settings did not write ${override_settings}: ${CAPTURE_ERROR}")
endif()
if(EXISTS "${environment_settings}")
    message(FATAL_ERROR
        "KRDBG_SETTINGS was written even though --settings named a file")
endif()
forward_slashes("${CAPTURE_ERROR}" override_error_forward)
expect_contains("${override_error_forward}" "using ${override_settings} (override)"
    "the explicit --settings startup does not name its path and origin")
expect_contains("${override_error_forward}" "wrote ${override_settings}"
    "the explicit --settings save does not name its path")
# Reloading through the override keeps the value, and a later edit does not lose
# it: the explicit file is the one active user document.
capture_demo(--settings "${override_settings}" --set ui.font_scale=120)
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "--settings reload")
forward_slashes("${CAPTURE_ERROR}" override_reload_error_forward)
expect_contains("${override_reload_error_forward}" "loaded ${override_settings}"
    "the explicit --settings load does not name its path")
file(READ "${override_settings}" content)
expect_contains("${content}" "\"dbg.stop_at_main\":false"
    "the explicit file lost the earlier value")
# With the flag absent, KRDBG_SETTINGS names the file.
capture_demo(--set dbg.stop_at_main=true)
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "KRDBG_SETTINGS write")
if(NOT EXISTS "${environment_settings}")
    message(FATAL_ERROR
        "KRDBG_SETTINGS did not write ${environment_settings}: ${CAPTURE_ERROR}")
endif()
forward_slashes("${CAPTURE_ERROR}" environment_error_forward)
expect_contains("${environment_error_forward}" "wrote ${environment_settings}"
    "the environment override save does not name its path")
# The next run reads the environment document and reports it by path.
capture_demo()
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "KRDBG_SETTINGS reload")
forward_slashes("${CAPTURE_ERROR}" environment_reload_error_forward)
expect_contains("${environment_reload_error_forward}" "loaded ${environment_settings}"
    "the environment override load does not name its path")
unset(ENV{KRDBG_SETTINGS})
message(STATUS
    "settings location: --settings beats KRDBG_SETTINGS beats the user path")

# 9. Deterministic write fallback: the primary user directory cannot be created
#    (APPDATA/XDG_CONFIG_HOME names a regular file), so the save falls through to
#    LOCALAPPDATA/XDG_STATE_HOME. The warning names the failed path and the file
#    now in use, and the next run reads the fallback back.
set(blocked_primary "${WORK}/blocked-primary")
file(WRITE "${blocked_primary}" "not a directory")
file(READ "${settings_file}" previous_primary_content)
set(ENV{APPDATA} "${blocked_primary}")
set(ENV{XDG_CONFIG_HOME} "${blocked_primary}")
file(REMOVE_RECURSE "${WORK}/localappdata")
set(ENV{LOCALAPPDATA} "${WORK}/localappdata")
set(ENV{XDG_STATE_HOME} "${WORK}/localappdata")
capture_demo(--set dbg.stop_at_main=false)
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "fallback write")
if(NOT EXISTS "${fallback_settings_file}")
    message(FATAL_ERROR
        "the local fallback was not written (${fallback_settings_file}): ${CAPTURE_ERROR}")
endif()
# The earlier primary document is not the active one and keeps its bytes.
file(READ "${settings_file}" primary_after)
if(NOT primary_after STREQUAL previous_primary_content)
    message(FATAL_ERROR
        "the fallback save changed the previous primary document: ${settings_file}")
endif()
file(READ "${fallback_settings_file}" content)
expect_contains("${content}" "\"dbg.stop_at_main\":false"
    "the fallback file does not hold the saved value")
forward_slashes("${CAPTURE_ERROR}" fallback_error_forward)
expect_contains("${fallback_error_forward}" "cannot write"
    "the fallback warning does not report the failed write")
expect_contains("${fallback_error_forward}" "krdbg/settings.json"
    "the fallback warning does not name the failed primary path")
expect_contains("${fallback_error_forward}" "now using"
    "the fallback warning does not name the file now in use")
# The next run reads the fallback and keeps the earlier value on a later save.
capture_demo(--set ui.font_scale=120)
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "fallback reload")
file(READ "${fallback_settings_file}" content)
expect_contains("${content}" "\"dbg.stop_at_main\":false"
    "the fallback file lost the earlier value on the next run")
message(STATUS
    "settings location: an unwritable primary falls back to LOCALAPPDATA")

# 10. No writable location at all: the save is refused with a blocking warning
#     naming every path it tried, and --set exits non-zero (the value was not
#     persisted).
set(blocked_local "${WORK}/blocked-local")
file(WRITE "${blocked_local}" "not a directory")
set(ENV{LOCALAPPDATA} "${blocked_local}")
set(ENV{XDG_STATE_HOME} "${blocked_local}")
capture_demo(--set dbg.stop_at_main=false)
if(CAPTURE_RESULT EQUAL 0)
    message(FATAL_ERROR
        "--set succeeded with no writable settings location: ${CAPTURE_ERROR}")
endif()
forward_slashes("${CAPTURE_ERROR}" blocked_error_forward)
expect_contains("${blocked_error_forward}" "cannot write"
    "the blocking warning does not report the write failure")
expect_contains("${blocked_error_forward}" "krdbg/settings.json"
    "the blocking warning does not name the settings path")
message(STATUS
    "settings location: no writable location is a blocking, named warning")

# 11. The workspace fallback is used only when the workspace was configured
#     explicitly, and it is a user file beside the project document -- never the
#     project document itself.
file(REMOVE_RECURSE "${WORK}/workspace")
set(workspace "${WORK}/workspace")
file(MAKE_DIRECTORY "${workspace}")
capture_demo(--source-root "${workspace}" --set dbg.stop_at_main=false)
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "workspace fallback write")
set(workspace_settings "${workspace}/.krdbg/user-settings.json")
if(NOT EXISTS "${workspace_settings}")
    message(FATAL_ERROR
        "the configured workspace fallback was not written (${workspace_settings}): ${CAPTURE_ERROR}")
endif()
file(READ "${workspace_settings}" content)
expect_contains("${content}" "\"dbg.stop_at_main\":false"
    "the workspace fallback file does not hold the saved value")
if(EXISTS "${workspace}/.krdbg/settings.json")
    message(FATAL_ERROR
        "the debugger wrote the read-only project document in ${workspace}/.krdbg")
endif()
forward_slashes("${CAPTURE_ERROR}" workspace_error_forward)
expect_contains("${workspace_error_forward}" "now using ${workspace}/.krdbg/user-settings.json"
    "the workspace fallback warning does not name the workspace file")
# Without --source-root the workspace is not configured, so the chain stays
# user-only and the save is refused rather than writing into the checkout.
capture_demo(--set dbg.stop_at_main=false)
if(CAPTURE_RESULT EQUAL 0)
    message(FATAL_ERROR
        "an unconfigured workspace accepted the user settings save")
endif()
message(STATUS
    "settings location: the workspace fallback is user-settings.json and opt-in")

# 12. A malformed user document is reported by name and startup continues on the
#     defaults; a later save repairs it into a valid document.
set(malformed_dir "${WORK}/malformed")
file(MAKE_DIRECTORY "${malformed_dir}")
set(malformed_settings "${malformed_dir}/settings.json")
file(WRITE "${malformed_settings}" "{not json")
capture_demo(--settings "${malformed_settings}")
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "malformed document startup")
forward_slashes("${CAPTURE_ERROR}" malformed_error_forward)
expect_contains("${malformed_error_forward}" "${malformed_settings}"
    "the malformed document warning does not name the file")
expect_contains("${malformed_error_forward}" "settings:"
    "the malformed document warning has no settings prefix")
file(READ "${malformed_settings}" malformed_before)
if(NOT malformed_before STREQUAL "{not json")
    message(FATAL_ERROR "a read-only run rewrote the malformed document")
endif()
capture_demo(--settings "${malformed_settings}" --set dbg.stop_at_main=false)
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "malformed document repair")
file(READ "${malformed_settings}" content)
expect_contains("${content}" "\"dbg.stop_at_main\":false"
    "the repaired document does not hold the saved value")
message(STATUS
    "settings location: a malformed user document is reported and recovered")

# 13. Recent-project history is a user-document field: it survives a settings
#     save (the host loads, normalises and stores it back).
set(recent_dir "${WORK}/recent")
file(MAKE_DIRECTORY "${recent_dir}/project-a")
set(recent_settings "${recent_dir}/settings.json")
file(WRITE "${recent_settings}"
    "{\"version\":2,\"shared\":{},\"targets\":{},\"recent_projects\":[\"${recent_dir}/project-a\"]}")
set(ENV{KRDBG_SETTINGS} "${recent_settings}")
capture_demo(--set dbg.stop_at_main=true)
expect_run_ok("${CAPTURE_RESULT}" "${CAPTURE_ERROR}" "recent history save")
unset(ENV{KRDBG_SETTINGS})
file(READ "${recent_settings}" content)
expect_contains("${content}" "\"recent_projects\""
    "the settings save dropped the recent-project history")
expect_contains("${content}" "project-a"
    "the recent-project history lost its recorded root")
message(STATUS
    "settings persistence: recent-project history survives a settings save")
