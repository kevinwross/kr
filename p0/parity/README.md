# Compiler parity harness — provenance and golden table

P1 artifact: the compiler-only half of the parity oracle (`migration.md` §7.3).

## What it proves

`scripts/parity.ps1` runs a curated corpus of 12 source fixtures × 3 runnable targets
(`kr32`, `kr216`, `kr232`) × 2 optimisation levels (`-O1`, `-O2`) × 3 deterministic outputs
(assembly text with `-S`, KRO object with `-c`, IR dump with `--dump-ir`) = **216 cases**.
For each case it records the exit code and the SHA-256 of the produced output.

`-Record` captures the table from a reference compiler; `-Verify` runs the tree's build and
fails on any byte or exit-code difference.

## The reference

| | |
|---|---|
| Compiler | `C:\Users\kevin\repos\build\family-prefix\bin\krc.exe` — installed by the pre-split family gate from `krcompiler 33d0f35` (the frozen HEAD) |
| Sysroot | `C:\Users\kevin\repos\krcompiler\build\windows-msvc-debug\stage\sysroot` — the path baked into that installed binary; ADR 0020's fail-closed policy needs it mapped |
| Recorded | 2026-12-02 |
| Table | [`compiler-goldens.tsv`](compiler-goldens.tsv), one row per case |

Both sides are invoked with `--source-root=<repo>` and `--root-map=<sysroot>=sysroot`, so
the recorded debug paths are tree-relative and the two compilers' different absolute
sysroots record the same token. Without the maps the reference refuses the sysroot path
(the recorded-path policy is fail-closed), which is why the harness passes one per
compiler.

## Result

`scripts/parity.ps1 -Verify`: **216/216 byte-identical**. The kr16 removal, the `krcm`
split and the top-level scaffold did not change a single compiler output byte for the
surviving targets.

## Scope

This is the skeleton, not the whole oracle: images, diagnostics, listings and the VM-side
outputs arrive with P2–P4. Expanding the corpus is a matter of adding fixtures to the
list in `scripts/parity.ps1` and re-recording.
