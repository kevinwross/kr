# 0020 — KDBG source-path policy

**Status:** Accepted

**Date:** 2026-11-11

## Context

KDBG v1 records source paths in its `.kdbg_src` section. The compiler bridge
records the path by which the source was opened, which is usually a host
absolute path. That violates the portable-output rule in `plan.md` D-035 and
makes a debug image depend on the machine that produced it.

KDBG v1 is frozen: its header, section directory, record encoding, and string
table cannot gain a new mandatory field without a version break. The open item
asks for a source-root decision before debug-path work.

## Decision

- KDBG v1 keeps its record layout; there is no new mandatory table.
- `krld --source-root=DIR` rewrites every `Source` path under `DIR` to a
  `/`-separated path relative to `DIR` before encoding KDBG. Paths outside
  `DIR` are copied unchanged.
- Without `--source-root`, `krld` preserves the recorded path. This keeps
  existing images and debugger sessions working.
- The build passes the project root for its KR32 runtime links, so repository
  sources appear as `tests/fixtures/c/hello.c`, `targets/...`, and so on.
- Relative paths are resolved by the debugger against the image or a configured
  source root. A KDBG-side root table and a v1.1 path-remap record are deferred;
  they would require a format version decision.
- `--source-root` is a link-time transformation, not a compiler option, because
  KDBG is owned by `krld` and the linker already owns final addresses.

## Consequences

- Project sources produce deterministic, machine-independent KDBG images when
  the root is supplied.
- External headers outside the root keep their recorded paths; a future root
  table can address those without changing existing v1 images.
- `krc --dump-symbols` shows relative paths for rooted links.
- No KDBG version bump, no new record, and no change to the KRO object format.

## Alternatives considered

- **Add a source-root table to KDBG v1.** Rejected: v1 is frozen and a new
  mandatory section breaks readers that validate the known section set.
- **Normalize in the compiler front end.** Rejected at the time: the linker owns
  debug emission and the same object may be linked with a different root. The
  compile-time amendment below revives the front-end half for the paths the
  compiler itself records; the linker keeps its own rewrite.
- **Store only basenames.** Rejected: collisions between `src/a.c` and
  `tests/a.c` would make the debug source list ambiguous.

## Amendment: compile-time build-root remap (2026-11-30)

The decision above is amended. The final Decision bullet — "`--source-root` is a
link-time transformation, not a compiler option" — no longer holds: an object's
bytes also depend on the absolute root, so the rewrite has to reach the compiler
as well. The KDBG and KRO formats do not change.

### Why the link-time rewrite is not enough

A build that names sources by absolute path records that path in the object's
`.debug_info` bridge. On KR32 and KR16 the bridge is the only place the path
lives, but KR232's assembler hashes the whole assembly text into every
`.L<hex>_` debug label, and its generated assembly carries the path in
`.debug_line` directives; KR216 hashes the translation unit's recorded source
name and its functions' definition files into its label prefix. So the same
source compiled under two absolute roots produces different code bytes before a
linker ever runs, and `krld --source-root` — which rewrites the merged bridge —
cannot repair the object or the hash.

### Decision

- `krc` accepts `--source-root=DIR` (and `--source-root DIR`) at compile time as
  well as link time. At compile time it rewrites every recorded source path that
  is absolute and lexically under `DIR` to the `/`-separated path relative to
  `DIR`, before the debug bridge and the generated assembly are produced. That
  one point feeds the bridge's `S` records, the KR232 `.debug_line` directives
  and therefore the KR232 whole-text hash, the KR216 label hash and the
  recorded `source_name`.
- The rewrite is lexical and exact. It compares path components after removing
  `.` and `..`, never touches the filesystem, the working directory, the
  environment, symlinks or letter case, and returns a relative path or the
  original bytes unchanged. Two hosts that pass their own root therefore record
  the same relative path for the same source.
- At compile time `DIR` must be an absolute path. A non-absolute root is
  refused, and an absolute input that is not under `DIR` is refused rather than
  silently left absolute, because either would produce an object that still
  depends on the build host. A relative input is already portable and is
  copied unchanged.
