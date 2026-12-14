# scripts

The entry points the tree uses for gates, releases, packaging and the canonical
toolchain collections.

| Script | Purpose |
|---|---|
| `doctor.ps1` / `doctor.sh` | Report whether the host has the tools a gate needs; non-zero when one is missing. |
| `gate-windows.ps1` | Windows host gate: doctor, configure, build, test, row-count assertion. |
| `gate-linux.sh` | Linux host gate; from a `/mnt` checkout it refreshes and re-executes from the ext4 mirror. |
| `assert-rows.sh` | Assert a preset's ctest row counts against `row-counts.tsv`. |
| `release.ps1` / `release.sh` | Deterministic release archive, `SHA256SUMS` and install tree. |
| `verify-release.ps1` / `verify-release.sh` | Build the archive twice, compare it byte for byte, then run it unpacked. |
| `parity.ps1` | Compiler byte-parity harness over the frozen corpus. |
| `kr-mirror.sh` | Refresh `~/mirrors/<repo>` for a Linux build; one mirror, one writer. |
| `measure-code-size.py` | Measure code size against `code-size-baselines.tsv`. |
| `measure-kr232-allocator.py` / `.ps1` | Fixed-corpus kr232 allocator measurement: instruction and byte size, emitted frames, VM steps and allocator signals; compare against a saved baseline. |
| `refresh-canonical-bins.ps1` / `.sh` | Build, collect and verify `<repo>/bin` and `<repo>/bin/debug`; safe while a collection executable runs. |
| `tests/` | Focused script tests; today the canonical-refresh test pair. |

## kr232 allocator measurement

`measure-kr232-allocator.py` compiles a fixed corpus (BalancedTree and its
`insert` clones, `<string>`, `<vector>`, StartrekNG, the kernel-blit image and
the display runtime driver) at `-O2` and `-O1`, and prints instruction count,
KRO text bytes, emitted frame bytes, VM steps and allocator signal counts. Raw
assembly, objects, images, `--dump-stats` output, `summary.tsv`, `functions.tsv`,
`commands.txt` and `toolchain.txt` go under `build/local-alloc-measure/<tag>/`.

The baseline captured at krc revision 45d4f47 is
`scripts/kr232-allocator-baseline.tsv` (summary rows; the full baseline with
`functions.tsv` and raw outputs is `build/local-alloc-measure/baseline/`).
Compare a run against it with:

```powershell
python scripts/measure-kr232-allocator.py --tag current --compare-to scripts/kr232-allocator-baseline.tsv
pwsh -File scripts/measure-kr232-allocator.ps1 --tag current --compare-to build/local-alloc-measure/baseline/summary.tsv
```

The corpus, metric and signal definitions, the `--far-calls` split between the
static and image builds, and the historical-compiler recipe are documented in
the script's docstring.

## Canonical bin collections

The five shipped executables — `krc`, `krld`, `kr32`, `kr216` and `kr232` — live
in two canonical collections under the repository root:

| Configuration | Collection | Filled by |
|---|---|---|
| Release | `<repo>/bin` | `windows-msvc-release` / `linux-gcc-release` |
| Debug | `<repo>/bin/debug` | `windows-msvc-debug` / `linux-gcc-debug` |

A collection is a working toolchain root, not just a binary directory: it also
carries `share/krc/sysroot`, so `<vm> dbg --load <source>` compiles the source
with the `krc` and `krld` beside it. `bin/` is build output and is not committed.

The root `kr_bin` target fills a collection during a normal default-preset build
(`cmake --build --preset windows-msvc-debug`). It copies each file in place, so a
build that runs while one of the collection's own executables is running fails
part-way through the copy: Windows locks a running executable's image, and a VM,
the debugger or the compiler is exactly the process a collection is used for.
`refresh-canonical-bins.ps1` / `.sh` is the safe form of the final refresh.

### Refresh

The refresh script configures and builds in a build directory it owns, with
`KR_BIN_COLLECT=OFF` so the build never writes the collection, stages the whole
set, verifies the built compiler's revision, and swaps the set in with a
backup/rollback. It builds only the canonical targets (the five executables and
the staged runtimes/sysroot), not the test suite.

```powershell
# Debug collection, the inner-loop collection (default)
pwsh -File scripts/refresh-canonical-bins.ps1

# Both collections at the current HEAD, stopping only the canonical executables
pwsh -File scripts/refresh-canonical-bins.ps1 -Configuration Debug,Release -StopRunning

# Release collection only (release packaging)
pwsh -File scripts/refresh-canonical-bins.ps1 -Configuration Release
```

```sh
# Linux / WSL: from a /mnt checkout this refreshes ~/mirrors/kr and re-executes there
sh scripts/refresh-canonical-bins.sh
sh scripts/refresh-canonical-bins.sh --configuration Debug,Release --stop-running
sh scripts/refresh-canonical-bins.sh --configuration Release
```

