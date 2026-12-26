# Project workflow implementation document

**Status:** implemented 2026-12-20 at `4041fc4`; first follow-up feedback implemented at `8c0760f`; ASCII-safe UI text at `0648865`; second follow-up (two-page metric wizard and Build-map discoverability) at `27c7ef5`; wizard live redraw and ADD-FILES-only source selection at `8482b05`; Mandelbrot user-mode rewrite and kr232 `user` runtime at `0e50658`; kr232 `UPLOAD` target-relative fix at `3750cb0`. Decisions and mockups are approved. This document remains the implementation contract for the redesign of the krdbg home screen, project editor, target options and Build-card memory map, with the follow-up decisions below superseding the earlier paragraphs where they differ. Verified gate counts and residuals are recorded in [`krc/implementation.md`](../krc/implementation.md). The approved static mockups are in [`docs/mockups/project-workflow/`](mockups/project-workflow/README.md).

The current-state reference is [`debugger/docs/projects.md`](../debugger/docs/projects.md). The earlier plan, [`project-manager-plan.md`](project-manager-plan.md), remains the historical record of the multi-target project manager that this document supersedes for the areas below.

## Follow-up decisions (2026-12-20)

The user reviewed the running debugger and approved these adjustments; they supersede
the corresponding paragraphs below:

- **Home recents:** target-locked VM hosts hide other-model and unresolved entries and
  show only the locked model's recents; `krdbg_demo` keeps all models. `RECENT n` and
  `MISSING n` count visible rows only; stored history is unchanged.
- **Open Project:** a single-select project-file dialog, with the active model's
  `*.krNproj` filter as the default and a separate `Legacy projects (*.krproj)` row;
  it never uses a folder picker.
- **New Project:** opens the wizard card immediately with an empty folder and no
  source scan. Its Project page has FOLDER + CHOOSE FOLDER + NAME and previews
  `<folder>/<name>.<target>.proj`; CHOOSE FOLDER is the only folder picker. The
  PROJECT picker's Open Project/New Project follow the same paths.
- **Top toolbar:** OVER, IN, OUT and BP are removed; the source and disassembly pane
  OVER/IN/OUT controls and F9/F10/F11 shortcuts remain.
- **Registers:** label/value click targets are the exact rendered characters.
  Left-click either for Hex/Unsigned/Signed registers sends the value to memory;
  float/char/bool do not jump. Right-click only a writable register's value characters
  to edit: prefilled current text, caret at end, arrow/Home/End/Backspace/Delete and
  mouse caret placement, Enter or click-away commits, Escape cancels. Read-only
  registers and flags (RegisterDef.writable/FlagDef.writable; KR232 R0/R1 included)
  are dimmed, say read-only in the tooltip, and are never edited or toggled.
- **Memory dump:** all three VMs show 16 bytes per line; keep 16 scrollable rows (256
  bytes) and the current panel height; PageUp/PageDown step one visible page (64
  bytes).
- **Instruction tooltips:** all three VMs get explicit Title Case descriptive names
  and explanations for every emitted mnemonic. A disassembly tooltip has three lines:
  actual instruction text, canonical placeholder signature, and description (for
  example `st [fp-0x1c], r0` / `st <dest>, <src>` / `Store into dest the value from
  src`; `bne <offset>` / `Branch Not Equal to PC + offset`). Tooltips are multi-line,
  auto-sized and wrapped; row symbol comments stay separate.

**Second follow-up (2026-12-20):** the New Project wizard is consolidated into two
pages — PROJECT (folder/name/description/build root plus a compact target selector;
locked hosts show a fixed read-only target, `krdbg_demo` selects among installed
targets) and SOURCES+REVIEW with CREATE. The separate TARGET page is removed. All
wizard geometry uses scaled Canvas text metrics and wraps explanatory text to the
card inner width so 100%/120% font scale and the minimum window neither overlap nor
overflow. After a successful BUILD/BUILD & DEBUG the editor auto-scrolls to the
Memory Map (failed builds stay at the error/log); the editor has a visible scrollbar
and a direct MEMORY MAP anchor, and tall maps cap inline rows with `+N more` while
the full-map modal retains every row.

**Third follow-up (2026-12-20):** wizard input repaints immediately: typing/backspace,
field focus changes and target changes rebuild the cached wizard frame, so NAME,
DESCRIPTION and the target-dependent project-file preview update on the same event.
Choosing the project folder only sets the root/name/preview; it never scans or adds
sources. The Sources page starts empty and ADD FILES (multi-select) is the only way
to add sources during creation, adding exactly the picked files. Outside-root files
are stored as project-relative `../...` paths (or normalized absolute paths on
another drive) and CREATE writes their generated external entries. Changing to a
different folder clears previously added sources; re-picking the same folder keeps
them. CREATE still requires at least one selected source.

**Fourth follow-up (2026-12-21):** kr232 catalog adds the exclusive runtime item
`user` (`crt0_user.s`, `libc_user.c`, `syscall.s`) for programs under the minimal
kernel; `syscall6` remains the selectable six-argument stub package and `display`
remains kernel-only. The Mandelbrot example (both `krc/targets/kr232/examples` and
`vm/kr232/examples`) is now a true user-mode program: it renders into user RAM,
uploads with `gfx_upload`, presents with `gfx_present` (SYSCALL 17), and uses
`cons_puts`/`cons_getc`; it has no aperture/MMIO writes and no `display_*`/`SYS 5`
calls. A project selecting Runtime = user, Boot = minimal and libraries
`cons`/`fb`/`gfx`/`syscall6` builds and runs the kernel/user pair; the kernel,
not the program, installs vector 9 and the vector table.

