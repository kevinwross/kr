# 0086 — Version-3 multi-target project document

| | |
|---|---|
| Status | Accepted |
| Date | 2026-12-23 |
| Scope | `debugger/include/krdbg/project.h`, `debugger/src/core/project.cpp`, `debugger/tests/test_project.cpp`, [`docs/project-multi-target-v3.md`](../../../docs/project-multi-target-v3.md) |
| Supersedes | — |

## Context

The project workflow contract (ADR-free, recorded in
[`docs/project-workflow-implementation.md`](../../../docs/project-workflow-implementation.md) §5)
makes a project file single-target: `.kr32proj`, `.kr216proj` and `.kr232proj` each
name one target, and the document's `target` must agree with the extension. The
version-1 `.krproj` legacy document could enable several targets, but it is
read-only migration input: its per-target source add/exclude lists, automatic
vs manual runtime/library modes and object lists do not map onto the v2 model.

G-263(e) (gap register, "projects are single-target") asks for one project that
can carry several target profiles without losing the v2 contract or reopening
version 1. The owner-approved shape is a new version-3 document using the
`.krproj` extension: shared project fields at the top level and one profile per
target under `targets`. The file extension alone cannot identify it — legacy
version 1 already owns `.krproj` — so the document's `version` is the
discriminator.

## Decision

1. **A version-3 document is a `.krproj` file whose `version` is 3.** It is an
   active project, not migration input. `version: 1` in `.krproj` stays the
   read-only legacy document; `version: 2` is single-target and requires a
   target extension. A v2 document in `.krproj` and a v3 document in a
   `.kr32proj`/`.kr216proj`/`.kr232proj` are both rejected with
   `UnsupportedVersion` (the message names the required extension), so one
   extension never means two formats.

2. **Shared fields** are `format`, `version`, `name`, `description`,
   `build_root`, `sources`, `external` and `build`: the project name, its
   ordered source list, its build root, and the external-path / external-build
   escape hatches. `sources` is the single ordered list for every target; there
   is no per-target add/exclude list.

3. **`targets` maps each enabled target id to a `TargetProfile`** with exactly
   the fields that can differ between targets: `optimization`, `listings`,
   `selections` (the same group-id -> item-id model as v2), `output`, `entry`,
   `base`, `far_calls`, `include_paths`, `defines` and `custom_objects`. Every
   profile owns its defaults (`-O2`, listings off, no selections, empty
   strings/lists, `far_calls` false), so a profile may be written as `{}` and is
   still valid structurally. The writer always emits every field, so a loaded
   document round-trips byte-for-byte.

4. **A profile is resolved to the existing single-target `Project`** with
   `resolve_target_project(multi, target)`: shared fields are copied, the
   profile's fields applied and `version` set to 2. The builder, validator and
   editor keep consuming `Project`; a v3 document is never written by the v2
   writer and a resolved view is not a document identity (its file is not
   `<name>.<target>proj`). `target_profile_from_project` is the inverse for one
   target, and `multi_target_from_project` promotes a v2 `Project` to a
   one-profile v3 document.

5. **Target ids and catalogs are explicit.** A v3 document needs at least one
   profile; ids must be one of `target_ids()` (the host's runnable targets);
   unknown ids, duplicate spellings of the same id and empty `targets` are
   errors. Catalog validation is per profile through a `TargetCatalogMap`
   (target id -> catalog pointer): a profile whose target has no catalog is
   validated structurally only, exactly as a v2 project loaded without a
   catalog. Catalog diagnostics keep the profile location
   (`targets.<id>.optimization`, `targets.<id>.selections.libraries[1]`, …).
   Defaults are applied per profiled target before validation by the JSON,
   load and save helpers; `validate_multi_target_project` itself applies none,
   matching v2.

6. **Discovery classifies `.krproj` by version.** The loader sniffs the
   document's integer `version`: version 3 is an active project, version 1 (or
   an unreadable/malformed/wrong-version document) stays in the legacy slot so
   the loader can report the precise problem. A root may hold exactly one
   active project: one v2 target-extension file *or* one v3 `.krproj`. Two
   active files, or two legacy files, are `MultipleProjectFiles`; a legacy v1
   `.krproj` sitting beside an active project is left in place and the active
   project wins, the existing v2-over-legacy rule. `DiscoveryResult` gains
   `multi_target`, and `LoadResult` gains `multi_target` plus `multi_project`.

7. **Loading selects a target explicitly.** `load_project(path, catalog, target)`
   returns `multi_target = true`, the whole `multi_project`, and — when a target
   was supplied — the resolved single-target `project` validated against that
   target's catalog. Without a target a v3 load fails safely with
   `InvalidTarget` but still returns `multi_project`, so callers can offer the
   profiled targets. A non-empty target for a v2 document must equal the
   document's target. `load_multi_target_project` loads a v3 document without
   resolving a target and validates every profile whose catalog was supplied.

