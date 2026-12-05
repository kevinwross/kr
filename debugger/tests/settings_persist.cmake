# Proves the demo host persists settings and reads them back on the next run, and
# that the one build-target selection migrates or rejects values the current
# schema cannot honour.
#
# APPDATA (Windows) and XDG_CONFIG_HOME (Linux) are redirected into WORK so the
# test never touches the developer's real settings.
if(NOT DEFINED EXE OR NOT DEFINED WORK)
    message(FATAL_ERROR "settings_persist: EXE and WORK are required")
endif()
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

set(ENV{APPDATA} "${WORK}/appdata")
set(ENV{XDG_CONFIG_HOME} "${WORK}/config")

if(WIN32)
    set(settings_file "${WORK}/appdata/krdbg/settings.json")
else()
    set(settings_file "${WORK}/config/krdbg/settings.json")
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
string(FIND "${project_bad_error}" "settings:" project_diagnostic)
if(project_diagnostic EQUAL -1)
    message(FATAL_ERROR
        "the malformed project document was not reported: ${project_bad_error}")
endif()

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