**Follow-up correction (2026-12-21):** `UPLOAD` destination offsets are relative to
the selected target surface (the device adds the target base). This makes
`gfx_upload(..., 0, ...)` write into the current back surface rather than the
old front surface, so `gfx_upload` followed by `gfx_present` presents the
uploaded image. The kr232 device regression test covers zero-destination upload
to the default BACK, and the kernel call/package frame hashes were re-recorded
because those fixtures now actually show their uploaded pixels.

**Fifth follow-up (2026-12-25):** kr232 Runtime is now an exclusive
`standard`/`full` choice, and **User runtime** is a separate default-on many-of
group (`user_runtime`). It combines with either tier when a boot kernel is
selected: Standard + User keeps `crt0_user.s`/`libc_user.c`/`syscall.s`, while
Full + User uses `crt0_user.s`/`libc_full.c`/`fileio_user.s`/`eh_user.s`/
`syscall.s` for stdio, malloc, files and exceptions over kernel `SYSCALL`
forwarding. The `display` library has matching `user_units` using
`display_call_user.s` (`SYSCALL 5`); the minimal kernel forwards time (3) and
display (5) as well as the existing file/memory/sleep calls. Catalog items gain
optional `user_units` (parsed in base catalogs and overlays). Legacy
`"runtime": "user"` projects migrate in memory to `standard` + User runtime.
Runtime/item descriptions now wrap to as many lines as needed and each library
card row grows with its description, so catalog text is not clipped. Settings
writes treat an existing parent directory as success instead of failing
directory creation. Project-editor goldens were refreshed for the new hint text
and wrapped rows.

## 1. Outcomes

- **Home:** Continue plus the last five unique recents, a single Open File, Open Project, New Project, model-aware Examples and a clear model context.
- **Projects:** one target per project file; extension identifies the target; one active project per folder; legacy `.krproj` files convert without data loss.
- **Targets:** runtimes, alternative library groups, optional libraries, boot assets, optimization choices, listing support and memory regions come from an installed per-target JSON catalog. New VMs add catalog data/assets, not debugger UI branches.
- **Editor:** one scrolling modal with Project, Sources, Runtime & Libraries, Boot and Build cards; multi-select source addition/removal; explicit PROJECT and RETURN TO DEBUGGER navigation.
- **Build:** Build compiles only; Build & Debug loads the new image to main and stays in the editor. A successful build exposes a Build-card memory map with summary, section layout, target regions, live spans once loaded, and a full-map viewer.
- **Boot:** kr232 projects can select the minimal catalog kernel and build/load a kernel+user pair. KR32 OS/BIOS loading is retired by owner decision and has no catalog boot group (G-263(b)); KR216 has no kernel/privilege split and deliberately has no boot group (G-263(c)).
- **No behaviour change** to target code generation, ABI, KDBG, DAP, CLI flags or the release layout beyond the documented project/catalog/debugger changes.

## 2. Approved decisions

| Area | Decision |
|---|---|
| Project files | `.kr32proj`, `.kr216proj`, `.kr232proj`; canonical `<name>.<target>.proj`; one active project per folder; document `target` must match the extension. |
| Target options | Toolchain-owned JSON catalog at `share/krc/targets/<id>/catalog.json`; optional user/project overlay documents layered over it (project > user > toolchain; ADR 0087; [`debugger/docs/target-catalog-overlays.md`](../debugger/docs/target-catalog-overlays.md)); projects store IDs only. |
| Recents | At most five, most recent first; identity is canonical **path + target**; kind is recorded for display. |
| Recents scope | Show all models with target badges. In a model-specific executable, incompatible rows are disabled; Continue selects the newest compatible entry. `krdbg_demo` has a target selector and can open all models. |
| Continue | Explicit action, plus a one-shot automatic Continue on the first interactive Home tick at startup when `ui.auto_continue` is on (default) and a newest compatible recent exists; never for headless, DAP or direct CLI loads, never retried after failure, and never again after returning to Home. |
| Recent updates | Opening or editing a project records it; successful source/image loads record; Build & Debug records; no headless/DAP/golden/test writes. |
| Continue action | Build & debug for sources/projects; load for images; missing newest entry offers Locate/Remove instead of silently choosing another. |
| PROJECT toolbar | Always immediately after BUILD, including source-only/image-only sessions. Open project → editor; no open project → project picker (Open Project / New Project), then editor. |
| Editor return | Pinned top-right; `RETURN TO DEBUGGER` when a program is loaded, `BACK TO HOME` otherwise; closes editor without rebuilding/reloading or altering program/breakpoints/panels. Dirty-close guard applies. |
| Build actions | **Build** compiles only and leaves the current program unchanged. **Build & Debug** builds, loads to main (respecting the stop-at-main setting), and stays in the editor with the success/log and `RETURN TO DEBUGGER`. |
| Legacy `.krproj` | Open read-only, prompt for one target, Save As the new single-target file, rename the old file to `<old-name>.bak` in place (principle: `project.krproj` → `project.krproj.bak`), so one active project remains. Never silently overwrite. |
| New Project | Folder → name → target → multi-select sources → CREATE; then open the editor with the Build card visible. |
| Changing target | Target is not editable in place. Save As offers a target selector and writes the matching extension after revalidation; New Project is the other path. |
| Editor layout | One scrolling editor with cards: Project, Sources, Runtime & Libraries, Boot, Build. Footer: SAVE, SAVE AS…, CANCEL; top-right return. |
| Sources | Multi-select Add Files, Add Folder, remove selected/multiple, reorder; missing files flagged. Files are referenced, never deleted or copied. |
| Libraries | Runtime one-of; exclusive choice groups; optional libraries multi-select; custom `.o`/`.kro` list with order; paths outside root require `external`. |
| Built-in printf variant | KR216's required one-of `printf` catalog group provides `printf-standard` (default; the full formatter) and `printf-minimal` (`%d %i %u %x %X %s %c %%` only; flags, width, precision, length modifiers and other forms are literal and consume no argument). The formatter lives in `runtime/printf_standard.c` / `runtime/printf_minimal.c`; the builder selects the catalog unit. |
| Boot scope | Catalog/editor + kr232 minimal kernel pair. KR32 OS/BIOS loading stays retired (G-263(b): no loader, no catalog boot group; `vm/kr32/kr32os/` remains unbuilt source); KR216 has no kernel/privilege split and deliberately no boot group (G-263(c)). Boot choices are named catalog assets. |
| Listings | Off by default for new projects; toggle on the Build card; converted v1 projects set `listings: true`. |
| Optimization | Catalog exposes `-O0`, `-O1`, `-O2`, `-Os`; default `-O2`. |
| Memory map | Build card after success: summary + section layout + address-range view; binary sections/load extent, target regions from catalog, live stack/heap/etc. spans once loaded; full linker map one click away. Kernel pair: Program and Kernel tabs. |
| Mockups | The seven approved PNGs are copied to `docs/mockups/project-workflow/`; implementation matches their layout intent, with pixel metrics reconciled to the real canvas/theme. |

