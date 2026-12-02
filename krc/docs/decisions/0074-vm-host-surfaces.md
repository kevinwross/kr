# ADR 0074 — Host surfaces for the VM family: displays, krdbg hosting, CLI

Status: accepted (2026-11-30)

## Context

Three host-facing problems were investigated and put to the owner:

1. **Display ownership.** The display device belongs to each VM, not to krdbg:
   kr32 and kr232 own framebuffer/terminal devices, kr216 owns a text display, and
   kr16 owns only a byte console. `krc::display` (ADR 0063) carries the device
   semantics and the XRGB8888 `Surface`, but no window, font or presenter.
   Consequently kr232 and kr216 can only be seen through krdbg; kr32 has its own
   SDL2 front end; kr16 has a debugger UI and no guest display at all.
2. **krdbg hosting.** krdbg links each VM core in-process behind an adapter; the
   debugger hosts the VM, there is no debug protocol, and the documented design
   direction is the reverse ("the same surface can be hosted by KR32, KR16,
   KR216, KR232"). No install/export package, reusable application layer or
   live-machine wrap exists yet.
3. **Command-line surface.** The four VM executables use 49 spellings for about
   26 concepts, four launch grammars, three different `--input` meanings, two
   budget units and four budget-exhausted exit codes; help and docs have drifted.
4. **KR16 display.** KR16 has no display device, a 64 KiB address space and a
   16-bit profile.

## Decision

1. **One shared presenter.** A presenter package is added under KRCompiler
   (`krc::display` layer or a sibling package) with a null backend always, a
   Win32 backend, and SDL2 optional; it renders `TextDisplay` cells and
   `krc::display::Surface` frames and owns a neutral event loop. kr232 consumes
   it first, then kr216; kr32 migrates when convenient; krdbg becomes a consumer
   rather than the only renderer. Each VM keeps ownership of its device model and
   its MMIO/hypercall contract.
2. **krdbg is embedded, not spawned.** The approved direction is a reusable
   `krdbg_app` plus install/export (`krdbg::core`, `::ui`, `::kdbg`,
   `::platform_*`), so a VM can add a `debug` command that links the debugger and
   owns its window. A VM-spawns-`krdbg_demo` child is an explicitly labelled
   interim ("open a debugger on this image", not "attach to the running VM"). A
   socket/pipe protocol is not pursued; it would contradict the per-instruction
   session model and breakpoint ownership and cannot carry `DebugInfo`, frames or
   device state.
3. **A canonical CLI surface with a deprecation window.** `krvm surface 1`
   defines `<vm> vm <image> [options] [-- guest args]`, a common core set, per-VM
   extensions namespaced by target, `-h`/`--version`/`--dump-schema`, strict
   numeric validation, and an opt-in family exit-code policy (124 budget, 125
   host error, 126 trap). The shared parser/table lives in KRCompiler
   (`krc::vmcli`); each VM owns its table and generates help from it; krdbg
   consumes the schema for its launcher. Old spellings remain aliases and are
   removed at the next major release, not immediately; semantics that cannot be
   unified (budget unit and defaults, the three input devices, trace style,
   `--base` loader contracts, memory sizes, exit codes before opt-in) stay
   per-VM and are documented.
4. **KR16 gets a text terminal, not a framebuffer.** A host-rendered text
   terminal is added behind a new syscall/device and the shared presenter; KR16
   remains without a framebuffer. The 16-bit/64 KiB profile does not support a
   VRAM aperture, and a framebuffer on this machine is out of scope until the
   broader KR16 C++/EH decision is taken.

## Consequences

- The presenter adds an optional SDL2 dependency to the host builds of kr216 and
  kr232, which are SDL-free today. The null backend and Win32 backend keep a
  no-SDL build possible; the dependency decision is recorded here so the
  definition-of-done's dependency rule is satisfied deliberately.
- krdbg packaging makes the debugger consumable by the VMs; until the adapter
  move, each VM links the debugger against the sibling source tree.
- The CLI change is host-surface only: no image, object, symbol, ABI or target
  descriptor changes, and the compiler's own driver options are untouched.
- The display work rewrites no device semantics; only presentation and input
  plumbing are added.

## Risks

- **Environment parity:** the krdbg adapter installs its own host services rather
  than the VM's CLI host; a debug session may differ from a plain run for file
  I/O, threads and OS mode. A conformance program must run under both.
- **One UI loop:** the presenters own process-global event queues and `SDL_Quit`;
  a VM linking krdbg must supply the presenter itself or surrender its loop.
- **Re-load vs live machine:** no adapter wraps an existing machine, so an
  embedded debugger still reloads the image. "Attach to a running VM" remains a
  later item, not part of this decision.
- **KR16 terminal device** is a new guest ABI: it needs a spec, runtime wrappers
  and an emulator implementation, and must not imply a framebuffer.

## Implementation order

CLI surface (cheapest, unblocks harness and humans) → shared presenter plus kr232
then kr216 display modes → krdbg `krdbg_app`/package extraction and VM `debug`
commands (kr232 first) → KR16 text terminal. Milestones: no change to the
compiler's gate policy; each phase takes the batch family gate before publication.
(ARM64 BitWhiz testing is suspended as of 2026-12-01, so the earlier "one BitWhiz
run per phase" is suspended with it; see `AGENTS.local.md`, *ARM64 test
suspension*.)

## 2026-12-01 implementation decisions (owner)

The owner answered the nine questions needed to implement this ADR. These are
part of the decision, not open questions:

1. **Package home.** The presenter is a new sibling package, `krc-presenter`
   (`krc::presenter`), in KRCompiler; `krc::display` stays dependency-free and
   installable headlessly.
2. **Font ownership: the presenter owns the fonts.** The owner's answer overrides
   the earlier per-VM-grid idea: glyph assets (bitmap or outline) and their
   licences/provenance live with the presenter package, and VMs consume a
   `GlyphSource` from it. This is a documented exception to ADR 0063's "the
   display package carries no font" and to the definition-of-done's asset rule:
   the fonts are bundled presentation assets, not a new external runtime
   dependency; their licence files and provenance must ship with them, and the
   package must record that exception here rather than in a new dependency.
3. **Frame contract.** A `FrameView` adapter over each VM's own committed frame,
   with `krc::display::Surface` used internally for text rendering only. No
   device-model change and no adoption of `Surface` as VM framebuffer storage.
4. **Adapter ownership.** The per-VM debugger adapters move into the VM
   repositories after the krdbg package exists (the roadmap P3.4 direction);
   krdbg keeps only development-time copies until then.
5. **SDL2.** The installed presenter package on Linux always carries the SDL2
   backend; Windows uses the Win32 backend and ships no SDL2 DLL.
6. **Exit codes.** Guest exit statuses pass through verbatim; the opt-in family
   policy uses 124/125/126 only for host budget, host error and trap, and the
   possible guest collision is documented rather than remapped.
7. **Budget option.** Canonical `--max-steps` for all four VMs; the unit is
   documented per VM (KR16 counts cycles), with the existing spellings kept as
   aliases.
8. **Alias removal.** The deprecated spellings are removed at the next major
   version boundary, announced in each repository's release notes.
9. **First deliverable.** The CLI: `krc::vmcli` plus kr232 adoption first, then
   the shared presenter with kr232 display, then kr216, then krdbg packaging and
   `krdbg_app` extraction, with the KR16 text terminal in its own `kr16` session.
10. **Display options are surface-1 names.** `--display`, `--display-source`,
    `--screenshot` and `--quiet` are promoted from the kr232/kr216 local
    extensions into the common core of `krvm surface 1`. The promotion is
    additive — every command line that was valid before parses and runs
    unchanged — so the surface token stays 1 and the schema document's
    `schema_version` stays 1. Per-VM support stays explicit: kr232 declares all
    four, kr216 declares `--display`, `--screenshot` and `--quiet` (its one
    display device has no source choice), and kr32/kr16 declare only `--quiet`:
    kr32 keeps its own `gui`/`display` commands for now and kr16 has no display
    device. The same pass scopes `--trace` and `--stats` to the VMs that
    implement them — kr32, kr16 and kr232 — so the core table no longer claims
    them for kr216, which carries neither. The spelling map is unchanged at 49
    rows because the promoted names have no legacy spelling. `--display-backend`
    and `--scale` are reserved names only: no VM parses them, so they stay out of
    the header and the schema until a VM implements one.
11. **Defaults: an unbounded budget and a window by default (owner, 2026-12-01).**
    `--max-steps` defaults to `0` on every VM — the contract's "no limit" — in
    place of the old per-VM bounds (kr32 and kr232 1,000,000 instructions, kr216
    10,000,000 instructions, kr16 already `0`), and `--display` defaults to
    `window` on the VMs that declare it (kr216 and kr232) instead of being off.
    A run with no `--display` and no `--screenshot` therefore presents in a
    platform window (Win32 on Windows, SDL2 on Linux); `--display=null` or
    `--display=headless` is the headless presenter, `--display=auto` keeps the
    compiled-backend meaning, and `--screenshot` without `--display` stays
    headless and writes the last image without opening a window. Automated
    callers must pass `--display=null`. A missing platform window is a named host
    error (status 125 under the family policy; the VM's own host-error status
    under `legacy`). Both defaults are changed at surface 1 by owner decision, so
    the surface token and `schema_version` stay 1. The compatibility cost is
    accepted and recorded: interactive habits and test harnesses that relied on
    the old implicit 1,000,000-step bound must now pass a budget, and callers
    that relied on an omitted `--display` being headless must now pass
    `--display=null`.

## Follow-ups owned elsewhere

- Restoring hosted Linux CI and scheduling ARM64: options memo prepared, owner
  decision pending. ARM64 BitWhiz verification itself is suspended until the
  pace of change diminishes.
- KR16 C++/exception scope: scoping memo prepared, owner decision pending.
- Dynamic function-pointer `noexcept` (ADR 0068) and parallel test execution
  landed on 2026-12-01; benchmark-driven optimiser work continues from ADR 0075.