- Composition with the link-time rewrite, which is retained:
  1. the compile stage applies the rewrite to the paths the compiler records;
  2. the link stage applies the same option to the bridge records it merges,
     but only to records that are still absolute;
  3. so a relative path is never rewritten twice, passing the same root at both
     stages is idempotent, and a link-time root may still normalise absolute
     paths the compile stage left alone (headers outside the compile root, or
     objects compiled without the option).
  The link-time stage keeps its historical acceptance of a relative root; only
  the compile-time stage requires an absolute one.
- `__FILE__` and diagnostics keep the physical path: the option changes the
  paths recorded for the debugger, not a program-observable string and not the
  location a diagnostic quotes.
- Scope: only paths under `DIR` are remapped. Headers reached outside it — the
  staged sysroot in particular — keep their recorded paths; normalising the
  sysroot and the rest of the build tree is a separate, later decision.

### Consequences

- The same source compiled under two absolute roots on one host produces
  byte-identical objects for all four VM targets, and a linked image built from
  them is identical too. Across hosts this removes the recorded-path difference
  for the translation unit and for headers under the same root.
- A build that passes relative paths is unaffected: the option has nothing to
  rewrite, and a build without the option records exactly what it did before.
- Objects whose code comes from headers under another absolute root (the staged
  sysroot, `<tuple>` and friends) remain host-dependent until the sysroot policy
  lands.
- No new object, section, symbol or KDBG field; existing path strings carry
  different bytes. No KDBG version bump and no `.debug_info` record change.

### Alternatives considered

- **A separate `--build-root` or `--remap-path-prefix=FROM=TO` option.**
  Rejected for this step: it is the same transformation the link stage already
  names, and two spellings for one policy invite a build that passes only one of
  them. A general from/to mapper remains a possible later extension.
- **Remap in the driver only.** Rejected: the `krc::toolchain` facade is the
  public build surface, and a host that compiles through it must be able to get
  deterministic objects without shelling out to the driver.
- **Resolve the root with the filesystem (`relative`, canonical paths).**
  Rejected: it would make the recorded bytes depend on the working directory,
  symlinks and case folding, which is exactly the host dependence the option
  exists to remove.

## Amendment: sysroot/header mapping (2026-11-30)

This supersedes the scope bullet of the compile-time amendment above and resolves
its stated open consequence: headers reached outside `--source-root` are
normalised too, by a mapping the caller supplies. The previous amendment solved
the translation unit's own path and left `sysroot/`, `<tuple>` and every other
external header recording the build host's absolute path.

### Why the source root is not enough

The real build compiles `targets/**` with absolute source paths and reaches the
staged sysroot at `<build>/<preset>/stage/sysroot`, which is under the source
root but not portable: the preset name is part of it. A header's path is length-
and content-significant in the ways the compile-time amendment lists — the
`.debug_info` bridge records it, KR232's assembler hashes the whole assembly
text into every `.L<hex>_` label, and KR216 hashes the recorded source and
definition names — so an object whose code comes from a header differs between
two hosts before a linker runs, and the staged runtime objects (which include
`<stdarg.h>`, `<stdlib.h>`, `<time.h>` and `<locale.h>`) differ with it. A linked
image inherits those records and keeps differing.

### Decision

- `krc` accepts a repeatable `--root-map=FROM=TO` at compile time as well as at
  link time; `krc image` and `krld` accept it at link time (the `--source-root`
  spelling of each tool stays as it was). `krc` also accepts the two-argument
  form `--root-map FROM TO`. `FROM` is an absolute directory; `TO` is a
  non-empty relative prefix whose components are neither `.` nor `..` — a single
  token such as `sysroot` or a relative path such as `external/libc`. A malformed
  map is refused and named, because a silently ignored map leaves the host path
  the option exists to remove.
- A recorded path that is absolute is matched against the maps in the order they
  were given, and the first match wins: the remainder under `FROM` is appended to
  `TO` with `/` separators. Only then is `--source-root` consulted. A build maps
  its staged sysroot first, so a header under it records
  `sysroot/include/stdarg.h` rather than `build/<preset>/stage/sysroot/...` or an
  installed absolute prefix. The mapping is lexical and exact, with the same
  component comparison, filesystem independence and `/` output as the source-root
  rewrite, and a relative path is never rewritten.