## 3. User experience

### 3.1 Home

The shared surface (used by `kr32 dbg`, `kr216 dbg`, `kr232 dbg` and `krdbg_demo`) shows:

- Brand/header with the model context. A VM executable is **target-locked** and shows its fixed model badge (e.g. `KR232 debugger`); `krdbg_demo` shows a KR32/KR216/KR232 selector used for source builds and new projects, and follows a loaded image/project's target.
- **Continue** is the newest of up to five recent rows. A row carries kind badge (PROJECT/SOURCE/IMAGE), name, path, target badge and relative time. Project rows expose **Build & debug** as the primary action and **Edit project…** separately. Other rows open on Enter/click; project Build & Debug starts the target's project build. Images load directly; sources build for their recorded target.
- **Automatic Continue** runs that same Continue action once on the first interactive Home tick of a startup when `ui.auto_continue` (default on) is true and a newest compatible recent exists. A missing newest still opens LOCATE (no older fallback), failure is not retried, headless/DAP/direct-load sessions do not call the interactive Home tick, and returning to Home after a load never retriggers it. The setting is shared and read at startup.
- Missing rows stay visible in a compact Missing group with `Locate…` and `Remove`. The newest `Continue` never silently falls back when missing.
- **Open File…** is one picker accepting source files, target images and `.kr<target>proj` project files, classified by path; **Open Project…** chooses an existing project and opens the editor; **New Project…** starts the wizard; **Examples** is a model-aware list from catalog `examples`; **Quit**.
- Keyboard: Up/Down/Enter across recents, Delete removes, O opens file, P opens project, N new, Q quits, Escape leaves/quit as today. Mouse hover/selection mirrors the list.
- No automatic load on launch. Direct CLI image/`--load`/`--project` paths, DAP and headless rendering do not show Home and do not modify recents.

Cross-model rules:

- `<vm> dbg` is fixed to its model. Recents for another target still appear (with their badge) but are disabled for Open/Continue; New Project/Open File/Open Project refuse another model with a clear inline message. The newest compatible recent is what `Continue` uses; if none exists, Continue is unavailable.
- `krdbg_demo` can open all targets; its selector defaults to the last-used target and updates when a program/project loads.
- A project's target is authoritative; loading a project for another target in a VM executable is refused, never built for a fallback target.

### 3.2 PROJECT, project picker and return

- `PROJECT` is permanently drawn in the debugger toolbar immediately after `BUILD` (before `ERROR`/`KERNEL`). The old `project_editor_available()` gate is removed.
- If a project is open, `PROJECT` opens the editor directly.
- If no project is open (source-only or image-only session), `PROJECT` opens a small picker over the debugger: **Open Project…** or **New Project…**, plus `CANCEL`. Pickers use the host's folder/file dialogs; cancel/failure leaves the debugger unchanged. No implicit draft is seeded from the current source.
- The editor's **return control is pinned top-right**, above the scrolling cards. Label is `RETURN TO DEBUGGER` when a program is loaded and `BACK TO HOME` otherwise. The label updates when a build loads a program.
- Returning closes the editor without rebuilding, reloading, changing the current program, breakpoints or panel state. Dirty drafts use the existing SAVE / DISCARD / CANCEL confirmation. `CANCEL` and window close use the same guard.
- `RETURN TO DEBUGGER` after Build & Debug shows the loaded program paused at main (or the normal initial stop state).
- `Open Project…` from Home opens the editor directly. Project recents/Continue use Build & Debug as their primary action; `Edit project…` enters the editor without building.

### 3.3 Build semantics

- **Build** compiles/links the selected target and writes artifacts (including the map); it must not load, reset or replace the current debugger program. The new map panel can show the static map of this build. Live memory spans are shown only when the loaded program is this build's image; otherwise the map says it is not loaded.
- **Build & Debug** builds, loads the new image (or kernel+user pair) to main, and **stays in the editor**. On success it shows the status/log, updates the map and live spans, and switches the return label to RETURN TO DEBUGGER. On failure the previous program remains; the editor and its log stay open with the error.
- `Clean` removes the target/config build directory only (existing safety rules); it never loads or deletes sources/project files.
- External build commands keep the existing trust confirmation; nothing executes before TRUST & RUN/window confirmation.
- Save is explicit; Build actions operate on the saved/validated draft with existing dirty/validation behavior.

