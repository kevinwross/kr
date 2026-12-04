# Code-size measurement

`scripts/measure-code-size.py` measures compiler code size on the audit source
set and checks the result against the recorded baseline
`scripts/code-size-baselines.tsv`. It replaces the ad-hoc per-task measurement
scripts so a change's instruction and text-byte deltas are comparable across
the kr216, kr32 and kr232 back ends and across time.

## What it measures

The four sources are the representative set the codegen audits and the
implementation tracker use:

| Source | |
|---|---|
| `krc/targets/kr232/runtime/display.c` | plain C runtime code |
| `vm/kr232/examples/formtest.cpp` | C++ with aggregate and virtual-call shapes |
| `vm/kr232/examples/balanced-tree.cpp` | C++ with inheritance, exceptions-adjacent shapes and many functions |
| `krc/tests/fixtures/c/exception_cleanup.cpp` | C++ exception cleanup |

Each source is compiled for each target at `-O2` (the level the audits measure;
`--opt` changes it) and the script records, per `(target, source, opt)`:

| Metric | Source | Definition |
|---|---|---|
| `instructions` | `krc -S` assembly | lines that are an instruction: not blank, not a directive, not a label, not a comment |
| `text_bytes` | `krc -c` KRO object | sum of `.text` section payload sizes from the object's section table |

The listing (`krc -c -l`) is not used: the kr232 listing interleaves debug
directives with the code rows, while the KRO text sections are the byte-accurate
value the linker consumes. The assembly count and the text-section sum agree
with the listing for kr216 and kr32, where the listing is clean.

## Commands

Measure and check against the baseline (exit 0 matches, 1 drifts, 2 tool or
baseline error):

```powershell
python scripts/measure-code-size.py
```

`--krc` and `--sysroot` default to the tree: `bin/debug/krc.exe` (or
`bin/krc.exe`/`bin/krc`) and `krc/sysroot`. A build's staged sysroot works too:

```powershell
python scripts/measure-code-size.py --krc build/windows-msvc-debug/krc/host/bin/Debug/krc.exe `
    --sysroot build/windows-msvc-debug/krc/stage/sysroot
```

Rewrite the baseline after a reviewed, intentional change:

```powershell
python scripts/measure-code-size.py --update
git diff scripts/code-size-baselines.tsv
```

The baseline is the single home for the recorded numbers; do not copy them
into prose. A change that shifts a row is a code-size change and belongs in the
same commit as the baseline update.

## Limits

- The numbers are static compile-time code size on one representative set, not
  linked-image size and not the whole corpus or the runtime library.
- Instruction count is the assembly-line count, so one pseudo-instruction that
  the assembler expands to several encoded instructions counts once; the
  `text_bytes` metric carries the encoded size for that case.
- Baselines are compiler-revision specific. Regenerating the fixtures or
  changing an optimisation pass intentionally moves rows; that is the signal,
  not a failure of the check.
