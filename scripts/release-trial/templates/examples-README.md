# Examples — trial portability matrix

Files directly in `examples/` are **portable**: they compile and run on kr32,
kr216 and kr232 with the expected exit status. `examples/kr32/` and
`examples/kr232/` keep target-specific sources; `examples/pending/` holds
candidates that are not yet portable. `examples/build/` is generated output
and is not shipped.

Build outputs go to `examples/build/<target>/`.

Expected statuses: `hello-class.cpp` returns 42 (`point.sum()`),
`exceptions.cpp` returns 42 (the caught-exception path), `containers.cpp`
returns 42 (`kr216 ready: 4 values, last=9`) and `virtual.cpp` returns 42
(`area_x100=625`). Every other portable example returns 0.

## Portable set (trial)

Each was built from this staged tree with `--source-root=<root>` and run on the
three staged VMs (`--display null`). Output channels differ by target: kr32
writes stdio to stdout; kr216 and kr232 write it to the DISPLAY grid.

| Example | kr32 | kr216 | kr232 | Notes |
|---|---|---|---|---|
| `helloworld.cpp` | exit 0 | exit 0 | exit 0 | basic printf |
| `hello-class.cpp` | exit 42 | exit 42 | exit 42 | intentional `point.sum()` result (renamed from `hello.cpp` to keep output stems unique) |
| `hello.c` | exit 0 | exit 0 | exit 0 | C hello |
| `members.cpp` | exit 0 | exit 0 | exit 0 | C++ classes, inheritance, malloc |
| `balanced-tree.cpp` | exit 0 | exit 0 | exit 0 | C++ virtual calls, recursion, malloc |
| `sleep-print.cpp` | exit 0 | exit 0 | exit 0 | 11 SYS 64 sleeps, ~5.5 s wall |
| `types.c` | exit 0 | exit 0 | exit 0 | integer/type coverage |
| `floats.c` | exit 0 | exit 0 | exit 0 | floating point/printf |
| `varargs.c` | exit 0 | exit 0 | exit 0 | varargs/printf |
| `cxx_libc.cpp` | exit 0 | exit 0 | exit 0 | C++ against the C runtime |
| `exceptions.cpp` | exit 42 | exit 42 | exit 42 | expected caught-exception code |
| `binarytree.c` | exit 0 | exit 0 | exit 0 | AVL tree; KR216 needed `strdup`/`strcat` (Batch 2) |
| `strings.c` | exit 0 | exit 0 | exit 0 | string functions; KR216 needed the wider string surface (Batch 2) |
| `containers.cpp` | exit 42 | exit 42 | exit 42 | `std::string`/`std::vector`; KR32 needed the outgoing-argument `Invoke` fix (Batch 2) |
| `virtual.cpp` | exit 42 | exit 42 | exit 42 | virtual call returning f64; KR232 needed the F0 f64 indirect-return fix (Batch 2) |
| `blackjack.cpp` | exit 0 | exit 0 | exit 0 | interactive game; KR216 needed printf flags/width/precision (Batch 2) |
| `tictactoe.cpp` | exit 0 | exit 0 | exit 0 | interactive game; KR216 needed printf flags/width/precision (Batch 2) |
| `startrek.cpp` | exit 0 | exit 0 | exit 0 | interactive game; use the short transcript below on the default 30-row page |

### Games and input

The three games read commands one byte at a time through the DISPLAY line
editor and ignore spaces and newlines. They run from `--display-input` or
`--display-inputfile`; end of input exits cleanly. Each game seeds `rand()` with
a constant, so a scripted session is reproducible.

- `tictactoe.cpp`: `1 9 7 2 n`
- `blackjack.cpp`: `n d q`
- `startrek.cpp` short transcript: `com 1 she 100 xxx`