### 3.4 Memory map placement

The `MEMORY MAP` section appears on the Build card after a successful build, at the bottom of the Build card. The full-map modal is one level deep and reuses the existing log-viewer pattern (`OPEN FULL MAP` / `COPY MAP` / `CLOSE`).

## 4. Target catalog

### 4.1 Location and ownership

- Source: `krc/targets/<id>/catalog.json` with target assets referenced by catalog-relative paths.
- Installed: `share/krc/targets/<id>/catalog.json` and referenced assets under the same installed directory (`runtime/`, `kernel/`, etc.). Release staging installs them with the sysroot/toolchain prefix.
- The installed toolchain catalog is the base layer. Optional overlay documents layer over it: user `<user config dir>/targets/<id>/overlay.json` and project `<project root>/.krdbg/targets/<id>/overlay.json`, applied toolchain < user < project. An overlay is a separate `krdbg-target-catalog-overlay` v1 document that adds groups/items/regions/examples or patches existing entries by id; it cannot remove base entries or change toolchain identity fields. Each layer's assets stay inside that layer's allowed root (the toolchain catalog directory, the user overlay directory, or the project root), and the merged catalog is revalidated strictly after all layers are applied. A project still stores IDs only and remains portable across machines with the same toolchain target and overlays. See [`debugger/docs/target-catalog-overlays.md`](../debugger/docs/target-catalog-overlays.md) and ADR 0087.
- Target catalog loading is shared by the debugger/build engine; the compiler target profile (code generation/ABI) remains the compiler's authority. Catalogs describe selectable project options and memory regions, not new ISA rules.

### 4.2 Schema (version 1)

```json
{
  "format": "krdbg-target-catalog", "version": 1,
  "target": "kr232", "display_name": "KR232",
  "project_extension": ".kr232proj",
  "optimization_levels": ["-O0", "-O1", "-O2", "-Os"],
  "default_optimization": "-O2",
  "supports_listings": true,
  "source_extensions": [".c", ".cc", ".cpp", ".cxx", ".s"],
  "memory": { "regions": [
    { "id": "kernel", "label": "Kernel RAM", "start": "0x00000000", "size": "0x08000000", "kind": "kernel" },
    { "id": "user", "label": "User RAM", "start": "0x08000000", "size": "0x08000000", "kind": "user" }
  ] },
  "groups": [
    { "id": "runtime", "label": "Runtime", "section": "libraries",
      "selection": "one", "required": true, "items": [
        { "id": "standard", "label": "Standard runtime", "description": "...",
          "default": true, "fallback": "full",
          "units": [ { "path": "runtime/...", "kind": "source" } ] },
        { "id": "full", "label": "Full runtime", "description": "...", "units": [ ... ] }
      ] },
    { "id": "libraries", "label": "Optional libraries", "section": "libraries",
      "selection": "many", "items": [ { "id": "display", "label": "display", "description": "...", "units": [ ... ] } ] },
    { "id": "kernel", "label": "Kernel", "section": "boot",
      "selection": "one", "required": false, "allow_none": true, "items": [
        { "id": "minimal", "label": "Minimal test kernel", "description": "...",
          "entry": "_start", "units": [ { "path": "kernel/kernel.s", "kind": "source" } ] }
      ] }
  ],
  "examples": [ { "label": "Mandelbrot", "path": "examples/kr232/mandelbrot.cpp", "description": "..." } ]
}
```

Rules:

- `groups` is the generic option model; the editor places `section: "libraries"` groups in Runtime & Libraries and `section: "boot"` groups in Boot. `selection` is `"one"` or `"many"`; `required` applies to one-of groups; `allow_none` permits no selection. Items in an exclusive one-of group are mutually exclusive by construction; `requires`/`conflicts` may add cross-group constraints.
- Only kr232 declares a `section: "boot"` group. KR32 has no boot group because its OS/BIOS loader is retired, and KR216 deliberately has none because the machine has no kernel/privilege split. A target with no boot group has no Boot card; this is a documented limitation, not missing catalog data.
- Item fields: `id`, `label`, `description`, optional `default` (the default within its group), optional `fallback` (another item ID used only for the existing kr232 full-runtime retry), ordered `units`, optional `far_calls`, `entry`, `base`, `requires`, `conflicts`.
- Unit fields: `path` (catalog-relative source or object), `kind` (`"source"` or `"object"`), optional `far_calls`/`entry`/`base`/compile flags. Source units compile with the project's optimization and listings setting; object units link as-is. A catalog item owns its startup/units when the runtime needs one.
- `memory.regions` entries use hex strings (`start`, `size`) within the target address width; non-overlap is enforced for regions that share a kind/address space; `kind` is one of `kernel`, `user`, `ram`, `device`, `framebuffer`, `reserved`, `unmapped`.
- `examples` paths resolve against the installed prefix (or the target catalog directory where documented); entries whose file is absent are omitted with a diagnostic in debug builds, never shown as clickable.
- Unknown fields and malformed values are errors naming the catalog path/field. Unknown target IDs, duplicate item/group IDs, invalid references, cycles/conflicts, missing asset files and invalid hex ranges are errors. A missing catalog makes new v2 projects for that target unavailable with a clear message; old v1 loading still works where supported.
- No arbitrary shell commands in catalogs. The only command path remains `project.build` (external build) with existing trust confirmation.
- Initial catalogs reproduce the current per-target startup/runtime/package selections (`kr32`, `kr216`, `kr232`). kr232 exposes `standard` (with existing full-runtime fallback) and `full`, the `minimal` kernel and its kernel/user/device memory regions. kr216 adds the required one-of `printf` group: `printf-standard` is the default item and `printf-minimal` the compact subset. kr32/kr216 carry their existing memory regions and deliberately have no boot groups: KR32 OS/BIOS loading is retired, and KR216 has no kernel/privilege split.

