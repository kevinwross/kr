# Architecture decision records

ADRs record why a decision was made, what it costs, and what was rejected. They are required before code depends on a change to:

- ABI, calling convention, data model, or mangling;
- object or executable format;
- symbol/debug format;
- target description schema or target capabilities;
- IR semantics, types, or verifier rules.

A change to a `D-xxx` decision also needs an Appendix A entry in `plan.md`. An ADR does not replace that entry; the two serve different purposes.

## Naming

`NNNN-short-title.md`, numbered in order, for example `0001-kr16-abi.md`.

## Template

```markdown
# ADR NNNN: Title

- Status: proposed / accepted / superseded
- Date: YYYY-MM-DD
- Decision: D-xxx (if applicable)
- Supersedes: ADR NNNN (if applicable)

## Context

What forces the decision; what the current contract says.

## Decision

What is being chosen, precisely enough to implement.

## Consequences

What becomes easier, what becomes harder, what must be migrated, and what the cost is.

## Alternatives considered

What was rejected and why.
```

## Index

- [0001-kr32-c-abi-freeze.md](0001-kr32-c-abi-freeze.md) — accepted; freezes the KR32 C data model, layout, calling convention, and varargs rules.
- [0002-target-descriptor-schema-freeze.md](0002-target-descriptor-schema-freeze.md) — accepted; freezes target descriptor schema v1.
- [0003-ir-core-freeze.md](0003-ir-core-freeze.md) — accepted; freezes the v1.0 typed-SSA IR core.
- [0004-ir-data-array-and-declarations.md](0004-ir-data-array-and-declarations.md) — accepted; adds byte-array constants and declaration-only functions.
- [0005-kro-object-format-freeze.md](0005-kro-object-format-freeze.md) — accepted; freezes the KRO v1 object header, tables, ordering, CRC, and relocation registry.
- [0006-recursive-aggregate-types.md](0006-recursive-aggregate-types.md) — accepted; adds forward/completion construction for named aggregates.
- [0007-varargs-base-opcode.md](0007-varargs-base-opcode.md) — accepted; adds the target-lowered `VaStart` opcode.
- [0008-debug-info-bridge.md](0008-debug-info-bridge.md) — accepted; emits a textual `.debug_info` bridge for the KR32 debugger until KDBG lands.
- [0009-kdbg-v1-freeze.md](0009-kdbg-v1-freeze.md) — accepted; freezes the `.kdbg` v1 header, records, CRC, and dump schema.
- [0010-cxx-class-data-layout.md](0010-cxx-class-data-layout.md) — accepted; freezes the first C++ class data layout and naming contract.
- [0011-m5-static-devirtualization.md](0011-m5-static-devirtualization.md) — accepted; specializes inherited methods per concrete class for G5 without a vtable ABI.
- [0012-weak-linkage.md](0012-weak-linkage.md) — accepted; adds weak IR linkage and KRO weak symbols for inline/`constexpr` functions.
- [0013-dynamic-dispatch.md](0013-dynamic-dispatch.md) — accepted; adds a vptr and per-object virtual slot table for single-inheritance dynamic dispatch.
- [0014-aggregate-parameters.md](0014-aggregate-parameters.md) — accepted; defines small by-value aggregate parameters as consecutive integer-register words on KR32.
- [0015-aggregate-returns.md](0015-aggregate-returns.md) — accepted; returns aggregates of up to 8 bytes in `R0`/`R1` on KR32.
- [0016-kr16-scalar-abi.md](0016-kr16-scalar-abi.md) — accepted; defines the scalar KR16 argument registers, frame layout, and return register for M7.
- [0017-kr16-exec-image.md](0017-kr16-exec-image.md) — accepted; emits a minimal single-unit KR16 EXEC image with a generated startup.
- [0018-global-constructors.md](0018-global-constructors.md) — accepted; initializes namespace-scope objects through a generated `main` wrapper.
- [0019-kr16-object-linker.md](0019-kr16-object-linker.md) — accepted; adds KR16 relocatable objects, absolute relocations, and the linker path.
- [0020-kdbg-source-path-policy.md](0020-kdbg-source-path-policy.md) — accepted; keeps KDBG v1 and adds relative source paths, rewritten at link time by `krld --source-root` and, per the 2026-11-30 amendments, at compile time by `krc --source-root` and for external header roots by the repeatable `--root-map=FROM=TO`, which maps the staged sysroot to the stable `sysroot` token for the build's staged runtimes and images. The third amendment makes a remap-mode compile fail closed: an absolute path no root or map covers is refused and named instead of recorded, and `--record-absolute-paths` is the explicit opt-out.
- [0021-external-globals.md](0021-external-globals.md) — accepted; adds external global declarations to IR and `.extern` emission.
- [0022-internal-globals.md](0022-internal-globals.md) — accepted; adds internal global linkage for C `static` objects.
- [0023-kr32-64-bit-integers.md](0023-kr32-64-bit-integers.md) — accepted; lowers 64-bit integers as a KR32 word pair, with two-word arguments, an `R0`/`R1` return, and division libcalls.
- [0024-kr32-tile-intrinsics.md](0024-kr32-tile-intrinsics.md) — accepted; adds the IR intrinsic opcode, lowers the `kr32::matrix` surface to tile instructions, and implements memory-class aggregate returns in `R4`.
- [0025-rtti-vtable-typeinfo.md](0025-rtti-vtable-typeinfo.md) — accepted; replaces the per-object vtable with weak `_ZTV`/`_ZTI` globals and implements `typeid` and pointer `dynamic_cast`.
- [0026-exception-descriptors.md](0026-exception-descriptors.md) — accepted; freezes the `.cpp_except` descriptor, the frame walk, landing pads, and the exception runtime, without destructor cleanup yet.
- [0027-exception-cleanup.md](0027-exception-cleanup.md) — accepted; adds cleanup landing pads that run live destructors and chain into the handler.
- [0028-kr16-stack-arguments.md](0028-kr16-stack-arguments.md) — accepted; freezes how KR16 passes more than three scalar arguments.
- [0029-kr16-variadic-calls.md](0029-kr16-variadic-calls.md) — accepted; freezes how KR16 passes and reads a variadic argument list.
- [0030-debug-display-names.md](0030-debug-display-names.md) — accepted; gives IR functions a debug display name used in the F record.
- [0031-function-template-instantiation.md](0031-function-template-instantiation.md) — accepted; deduces a function template's parameters and instantiates it per type.
- [0032-class-template-instantiation.md](0032-class-template-instantiation.md) — accepted; instantiates a class template per type as the record Tag__type.
- [0033-non-type-template-parameters.md](0033-non-type-template-parameters.md) — accepted; a parameter written int N becomes a literal in the instance, tagged Buffer__int__4.
- [0034-integer-literals-on-narrow-targets.md](0034-integer-literals-on-narrow-targets.md) — accepted; types an integer literal per C11 on a narrow profile and diagnoses one that fits no type, and records that a 64-bit value still cannot be carried.
- [0035-class-template-member-bodies.md](0035-class-template-member-bodies.md) — accepted; a declaration records the type it resolved to while the instance's bindings are active, so a body no longer sees the pattern's stub type.
- [0036-reference-representation.md](0036-reference-representation.md) — accepted, amended 2026-12-14; a record lvalue is its address, a reference slot holds an address, and a reference-returning call answers with one; a by-value call result is materialised into a temporary when a member needs its address (G-227).
- [0037-address-array-pointer-width.md](0037-address-array-pointer-width.md) — accepted; a verifier rule about address-shaped constants asks the module's target for the pointer width rather than naming 32 bits.
- [0038-kr32-has-exceptions.md](0038-kr32-has-exceptions.md) — accepted; KR32 has exception handling, so its profile reports it and cleanup pads are created for it again.
- [0039-lazy-member-bodies.md](0039-lazy-member-bodies.md) — proposed; a class template instance's member bodies are analysed and generated when used, so an unused body cannot reject a valid program.
- [0040-weak-template-definitions.md](0040-weak-template-definitions.md) — accepted; a template's definition is emitted weak, the KR16 assembler accepts .weak, and the object writer records the binding, so two translation units can define the same template.
- [0041-function-sections.md](0041-function-sections.md) — proposed; each KR16 function gets its own section, so section GC can drop the ones nothing references.
- [0042-int-substitution-is-a-fallback.md](0042-int-substitution-is-a-fallback.md) — proposed; a template pattern whose body calls a parameter of template-parameter type stays a declaration, because the int substitution cannot describe that call.
- [0043-branch-promotion.md](0043-branch-promotion.md) — accepted, implemented at `185aa0e`; the assembler promotes an out-of-range `BRA` to `JMP`, which needs label positions recorded first.
- [0045-pattern-body-is-a-template.md](0045-pattern-body-is-a-template.md) — proposed; a template whose parameters include a pack is never served by the int-substituted pattern, because no substitution represents a pack.
- [0046-object-layout-and-aggregate-rules.md](0046-object-layout-and-aggregate-rules.md) — accepted; a record's size comes from each field's own alignment, the KR16 backend lays it out the same way, and a by-value aggregate's class asks the target's `aggregate_rules`.
- [0047-kr16-aggregate-returns.md](0047-kr16-aggregate-returns.md) — withdrawn; it chose `R6`, which is the KR16 status register.
- [0048-kr16-aggregate-return-destination.md](0048-kr16-aggregate-return-destination.md) — accepted; an aggregate return on KR16 passes its destination as a hidden stack argument, because no general-purpose register is free.
- [0049-register-allocation-wiring.md](0049-register-allocation-wiring.md) — accepted; the register allocator runs as an `-O1`-only behaviour, with `-O0` keeping a frame slot for every value. Its point 2 is superseded by [0060](0060-o1-default.md).
- [0050-type-canonicalisation.md](0050-type-canonicalisation.md) — accepted; `TypeContext` caches constructed pointer, array and function types, so two `ptr<i32>` are the same type rather than two equal ones.
- [0051-allocate-on-machine-form.md](0051-allocate-on-machine-form.md) — proposed; the KR32 backend would select and allocate on the recorded machine form, which changes every `-O1` output.
- [0052-kdbg-variable-scope-ranges.md](0052-kdbg-variable-scope-ranges.md) — proposed; a `Variable` record carries a half-open live range, so a debugger reports a reused slot as unavailable rather than reading whatever replaced it.
- [0053-kr216-target-profile.md](0053-kr216-target-profile.md) — accepted; registers KR216 as a fourth target with the `Ip16Long32` data model, schema v2's `this_register` and `sret_register`, and `docs/abi-kr216.md`.
- [0054-kr216-image-container.md](0054-kr216-image-container.md) — accepted; fixes the `K216` container header, section records and loader rules for the kr216 executable image.
- [0055-kr216-exception-descriptor.md](0055-kr216-exception-descriptor.md) — accepted; fixes the 16-bit `.cpp_except` descriptor, landing-pad entry state and frame walk.
- [0056-kr216-64-bit-calling-convention.md](0056-kr216-64-bit-calling-convention.md) — accepted; a 64-bit argument occupies four integer slots and a 64-bit result is returned in R2–R5.
- [0057-kr232-target-profile.md](0057-kr232-target-profile.md) — accepted; registers KR232 as a fifth target with the `Ilp32` data model (no 64-bit type), schema v2 unchanged, target ID 5, the R6 aggregate destination and `docs/abi-kr232.md`.
- [0058-kr232-image-container.md](0058-kr232-image-container.md) — accepted; fixes the `K232` container: 64-byte header with 32-bit addresses, 32-byte section records, the reset word at `0x0100` for a kernel image, and one reader for kernel and user images.
- [0059-kr232-variadic-arguments.md](0059-kr232-variadic-arguments.md) — accepted; `va_list` as a pointer into the eight-byte argument slots ADR 0057 already fixes, three builtins and one IR operation, so a guest function declared with `...` becomes writable.
- [0060-o1-default.md](0060-o1-default.md) — accepted; `-O1` is the default optimisation level, with the runtime and phi-copy defects that kept it non-default fixed and tested.
- [0061-function-definition-location.md](0061-function-definition-location.md) — accepted; `ir::Function` carries its definition's source location, and backends emit a `.L<symbol>.begin` entry label plus a line record for it so a breakpoint on the definition stops before the prologue.
- [0062-kr232-integer-offset-forms.md](0062-kr232-integer-offset-forms.md) — accepted; the kr232 assembler falls back to `F0` modes 6/7 for an integer address beyond `d8`, so offsets the ISA already defines become assemblable.
- [0063-shared-display-package.md](0063-shared-display-package.md) — accepted; the display device, framebuffer core and common ABI live in KRCompiler's `krc::display` package, each VM reserves one hypercall number and marshals the canonical block, and kr216 is the first consumer of the installed package.
- [0064-display-end-of-input.md](0064-display-end-of-input.md) — accepted; display ABI version 2 adds `DISPLAY_END_OF_INPUT` (-4) and an explicit host input-close state, so `READ_LINE`/`GET_KEY` can report that nothing more will arrive and a guest `getchar` loop reaches EOF.
- [0066-by-value-aggregate-argument-ownership.md](0066-by-value-aggregate-argument-ownership.md) — accepted; a by-value record parameter is copy-constructed exactly once by the caller into the parameter object, the callee owns and destroys it on every exit, and a record non-trivial for a call is memory class whatever its size.
- [0067-kdbg-indirect-variable.md](0067-kdbg-indirect-variable.md) — accepted; KDBG v1.2 adds an indirect variable location (bridge `I`, record tag 19) so a by-value aggregate parameter's hidden-pointer slot can be dereferenced and shown live, with no KRO or ABI change.
- [0068-implicit-noexcept.md](0068-implicit-noexcept.md) — accepted; a destructor and a copy or move constructor are implicitly non-throwing unless declared `noexcept(false)`, a function declared `noexcept` is non-throwing, and a call to one unwinds into a per-function terminate pad that exits 134. The 2026-11-30 amendments route a virtual-destructor delete slot, a lambda body, a synthesized member-destructor or global wrapper body, and a statically known indirect callee.
- [0069-size-optimisation-tier.md](0069-size-optimisation-tier.md) — accepted; `-Os` is a distinct size tier rather than an alias for `-O2`: a no-growth inlining budget for multi-call-site bodies, producer-move coalescing on KR32 and store/load forwarding on KR16, with `-O2`'s text unchanged.
- [0070-assignment-operator-symbols.md](0070-assignment-operator-symbols.md) — accepted; an assignment operator's symbol carries its operand's value category (`<Class>_op_eq_<lvalue|rvalue|value>`), so a copy and a move assignment are two functions and a class-body declaration names the symbol its out-of-line definition provides.
- [0071-member-overload-symbols.md](0071-member-overload-symbols.md) — accepted; a member name declared at more than one parameter signature emits each overload as `<Class>_<method>__<signature>` from the same key on the declaration, in-class definition and out-of-line definition paths, so a same-name overload is callable and a declaration links to its own definition.
- [0072-typed-data-array-images.md](0072-typed-data-array-images.md) — accepted; `ConstantDataArray` is the target-width byte image of any pointer-free type, so a floating-point scalar, an array of them or a record containing them is emitted as data instead of being zero-filled and written by a run-time store. It extends 0004 and changes no object, symbol, ABI or target-descriptor contract.
- [0073-overloaded-member-dispatch.md](0073-overloaded-member-dispatch.md) — accepted; member calls and member operators rank their overload sets by signature, virtual slots are keyed by name, constness and parameter signature, and plain assignment ranks declared `operator=` by conversion with value-category preference, making the four previously unreachable `<string>` forms callable. Classes with one virtual per name keep their vtable layout.
- [0074-vm-host-surfaces.md](0074-vm-host-surfaces.md) — accepted; the host-surface direction for the VM family: one shared presenter with optional SDL2, krdbg embedded as a library with a labelled child-process interim, a canonical `krvm surface 1` CLI with a deprecation window, and a text terminal (no framebuffer) for KR16.
- [0075-alloca-load-elimination.md](0075-alloca-load-elimination.md) — accepted; `-O1` and above eliminate a redundant load from a non-escaping alloca (one reaching store and definite initialization for a forward; no users for a removal), with forwarding gated to a value a register-allocating target reads from a register where the load stands. It exposed and fixes a KR232 one-word slot-colour interval defect. No IR, object, symbol or ABI change.
- The 2026-12-01 implementation decisions on 0074 fix the package home, presenter-owned fonts, the FrameView frame contract, adapter ownership, SDL2 in the Linux package, verbatim guest exit codes, canonical `--max-steps` with per-VM units, the surface-1 defaults (`--max-steps=0`, `--display=window`), alias removal at the next major, and CLI-first ordering.
- [0077-o2-default.md](0077-o2-default.md) — accepted; `-O2` is the default optimisation level for every target, build scripts stop naming a level except where the level is the test subject, and the debugger resolves `-O2` everywhere (ADR 0060 superseded).
- [0078-display-grid-cursor-erase.md](0078-display-grid-cursor-erase.md) — accepted; display ABI version 3 adds grid request/lock, cell erase, clear-to-end-of-row and cursor query, with a struct cursor C API and an advisory grid lock; host-initiated resizes are observed by polling `INFO`.
- [0079-kr32-atomics.md](0079-kr32-atomics.md) — accepted, amended 2026-12-14; KR32 gains LL/SC/FENCE assembly, C11 `_Atomic`/`<stdatomic.h>`, `__builtin_ll/sc/fence` and `__atomic_*`, and C++ `<atomic>` with a runtime lock fallback for 8-byte/floating and trivially copyable aggregate atomics; the amendments cover aggregate byte-image operations and value-bit compare masks (padding ignored), deleted atomic copies, `std::atomic<long double>`, class-qualified `atomic_flag` members, call-result access detection with cached call types, refined trivial-copyability, and failed-instantiation teardown.
- [0080-section-gc-and-runtime-splitting.md](0080-section-gc-and-runtime-splitting.md) — accepted; section-level GC is the first runtime-splitting mechanism, with canonical target resolution, `.cpp_except` pruning, `.init_array` roots and debug filtering; archives remain eager and are documented as such.
- [0081-millisecond-sleep-host-service.md](0081-millisecond-sleep-host-service.md) — accepted; SYS 64 is a uniform host-service millisecond sleep on KR32, KR216 and KR232, exposed as the krc extension `void sleep(unsigned long milliseconds)` in `<stdlib.h>` (milliseconds, not POSIX seconds; `<unistd.h>` gains no sleep), with the host releasing the CPU and the KR232 kernel forwarding the call.
- [0082-i1-one-byte-storage.md](0082-i1-one-byte-storage.md) — accepted; `i1` is one storage byte in the IR, matching the backends, so a pointer-free bool scalar, array, record or mixed float/bool aggregate can be a `ConstantDataArray` image; IRGen removes the bool run-time-initialisation workaround and writes bool image values with C's truth conversion. No ABI, object, symbol, target-descriptor or KDBG change.
- [0083-heap-redesign.md](0083-heap-redesign.md) — accepted; O(1) free via an unordered doubly-linked free list and physical-predecessor pointer, immediate coalescing/top absorption, in-place realloc grow/shrink, KR232 64 KiB kernel stack guard band and user-mode allocator; moving compaction is not performed (documented safe alternatives); block layout, `_heapwalk` fields and first-fit outcomes are preserved.
- [0084-display-viewport.md](0084-display-viewport.md) — accepted; display ABI version 4 adds `SET_VIEWPORT` (15), `GET_VIEWPORT` (16) and `RESET_VIEWPORT` (17) and an absolute text-output viewport: `CLEAR`, text output, wrap/scroll, erase, cursor validation and line-editor width are viewport-local, the default full-grid viewport keeps version-3 behaviour, and the viewport is shared state of the `TextDisplay`, including the kr232 terminal page.
- [0085-display-range-color.md](0085-display-range-color.md) — accepted; display ABI version 5 adds `CHANGE_COLOR_BG` (18) and `CHANGE_COLOR_FG` (19), a five-word absolute grid rectangle recolouring only one channel of every covered cell (blanks included) while preserving codes, the other colour, cursor, editor, viewport, current colours and queues; the active viewport is ignored and only the full grid clips. The 16-bit block is 12 bytes with the colour split low/high, and the guest API takes a `const struct display_viewport *range` (NULL is bad argument).
- [0086-multi-target-project-document-v3.md](0086-multi-target-project-document-v3.md) — accepted; a version-3 `.krproj` carries shared name/description/build root/sources/external/build and a `targets` map of per-target profiles (optimization, listings, selections, output, entry, base, far-calls, includes, defines, custom objects). Version 2 stays single-target in target-extension files, version 1 stays legacy read-only, and discovery/save classify `.krproj` by version; a profile resolves to the existing single-target `Project` for the builder and editor, and host/builder/UI wiring follows separately.
- [0087-target-catalog-overlays.md](0087-target-catalog-overlays.md) — accepted and wired; user and project JSON overlays layer over the toolchain target catalog (toolchain < user < project), patch groups/items/regions/examples additively by id while preserving order, validate the merged catalog once after all layers, and resolve each layer's assets only inside that layer's allowed root; no removal or top-level identity overrides in version 1. The demo host's content-signature cache/generation, ProjectBuilder, BuildChain and the surface catalog cache read the layered catalog.