- Compose with the two rewrites that already exist:
  1. the compile stage applies the maps and then the source root before the debug
     bridge and the generated assembly exist;
  2. the link stage applies the same maps to bridge records that are still
     absolute, then its source-root rewrite, which keeps its historical
     filesystem-relative behaviour and its tolerance of a relative root;
  3. a record the compile stage made relative — token or root-relative — is left
     alone at link, so passing the same options at both stages is idempotent.
- At compile time every absolute input must be under `--source-root` or under one
  of the maps; an input no option covers is refused with the input named, and a
  relative input is still copied unchanged. A build that passes neither option
  records exactly what it did before.
- The build wires the option in behind `KRC_BUILD_PATH_REMAP` (default `ON`) and
  `KRC_SYSROOT_TOKEN` (default `sysroot`): the `krc` invocations that produce the
  staged KR32/KR16 runtimes and KR232 packages pass
  `--source-root=<source tree>` and `--root-map=<staged sysroot>=<token>`, and
  the image link helpers take the same options as an optional `REMAP_ARGS` list.
  A build with the option off produces the historical bytes.

### Consequences

- The staged runtime objects and the images linked by the recipe that passes the
  options no longer carry a per-host source root or sysroot root, so they are
  byte-identical between a Windows and a Linux checkout of the same revision.
  Turning the build option off restores the previous bytes for a debugging
  session that wants the physical paths.
- The bytes of the shipped staged runtimes change when the option is on: only
  path strings in `.debug_info`/`.debug_line` and the debug-label hashes that
  cover them change. Executable instructions, section layout, relocations and the
  ABI do not; a consumer that links the runtime is unaffected.
- What remains host-dependent: `__FILE__` and diagnostics still quote the
  physical path; a header under an absolute root no map covers (for example an
  external `-I` tree, or a sysroot not passed to `--root-map`) still records that
  root; and an object compiled without the options keeps its absolute paths. The
  test suite's fixture compiles generally keep their historical command lines, so
  an image built from such a fixture can still carry that fixture's sysroot path
  unless the recipe passes the map.
- No KRO section, symbol, `.debug_info` record or KDBG field changes, and no
  format version moves; only path strings carry different bytes.

### Alternatives considered

- **Let `--source-root` be repeated, each root mapping to its own relative
  path.** Rejected: two records from different roots could collide (`include/x.h`
  from the sysroot and from a checkout) and a debugger could not tell them apart.
  A token names the origin and keeps the record unambiguous.
- **Take all roots as one list in a single option value.** Rejected: the other
  include-like options are repeatable, and a repeated option keeps a clear
  first-match order without inventing a list syntax.
- **Map only at link time.** Rejected for the same reason the compile-time
  amendment gives: the object's own bytes and the KR232/KR216 label hashes depend
  on the paths before a linker sees them.
- **Map the compiler's default sysroot automatically.** Rejected: the link-time
  stage is a separate program with no sysroot concept, so a build could not pass
  the same mapping to both stages, and an implicit mapping is one the caller
  cannot see in the command line it reviews.

## Amendment: fail-closed unmapped header roots (2026-11-30)

This supersedes the sysroot/header amendment's remaining host-dependence
consequence: a header under an absolute root no map covers is no longer recorded
silently. Mapping only helps a build that names every root it reaches, and the
previous amendment left a build that missed one looking correct while its bytes
depended on the host.

### Why a supplied map is not enough

The sysroot/header mapping removes host paths only for the roots the caller
names. A header reached through an absolute `-I` tree — an installed SDK, a
package manager include directory, a sysroot the build did not pass to
`--root-map` — records that root's absolute path. The path is
length- and content-significant exactly as the earlier amendments describe: the
`.debug_info` bridge records it, KR232's assembler hashes the whole assembly text
into every `.L<hex>_` label and its `.debug_line` directives carry it, and KR216
hashes the recorded names. A build can therefore pass `--source-root`, include an
external SDK, and still produce objects and images that differ between two hosts
while every check it runs passes. That is the divergence the policy exists to
remove, so the policy has to fail when the caller forgot a root rather than
succeed with a host path.

### Decision

- The `krc` compile stage is fail-closed in remap mode. A compile is in remap
  mode when it passes `--source-root` or at least one `--root-map`; without
  either it records exactly what it recorded before, absolute paths included.