8. **Saving is separate and protective.** `save_multi_target_project_file`
   accepts only `.krproj`, enforces the one-active-project rule against every
   project file in the folder, refuses to overwrite an existing version-1
   legacy document (`LegacyProjectReadOnly`), applies catalog defaults to the
   profiled targets that have catalogs, validates, and only then writes the
   canonical document. The v2 save path is unchanged; its one-active rule now
   also sees v3 `.krproj` files because `project_files_in` lists project files
   by extension.

9. **Version-1 migration is unchanged and stays single-target.**
   `v1::project_from_json`, `legacy_target_choices`, `convert_legacy_project`
   and `save_converted_legacy_project` keep their v2 targets: a legacy v1 file
   converts one chosen target to a v2 `<name>.<target>.proj` and is renamed to
   `.bak`. A user who wants a multi-target v3 project promotes that converted
   v2 model with `multi_target_from_project` and adds other profiles in the
   editor. Silent v1 -> v3 conversion is deliberately not offered: v1's
   per-target source add/exclude, runtime/library modes and manual objects
   cannot be represented without dropping or reinterpreting data.

This ADR fixes the document format and the core model/API only
(`debugger/include/krdbg/project.h`, `debugger/src/core/project.cpp`). The
builder, host (`project_host`, `apps/demo/main.cpp`), save paths and editor UI
still consume v2 `Project` objects and must be wired to select a profile and
route v3 saves through the new functions; that work is scheduled separately.
[`docs/project-multi-target-v3.md`](../../../docs/project-multi-target-v3.md) is
the schema and integration reference.

## Consequences

- The existing v2 document, reader, writer, validator and target-extension
  rules are untouched; a v2 project still round-trips byte-for-byte and its
  target/extension mismatch diagnostics are unchanged. Adding the
  `multi_target`/`multi_project` fields and the defaulted `target` parameter to
  `load_project` is source-compatible for current callers.
- `.krproj` now carries two document versions. Tools that only know the
  extension must read `version` (the `project_document_version` helper reads
  just the envelope); the legacy picker/test wording that treats every
  `.krproj` as "legacy" is now imprecise but harmless until the UI wiring
  renames or splits that filter.
- A v3 document without a selected target is an error rather than a guess: the
  host, CLI and recents code must choose a target (the locked model for a VM
  executable, an explicit selector for `krdbg_demo`) before it can build or
  edit. `describe_recent_project` / `infer_target_for_project_file` currently
  get no target from a v3 load and must be updated to use
  `target_profile_ids` and a chosen target.
- The v3 validator duplicates no catalog rules: it resolves each profile to a
  `Project` and reuses the v2 catalog validation with a field prefix. The
  structural rules (paths, external coverage, defines, build) are shared with
  v2's helper functions.
- No ABI, compiler, object, image, symbol or KDBG format changes.

## Alternatives considered

- **Extend v2 with an optional `targets` map.** Rejected: version 2 is
  defined as single-target and existing v2 readers reject unknown fields, so an
  old host would report a confusing shape error instead of a version error.
- **Give multi-target projects a new extension** (for example `.krproj3`).
  Rejected: the owner-approved shape uses `.krproj` version 3; the extension is
  already shared with v1 and the version field is unambiguous. The discovery
  rule "one active project per root" is simpler with one candidate extension
  for both active forms.
- **One file per target with a shared manifest.** Rejected: that is the
  superseded folder-as-project model, it needs a second document kind and
  cross-file consistency, and it cannot be opened as a single portable file.
- **Per-target source lists in v3.** Rejected: the owner-approved shared
  `sources` keeps the v2 semantics and avoids reviving v1's add/exclude
  algebra; target-specific sources are separate files/projects, not silent
  per-target divergence.
- **Make a v3 load without a target resolve the only profile.** Rejected: a
  one-profile v3 document is still a multi-target format; implicit selection
  would make the target identity ambiguous in recents and Save As and would let
  an unwired host treat a multi-target document as v2. Failing with
  `InvalidTarget` while returning `multi_project` is explicit and safe.
- **Require every target's catalog to load a v3 document.** Rejected: a
  document stays readable and portable on a host that only has some target
  catalogs installed; a missing catalog degrades to structural validation for
  that profile, exactly as a v2 load without a catalog does.
- **Convert v1 directly to v3.** Rejected for now: v1's per-target source and
  manual runtime/library data has no lossless v3 representation, and the
  migration prompt contract already promises a single-target v2 save with a
  `.bak` of the original. Promoting the converted v2 model to v3 is explicit
  and lossless.