## 5. Project document v2

### 5.1 Schema

```json
{
  "format": "krproj", "version": 2, "target": "kr232",
  "name": "formtest", "description": "", "build_root": ".krdbg/build",
  "sources": ["sources/main.cpp", "sources/formtest.cpp"],
  "optimization": "-O2", "listings": false,
  "selections": {
    "runtime": "standard",
    "libraries": ["display", "input"],
    "kernel": "minimal"
  },
  "output": "", "entry": "", "base": "", "far_calls": true,
  "include_paths": [], "defines": [], "custom_objects": [],
  "external": [], "build": null
}
```

- `target` is required and must match the filename extension. `optimization` must be offered by the target catalog; `listings` is a project-level boolean. There is no `targets` map and no per-target source add/exclude list; all sources are the project's ordered list.
- `selections` is validated against the catalog: required groups present, single values for one-of, arrays for many, defaults applied when omitted, unknown IDs/conflicts/`none`-not-allowed rejected. `kernel`/`bios` keys are used only when the catalog declares those groups. `custom_objects` are ordered object paths.
- `external` and `build` keep their current path/trust semantics; paths outside the root still require explicit external entries and reasons.
- Canonical file naming: `<name>.<target>.proj` (e.g. `formtest.kr232proj`); `project.<target>.proj` is accepted for discovery. Extension from catalog (`project_extension`). A target/extension mismatch is diagnosed before any build/edit.
- Discovery: one active project per folder; new target-extension file first, legacy `.krproj` for migration only, multiple active project files is an error. `kProjectFormatVersion = 2`; v1 parser remains read-only.
- Artifact layout remains `<build_root>/<target>/<config>/` so existing build/cache/map paths stay predictable. Project object-cache keys include the target/catalog item identities where relevant.

### 5.2 Legacy conversion

- Opening a v1 `.krproj` in the editor opens a migration prompt: choose one target (preselected if only one exists). Shared sources plus the chosen target's additions minus exclusions become `sources`. The selected target profile's optimization, output, entry, base, far-calls, includes and defines map to project fields. Automatic runtime/libraries map to the target catalog's defaults; manual runtime/library object lists are preserved as `custom_objects` with a warning. `listings` is set to `true` to preserve old behavior. Other targets are dropped with a warning summary.
- Save As writes `<name>.<target>.proj`, refusing an existing project file. On success, the old file is renamed to its `.bak` sibling (`project.krproj.bak` or `<name>.krproj.bak`) so exactly one active project remains; the original content is preserved. If the save or rename fails, the legacy file and recents remain unchanged. No automatic conversion without the prompt.
- A converted project's recents entry moves to the new path. v1 files are never overwritten or saved as v1; `krdbg_demo --project` accepts v2 and can import v1 only through the same conversion path.

## 6. Recents and Continue

### 6.1 Storage

User settings document (non-schema top-level data, parallel to the existing `recent_projects`):

```json
"recent_entries": [
  { "path": "C:/work/formtest.kr232proj", "kind": "project", "target": "kr232" },
  { "path": "C:/work/formtest.cpp", "kind": "source", "target": "kr232" }
]
```

- Most recent first; at most five; identity is canonical path + target; re-opening moves the entry to the front. `kind` is `project`, `source` or `image`.
- `recent_projects` remains a derived legacy array (project roots only) for older documents; when `recent_entries` is absent on load, convert it (project kind; target inferred from the document when available, otherwise unresolved until conversion). Write `recent_entries` as the source of truth and keep `recent_projects` derived for older readers.
- Only the interactive window records entries. Headless, `--dap`, golden/test runs, and a failed load/build do not modify recents. Opening or editing a project records it (project kind); Build & Debug records/re-promotes it; successful source/image loads record it.
- Missing entries stay with kind/target metadata; `Locate…` picks a replacement path (project/file) and validates target extension; `Remove` deletes the entry. Missing newest entry: Continue shows Locate/Remove, not a silent fallback.
- Target-scoped behavior as in §3.1: show all; incompatible rows disabled in a model-specific executable; Continue uses newest compatible; `krdbg_demo` selector follows loaded target.

### 6.2 Host/surface API

Replace the session-only recent-file vector and recent-project-only display with recent-entry operations on `IHostServices`:

- `recent_entries()` → ordered `RecentEntry` list (normalized, at most five).
- `record_recent(kind, path, target)` → add/promote, persist; error reported non-fatally when the settings file cannot be written.
- `forget_recent(key)` / `relocate_recent(key, new_path)` → update/persist.
- `load_recent(entry)` → apply target and source root, rebuild source/project or load image, honor trust confirmation; surface handles the result like other loads.
- `recent_project_roots()` may remain as a compatibility shim over project entries during the transition; no second recent-file list is kept in the surface.
- The library/application must use isolated settings for tests/goldens/headless/DAP; a regression test must assert that a headless run leaves a pre-existing recents file byte-identical.

## 7. Editor, wizard and platform seams