- [0088-cross-tu-global-init.md](0088-cross-tu-global-init.md) — accepted; non-main translation units with constructor-driven globals register their per-TU initializer/destructor in .init_array/.fini_array, startup walks init forward and fini backward on all targets, and the main unit keeps the existing wrapper and runs after the init arrays; no object or symbol format change.
- [0089-display-cursor-relative.md](0089-display-cursor-relative.md) — accepted; display ABI version 6 makes `CURSOR` and `GET_CURSOR` use coordinates relative to the active viewport's top-left. The cursor keeps its relative cell when the viewport moves, resets or the grid resizes, clamping only to a smaller viewport; viewport and range-colour rectangles and click coordinates remain absolute.
- [0090-display-clear-home.md](0090-display-clear-home.md) — accepted; display ABI version 7 makes `CLEAR`/`display_clear()` cancel an active line editor and home the cursor to the active viewport's top-left `(0, 0)` cell, while still clearing only the viewport and leaving visibility, input queues and outside cells unchanged.
- [0091-loopback-http-debug-api.md](0091-loopback-http-debug-api.md) — accepted; adds the opt-in loopback HTTP JSON debug front end beside unchanged DAP, normalizes real guest stdin/stdout/stderr across all three VMs with default display routing and normal-`vm` host mirroring, adds the always-on HTTP I/O tee with attributed ranges/cursors/tails, text-cell pointer input, skills/schema, and the passive output-only viewer.
- [0092-cleanup-entry-line-breakpoints.md](0092-cleanup-entry-line-breakpoints.md) — accepted; line breakpoints select normal cleanup entries (return or closing brace) before destructors, skip compiler-synthesized exception-cleanup rows while retaining them for stack display, and add an optional breakable flag to the L-record bridge and KDBG line records (minor 3).