- Every path the compiler records is classified by
  `frontend::classify_recorded_path`: `Relative` (not absolute, portable as it
  stands), `Mapped` (absolute, under a map), `Rooted` (absolute, under
  `--source-root`), or `Unmapped` (absolute, under neither). A remap-mode compile
  that records an `Unmapped` path is refused before the object or the generated
  assembly is written. Each refused path is named and the diagnostic tells the
  caller to add `--root-map=<absolute directory>=<token>` for its root.
- The rule is about what is recorded, not which files were opened. A relative
  path is never refused, and a path under the source root or a map is rewritten
  exactly as before. The classification runs at the points where the compiler
  records a path: `SourceManager::recorded_file_name`, which the bridge, the
  KR232 `.debug_line` directives and the definition-file part of the KR216 label
  hash read — so a path introduced by `#line` is covered too — and the
  caller-supplied translation-unit name where the KR216 label hash and the KR232
  assembler record it. The driver sets that name to the input it already checks;
  the facade applies the same rule to it so an embedding host cannot record an
  uncovered absolute name. A header that contributes only declarations records
  nothing and is not refused, and `-fsyntax-only` and `-E`, which record nothing,
  are unaffected.
- `--record-absolute-paths` is the explicit opt-out. In remap mode it records an
  uncovered absolute path unchanged, as before the amendment, for a debugging
  session that wants the physical location. It changes no rewrite, and it is a
  compile-stage option: a build that wants it passes it to `krc` compile
  invocations, not to `krc image` or `krld`.
- The link stage keeps its rewrite-only behaviour: it maps and root-rewrites the
  bridge records it merges but does not refuse a record it cannot make portable.
  It may be given objects produced by a compiler or build that did not enforce
  the policy, and normalising what the compile stage left alone is the reason the
  link-time option exists at all. Compiling with the policy is what makes the
  object host-independent; the link's job remains to make the image as portable
  as the objects allow.
- The compile stage's existing early refusal of an absolute command-line input
  that no option covers is guarded by the same flag, so one opt-out governs both
  the source inputs and the paths they include.
- No object, section, symbol, `.debug_info` record or KDBG field changes, and
  nothing that was portable before changes bytes.

### Consequences

- A build that forgot a `--root-map` for an external header root fails with the
  path named instead of producing host-dependent objects. This completes the
  multi-root policy: every absolute root a remap build reaches is either the
  source root or a map.
- A build that passed `--source-root` alone while including an absolute external
  header tree must now either map that root — which makes the build
  host-independent — or pass `--record-absolute-paths`, which restores the
  previous host-dependent bytes. The build recipe that ships the staged runtimes
  already maps its sysroot, so it is unaffected; a runtime source that started
  including an unmapped absolute tree would stop the build instead of silently
  making the shipped object host-dependent.
- A relative-path build is unchanged, with or without the remap options: a
  relative source and a relative `-I` record relative paths, which the policy
  never refuses.
- The link stage remains tolerant, so `krld --source-root` on objects compiled
  without the options keeps working. A build that needs the guarantee obtains it
  by compiling with the policy, not by relying on the link stage.

### Alternatives considered

- **Deterministic auto-tokenisation: map each unmapped absolute root to a stable
  token in first-encounter order.** Rejected. It is an implicit mapping the
  caller cannot see in the command line it reviews, which is the reason the
  sysroot amendment already rejects an automatic sysroot map. The token's meaning
  depends on the order in which roots appear in the recorded set, which depends
  on the SDK's contents and the preprocessor's traversal rather than only on the
  include search order: two hosts whose SDK copies differ in a header's presence
  silently assign different tokens to different roots, which is the same class of
  divergence this amendment exists to make loud. It also rewrites paths for every
  remap build that currently keeps an absolute header path, changing recorded
  bytes that a debugger session may rely on, with no opt-out less coarse than the
  one this amendment needs anyway. And KDBG v1 still has no root table, so an
  `external/1/...` record is no more resolvable by a debugger than an absolute
  path.
- **Refuse at link time instead of compile time.** Rejected: the bytes diverge
  before a linker exists — the object's bridge and the KR232 hash already cover
  the path — the link stage may legitimately be given objects compiled without
  the policy, and its documented job is to normalise what it can. A link-time
  refusal would break that use case while still not preventing the object-level
  divergence.
- **Warn rather than refuse.** Rejected: the object is already host-dependent
  when the warning prints, and a warning in a large build log does not stop the
  host-dependent artifact from being shipped.