- **Cards:** Project, Sources, Runtime & Libraries, Boot, Build. Remove `targets` map and per-target checkbox UI; the target is a badge on Project. Editor is one scrolling modal; section chips are in-page jump anchors, not mode tabs.
- **Sources:** `+ ADD FILES…` uses a new multi-select platform picker; ADD FOLDER, REMOVE SELECTED, MOVE UP/DOWN; rows carry handle/checkbox (bulk selection), name, relative path, status (missing). Missing files stay listed and block/flag build with the existing diagnostics; removing a row never deletes the file. Multiple selected rows can be removed at once. ADD FILES/ADD FOLDER accept out-of-root files directly (no reason prompt): each is stored as a project-relative `../...` source with an auto-created `{path, reason}` `external` entry (`Selected from outside the project folder`), or a normalized absolute path + absolute entry when on another Windows drive. Exact-file entries are created per selected file; an existing covering entry is reused and duplicates are skipped. Typed INCLUDES paths and ADD OBJECT files outside the root use the same automatic entry. An **External Sources** block appears once entries exist to view, edit path/reason, and remove entries; document validation remains unchanged (a removed entry leaves its outside path uncovered and blocks SAVE). Auto-creation happens only through these UI actions; hand-edited uncovered paths stay validation errors. The New Project wizard accepts outside sources too and writes their external entries on CREATE. Project editor/wizard file and folder pickers start in the project folder. **Build/debug path mapping:** the builder passes project-relative outside inputs to `krc` from the project-root working directory (and preserves absolute cross-drive inputs with `--record-absolute-paths`), so KDBG records the portable `../...` spelling or absolute path; both resolve from the project root for building and source display.
- **Runtime & Libraries:** render groups from catalog in order: one-of groups as radio rows, many groups as checkboxes; runtime group first; exclusive groups marked as alternatives; custom objects list with add/remove/reorder. No catalog entry means no group UI.
- **Boot:** boot-section groups with None where allowed; labels/descriptions from catalog; kr232 shows the minimal kernel; absent groups are not drawn.
- **Build:** optimization select from catalog (default), listings switch (new default off; converted v1 on), far-calls/output/entry/base and include/define advanced fields only where applicable, build status/log, `Build & Debug`, `Build`, `Clean`, `Save`, memory map. Footer `SAVE`, `SAVE AS…`, `CANCEL`; top-right return.
- **New Project wizard:** folder → name → target (catalog) → multi-select sources; after create open editor with Build card visible. No target checkboxes; external-build-only projects remain via existing external command editing, not the simple wizard.
- **Platform picker:** add `platform::open_files_dialog(start_dir, target, paths, error)` with Win32 `IFileOpenDialog` `FOS_ALLOWMULTISELECT`, SDL2 zenity/kdialog multi-argument selection, and null/test fakes. `FakeHost` records multi-select calls. The picker filters target source extensions from the catalog; project/image filters remain available for the appropriate Open surfaces.
- **Save/Save As:** Save writes the current target/extension; Save As offers a target selector, validates the draft against the new target catalog and writes the new extension (same name or chosen name). Changing target removes/revalidates selections that do not exist in the new catalog; it never silently drops them without a diagnostic. Target/extension mismatches are refused.
- **External trust:** existing TRUST & RUN card and session trust set remain for project `build` commands and LOAD of external projects; no new execution path.

## 8. Build engine and kr232 kernel pair

- `ProjectBuilder` resolves catalog groups/items instead of target `if` branches for runtime/startup/packages. Plan resolves: selected runtime item(s) (startup included in the item where applicable), user sources in order, selected library items in selection order, then custom objects. Compile units honor project optimization/listings/defines/includes; object units link directly; item `far_calls`/entry/base are honored. Preserve kr232 `standard` full-runtime retry through `fallback` metadata and preserve object-cache keys/determinism.
- `ProjectBuildOptions.listings` comes from the project (default false for v2; true after v1 conversion); `map` remains always true for project builds. `optimization` comes from the project, validated by the catalog. Per-target `gc_sections`, far-call and cache behavior remain as today unless represented by catalog item flags.
- **Kernel pair (kr232):** a selected boot `kernel` item builds its units in the same target/config build directory under `kernel/`, with the item's entry/base/far-call settings and the project optimization. The user program builds as today. `ProjectBuildPlan`/`ProjectBuildResult` gain kernel/kernel-map paths and artifacts; the host loads the pair through `kr232adapter::load_kernel(kernel, program)`, records both images for RESET, and uses the program's debug payload. `krdbg_demo` and `kr232 dbg` project paths both use it. Direct harness-only `--kr232-kernel`/`--kr232-program` flags remain valid. By owner decision, KR32 BIOS/kernel groups and its loader stay retired (no boot group; `vm/kr32/kr32os/` remains unbuilt source), and KR216 deliberately has no boot group because it has no kernel/privilege split.
- **Kernel-pair user base:** when a boot kernel item is selected and `project.base` is empty, the builder defaults the **user** image link base to the catalog's `user` memory-region start (kr232: `0x08000000`); the kernel base stays the kernel item/base or linker default 0. An explicit `project.base` wins and the loader rejects an incompatible base. Normal non-kernel builds keep the linker default when `base` is empty.
- **Build vs Build & Debug:** `Build` runs the plan only; it does not call the load callback and leaves the current session untouched. `Build & Debug` runs the plan then loads (pair-aware) through the normal load path, respecting stop-at-main, and leaves the editor open. Both are available for native and trusted external builds. Failures leave the previous program, editor, log and recents unchanged; no partial load.
- `Clean` remains target/config directory removal only, using the same catalog-resolved target.

## 9. Memory map model and UI

### 9.1 Image map parser

Add `krdbg::ImageMap` (`debugger/include/krdbg/image_map.h`, `src/core/image_map.cpp`) reading the existing deterministic map text from `toolchain::map_text`:

```text
base=0x200 entry=0x200
section address size
...
symbol value size binding
...
```

- Parse base/entry, ordered sections (name, address, size), symbols (name, value, size, global/local). Preserve order; do not resolve or rewrite addresses. Reject malformed/truncated maps with a diagnostic; keep the raw map available for the full viewer.
- Derived data: `load_end` = highest `address + size` among loaded sections; `loaded_bytes` = sum of loaded section sizes; `debug_only_bytes` = sum of non-loaded sections (`.debug_info`, `.kdbg`, etc.). Debug/non-allocated sections have address 0 and are marked debug-only; define classification by section name and zero-address/alloc semantics in one helper, tested. `ImageMap` is a pure data model with no UI dependency.
- Parse once per build result and cache by image/map path + file identity; do not parse on each frame. Missing map after a successful build is a map-panel diagnostic (the builder already treats a missing expected map as a build error).

### 9.2 Build-card panel

- Shown under the Build log on successful builds; the panel is based on the **last successful build**, labelled as such if a later build failed; absent when there has never been a successful build. `BUILD` (compile only) still produces the static map.
- Header/tabs: `MEMORY MAP`, image label, **PROGRAM** and, when a kernel item was selected, **KERNEL** tabs (Program default). Each tab has its own map summary/sections; single-image builds have no tab strip.
- Summary: target, image name/path, base, entry, load span, allocated bytes, debug-only bytes, map path.
- **Address regions** from catalog `memory.regions`: name, start, size, with the image span and live spans marked/listed. Make them readable for large address spaces: region list/strip with start/end/size and a proportional fill where meaningful; do not draw a misleading full-4GiB scale bar. A target without `memory.regions` falls back to the binary-only map (no hardcoded VM layouts).
- **Image detail:** scaled bar for loaded sections from base to `load_end`, with segment labels (`.text`, `.rodata`, `.data`, `.bss`, etc.), plus legend that debug-only sections are not loaded.
- **Sections table:** name, start, end, size, loaded/debug-only; debug sections excluded from load extent; scroll or group `.text.*` when long; totals shown.
- **Live spans:** read `debug_session.memory_usage()` spans (stack, heap, framebuffer, mmio, etc.; names/roles as the adapters already report) and show them over/alongside regions when the image of the current tab is the loaded program. `Build & Debug` loads the image, so spans are live while still in the editor; `Build` only compiles, so a newly built image not loaded shows “not loaded — use Build & Debug for live stack/heap” and no stale spans from a different image. Kernel tab uses the pair session's spans/labels as available.
- **Full map:** `OPEN FULL MAP` opens a read-only scrollable modal showing the raw map text (all sections and symbols) with `COPY MAP` and `CLOSE`; `COPY MAP` copies raw text to clipboard; map path displayed/copyable.
- State: map follows the new build; a failed/clean build after a success does not relabel the old map as current; returning to the debugger and reopening PROJECT preserves the panel when the build/session is unchanged. No map panel on Home.

## 10. Interfaces and files (expected)

| Area | Files / types |
|---|---|
| Target catalog | new `debugger/include/krdbg/target_catalog.h`, `debugger/src/core/target_catalog.cpp`; catalogs at `krc/targets/<id>/catalog.json`; install/stage in `krc/CMakeLists.txt` and `scripts/release-trial/stage.ps1` as needed. Types: `TargetCatalog`, `TargetCatalogGroup`, `TargetCatalogItem`, `TargetCatalogUnit`, `TargetMemoryRegion`. |
| Project model | `debugger/include/krdbg/project.h`, `debugger/src/core/project.cpp`: v2 `Project`, `selections`, target extension helpers, v1 reader/converter; `kProjectFormatVersion = 2`. |
| Recents/settings | `debugger/src/core/project_host.{h,cpp}`, `settings_json.{h,cpp}`, `settings_host` migration; new `RecentEntry`/`RecentEntryKind` (likely `debugger/include/krdbg/recent.h` or alongside project host), `recent_entries` settings field, legacy `recent_projects` shim. |
| Surface | `debugger/include/krdbg/surface.h`, `debugger/src/ui/surface.cpp`: home, project picker, editor cards/scroll/return, toolbar PROJECT, build/map panel, source multi-select rows, boot/library controls, Recents actions. |
| Host / build | `debugger/apps/demo/main.cpp`, `debugger/src/host/project_builder.{h,cpp}`, `build_chain.*`, `project_host.*`: catalog resolution, Build vs Build & Debug, recent recording, kernel pair, map paths. |
| Map | new `debugger/include/krdbg/image_map.h`, `debugger/src/core/image_map.cpp`; map modal reuses the log overlay pattern. |
| Platform | `debugger/include/krdbg/window.h`, `src/platform/{win32,sdl2,null}/window.cpp`: multi-select file dialog; fakes in `debugger/tests/test_scene.h`. |
| Docs | this document, `docs/mockups/project-workflow/`, `docs/README.md`; later update `debugger/docs/projects.md`, `settings.md`, `KRDbgUserGuide.md`, `debugging-kr32/216/232.md`, target catalog README, `implementation.md`/`gaps.md` as the code lands. |

## 11. Tests and verification

Unit tests (add alongside existing project/host/surface suites; no test should mutate real user settings):