On KR216 and KR232, `startrek`'s full 13-command transcript (`srs lrs com 1 com 0
she 100 nav 3 1 dam xxx`) scrolls past the default 30-row page: the runtime and
`%-22s` formatting are fixed, but the transcript's `Status report` / `Shields now
at 100` lines are no longer on the page, so the shared long-transcript regex
cannot pass. The short transcript above fits the page and matches the same
elements (`Klingons remaining 20`, `Status report`, `Shields now at 100`, `You
have resigned`); it is the portable check. G-234 records the display-page limit.
KR32 writes the game's text to stdout, so the long transcript still passes there.

## Pending candidates

| Example | Blocking difference |
|---|---|
| `cxx_tls.cpp` | Uses `long long`; kr232's profile does not support it. kr32/kr216 pass (42). |
| `matrix.cpp` | Uses KR32 matrix intrinsics (`<kr32/matrix.hpp>`); target-specific. |
| `libc-test.c` | Uses the `_heapwalk`/`struct heap_info` allocator surface; KR32-targeted. |
| `fileio.c` | Requires a file-system root and specific files; a bare run exits 2 on all three. Not a self-contained portable example. |

`startrek` was promoted with the short transcript; see the games note above and
G-234 for the long-transcript page limit.

## Target-specific examples

- `kr32/`: compiler probes and tooling (`krc-test-compiler.c`, `KRlibcpp.cpp`,
  `KRlibcpp.krc.cpp`), the key-driven display `ttt.c`, and the repository README
  for those programs (`README-krc.md`).
- `kr232/`: `counter.c`, `display-resize-test.cpp`, `formtest.cpp`, `letters.c`,
  `mandelbrot.cpp`, `squares.c`, `throwtest.cpp`, `startrek.kr232.c`.

Portable and pending originals are not duplicated in the target directories.

## Build recipes

Let `$root = (Get-Location).Path`; outputs go under `examples/build/<target>/`.
The recipes link the prebuilt runtime objects that `..\runtime\build.ps1`
rebuilds from `..\runtime\` sources into `share\krc\sysroot`; run it once after
staging, or after a runtime source change, before linking examples. The kr216
and kr232 recipes can use the staged `prebuilt/` objects; the generic toolchain
build chain compiles the same runtime sources from the sysroot instead (see
`..\runtime\README.md` for the contract).

```powershell
# KR32
.\bin\krc.exe -c --target=kr32 --source-root=$root --sysroot="$root\share\krc\sysroot" examples\hello.c -o examples\build\kr32\hello.kro
.\bin\krld.exe examples\build\kr32\hello.kro share\krc\sysroot\kr32\lib\libkrcrt.kro share\krc\sysroot\kr32\lib\display.kro share\krc\sysroot\kr32\lib\display_call.s runtime\kr32\crt0.s runtime\kr32\fileio.s runtime\kr32\eh.s -o examples\build\kr32\hello.kr32
.\bin\kr32.exe vm examples\build\kr32\hello.kr32 --display null

# KR216
.\bin\krc.exe -c --target=kr216 --source-root=$root --sysroot="$root\share\krc\sysroot" examples\hello.c -o examples\build\kr216\hello.kro
.\bin\krld.exe --gc-sections share\krc\sysroot\kr216\lib\prebuilt\crt0.kro share\krc\sysroot\kr216\lib\prebuilt\syscalls.kro share\krc\sysroot\kr216\lib\prebuilt\eh.kro share\krc\sysroot\kr216\lib\prebuilt\libc.kro share\krc\sysroot\kr216\lib\prebuilt\display.kro share\krc\sysroot\kr216\lib\prebuilt\printf_standard.kro examples\build\kr216\hello.kro -o examples\build\kr216\hello.kr216
.\bin\kr216.exe vm examples\build\kr216\hello.kr216 --display null

# KR232 (full-runtime prebuilt objects + far packages)
$pre = "$root\share\krc\sysroot\kr232\lib\debug-runtime\prebuilt"
$far = Get-ChildItem "$root\share\krc\sysroot\kr232\lib\debug-runtime\far\*.kro" | ForEach-Object FullName
.\bin\krc.exe -c --target=kr232 --far-calls --source-root=$root --sysroot="$root\share\krc\sysroot" -I "$root\share\krc\sysroot\kr232\include" examples\hello.c -o examples\build\kr232\hello.o
.\bin\krld.exe --entry=_start examples\build\kr232\hello.o "$pre\crt0.kro" "$pre\libc_full.kro" "$pre\fileio_full.kro" "$pre\eh.kro" $far --gc-sections -o examples\build\kr232\hello.kr232
.\bin\kr232.exe vm examples\build\kr232\hello.kr232 --display null
```

A game build is the same recipe with `examples\<game>.cpp`; the input is one
command per line, passed inline as a PowerShell string (or kept in a file for
`--display-inputfile`):

```powershell
.\bin\kr216.exe vm examples\build\kr216\startrek.kr216 --display null `
  --display-input "com`n1`nshe`n100`nxxx`n" --dump display
```

Passing `--source-root=$root` (the release root) makes the image record
`examples/...`, `runtime/...` and `share/krc/sysroot/...` paths, which the
debugger resolves from the prefix root.