Defaults: the `windows-msvc-<configuration>` preset on Windows and
`linux-gcc-<configuration>` elsewhere, built under
`build/refresh-canonical/<preset>`. `-Preset` / `--preset` and `-BuildDir` /
`--build-dir` override them; `-SkipBuild` / `--skip-build` collects from an
existing build directory instead (the default one, or `-BuildDir` /
`--build-dir`, which limits the run to a single configuration).

### Lock handling

Before the swap the script checks whether any collection executable is held. On
Windows the check is a `FileShare.None` open plus a `Win32_Process` image-path
match; on Linux it is `/proc/<pid>/exe` plus an `ETXTBSY` write attempt.

- **Without `-StopRunning` / `--stop-running`** a locked collection is reported
  with the owning process name and PID and the run fails **before anything is
  replaced**. The lock is checked once before the build (so a long build is not
  started for nothing) and again before the swap.
- **With `-StopRunning`** only processes whose image is one of the five
  collection executables are stopped, after the build. A lock held by any other
  process is still reported and left alone. The script waits
  `-StopTimeoutSeconds` / `--stop-timeout` (default 10) for the executable to be
  released.

Stopping a running VM or debugger discards its unsaved session; that is why it is
an explicit switch.

### Revision stamp and `-Check`

Every refreshed collection carries `.revision`, a `key=value` file:

```text
# kr canonical collection - written by scripts/refresh-canonical-bins.ps1
format=1
revision=<40-character git revision>
configuration=Debug
version=0.2.0
platform=windows-x64
created=2026-12-05T07:32:35Z
krc=<sha256>
krld=<sha256>
kr32=<sha256>
kr216=<sha256>
kr232=<sha256>
sysroot=<sha256 of the sysroot manifest>
sysroot_files=74
```

The revision is what the built `krc` reports from its configure-time stamp; a
build directory configured at another revision fails the refresh instead of
being collected. The VMs do not print a revision, so their bytes are pinned by
the listed SHA-256. The sysroot hash is the SHA-256 of the sorted
`relative-path  sha256` manifest, so adding, removing or changing any staged file
fails `-Check`.

```powershell
pwsh -File scripts/refresh-canonical-bins.ps1 -Check
pwsh -File scripts/refresh-canonical-bins.ps1 -Check -Configuration Debug,Release
pwsh -File scripts/refresh-canonical-bins.ps1 -Check -Configuration Debug,Release -AllowStaleRevision
```

```sh
sh scripts/refresh-canonical-bins.sh --check
sh scripts/refresh-canonical-bins.sh --check --configuration Debug,Release
sh scripts/refresh-canonical-bins.sh --check --allow-stale-revision
```

`-Check` recomputes every executable hash and the sysroot manifest, checks the
stamp's configuration and format, and compares the stamp's revision with the
tree's HEAD (or `-Revision` / `--revision`). A collection whose stamp names an
older revision fails, because the canonical collection is the current tree's
toolchain root; `-AllowStaleRevision` reports that as a warning and verifies
integrity only. Exit code is 0 on success and 1 on any failure; the messages name
the file and the action (usually "run a refresh").

### Limits

- **Windows:** run from Developer PowerShell for VS 18 (`cmake` and `cl` on
  `PATH`). The build directory is `build/refresh-canonical/<preset>` unless
  overridden.
- **Linux/WSL:** like the gate, the script runs from the ext4 mirror when started
  from `/mnt/c` (it refreshes `~/mirrors/kr` and re-executes itself). `--in-place`
  opts out for a deliberate mount build or a check of a scratch collection.
  Refresh needs `cmake`, `git` and `sha256sum`.
- **Swap semantics:** a collection is replaced as a set with the previous set
  moved aside and restored on failure, so a failed refresh never leaves a mixed
  set on disk. It is not atomic against a reader that opens files during the
  swap window; the lock check exists to keep that window free of collection
  processes.
- A stamp from an interrupted refresh (`<collection>/.refresh-backup` present)
  is refused with its path named; inspect and remove it, then refresh again.
- Replacing a collection on a different volume than the repository may copy
  rather than rename; the rollback still applies but the window is longer.
- A process holding a collection file that is not running its executable
  (a debugger with the image open, an indexer) cannot be attributed on Windows;
  it is reported as unidentified and never stopped.

### Tests

```powershell
pwsh -File scripts/tests/test-refresh-canonical-bins.ps1
```

```sh
sh scripts/tests/test-refresh-canonical-bins.sh
```

Both build a fake build tree and a fake executable that reports a version and
can hold itself alive, then cover a fresh refresh, a tampered file, a stale
revision, a locked collection (no partial replacement, owner PID in the message)
and `-StopRunning`. The Windows test compiles with `cl`, so it needs Developer
PowerShell.