- Catalog: parse/round-trip; strict unknown fields; duplicate/unknown group/item IDs; required/one-of/many/allow-none/defaults; requires/conflicts; missing assets; memory-region validity and overlap; examples; fallback metadata.
- Catalog overlays: layered merge/override ordering and precedence project > user > toolchain; strict merged revalidation; per-layer asset roots and path escapes; missing/invalid overlays; host catalog cache signature/generation and surface cache invalidation; ProjectBuilder/BuildChain plans selecting overlay units from the correct roots.
- Project v2: round-trip field order; target/extension mismatch; selections validation against catalogs; custom objects; external rules; v1 read/conversion (target choice, source flattening, manual object preservation, listing true, backup `.bak`, collision/failure leaves legacy and recents intact).
- Recents: five-entry bound, path+target dedupe, reorder, kind/target inference; legacy `recent_projects` migration; missing/Locate/Remove; no headless/DAP writes; cross-model compatibility/Continue; persistence and write-failure behavior.
- Builder: catalog-resolved argv/order for each target; runtime fallback; exclusive choices; custom objects; listings off/on; `-O0/-O1/-O2/-Os`; Build does not load vs Build & Debug loads; kernel pair plan/build artifacts; clean; cache determinism.
- Map: parser base/entry/sections/symbols; debug-only classification; load extent/bytes; malformed/truncated map; Program/Kernel selection; target-region mapping; live spans only for the loaded image.
- Surface/goldens: Home (Continue, five recents, cross-model disabled rows, missing actions, unified Open, target selector/lock, examples); PROJECT always after BUILD in source-only and project sessions; picker cancel/failure; return pinned top-right with dynamic label; return preserves state; dirty guard; Build stays in editor, Build & Debug loads/stays and flips label; source multi-select add/remove/reorder; library groups/Boot; wizard; Save As target switch; map panel and full-map modal; keyboard/scroll. Refresh Windows and Linux goldens and add focused CTest rows where the surface changes.
- Platform: Win32/SDL2/null multi-select pickers through the existing injectable seam; existing single-select callers unchanged.
- Automation isolation: headless/DAP/golden runs do not modify a supplied settings file.

Verification gates:

- Windows Debug: full CTest suite at a clean tip, plus `krdbg_unit` and new rows.
- Linux x64: `linux-gcc-debug` full suite; release build-only if build-engine changes remain. No target codegen/ISA change, so no ARM64 gate is required for closure; record it separately if run.
- Refresh committed goldens that genuinely change for the new UI; do not normalize unrelated drift. Update row counts, implementation log and docs in the same change.
- Clean-build/warnings policy as in `AGENTS.local.md`; `--far-calls`/catalog build tests remain deterministic.

## 12. Implementation sequence

1. **Core model:** target catalog loader + install/staging; project v2 + v1 conversion; recent-entry storage/migration; catalog-driven build plan; image-map parser. Unit tests and existing project/builder tests updated. No UI switch yet.
2. **Editor and toolbar:** multi-select platform picker; card editor; runtime/library/boot controls; Save As target; PROJECT button/picker; pinned return; Build vs Build & Debug; Build-card map and full-map modal. Refresh surface tests/goldens.
3. **Home:** recents/Continue, missing actions, examples, target badges/lock, unified Open; recents recording and cross-model rules; remove session-only list. Refresh home goldens.
4. **Kernel pair and finish:** kr232 kernel catalog item, build/load/RESET path, remaining tests, docs, implementation/gaps, row counts, final Windows/Linux gates. If kr232 kernel integration exposes a design gap, stop and report before expanding scope.

The mockup gate (Stage 0) is complete and approved; mockups are under `docs/mockups/project-workflow/` (copied from the approved `build/ui-mockups/` set).

## 13. Risks and mitigations

- **Project-model churn** breaks many existing project/editor tests and fixtures. Mitigation: read-only v1 support and migration first; add v2 unit tests before switching UI; keep builder plan tests target-agnostic and run full project suites.
- **Catalog-driven runtime refactor** can regress existing runtime/package selection and `--far-calls`/retry paths. Mitigation: initial catalogs mirror current behavior; preserve object-cache keys; targeted kr32/kr216/kr232 rows and byte/determinism checks; release build-only if build engine changes.
- **Large surface/golden churn** (home/editor/return/map). Mitigation: implement cards one at a time with focused interaction tests; refresh goldens per approved mockups; keep existing debugger behavior tests green.
- **Recents pollution / privacy:** only the interactive window writes recents; settings failures are non-fatal; no headless/DAP/golden writes; test with isolated settings.
- **Target mismatch/locked host:** explicit refusal, disabled incompatible rows, no fallback build; test `<vm> dbg` vs `krdbg_demo`.
- **Map parser coupling:** parser is read-only over the existing map format; keep raw map viewer; malformed map never fails the build; test debug-only classification.
- **Bloat / scope:** KR32 OS/BIOS loading and catalogs' boot groups stay out of scope as documented owner limitations (no kr32 loader/boot group; no kr216 boot group because there is no kernel/privilege split); user/project catalog overlays are implemented (ADR 0087), and multi-target projects are implemented by version-3 `.krproj` documents with a shared top level and a per-target `targets` profile map, wired through the host, builder and editor (G-263(e), ADR 0086, [`project-multi-target-v3.md`](project-multi-target-v3.md)); the real KR216 printf group is implemented.

## 14. Definition of done

- Home, PROJECT/return, editor cards, Save As target selection, legacy conversion, recents/Continue, catalog-driven options, kr232 kernel pair and Build-card memory map all behave as specified and match the approved mockups' layout intent.
- Existing in-scope tests and new tests pass; Windows Debug and Linux x64 gates recorded; goldens/counts/docs/implementation updated; no unrelated tracked drift.
- No new external runtime dependency; no secrets; catalog/recents compatibility and failure paths covered; deferred items remain explicitly recorded.
