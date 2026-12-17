# Examples promotion list (restage 2026-12-16)

Sources staged from the repository into the release-layout tree by
`scripts/release-trial/stage.ps1`. The flat set is the portable matrix; pending
candidates and target-specific sources stay in their directories. Portable and
pending originals are pruned from `examples/kr32` and `examples/kr232` (the
kr216 directory has no target-specific files left and is not created).

## Promoted to flat `examples/`

The original eleven:

| Source (repository) | Destination | Notes |
|---|---|---|
| `krc/examples/helloworld.cpp` | `examples/helloworld.cpp` | |
| `vm/kr32/examples/hello.cpp` | `examples/hello-class.cpp` | renamed so the C and C++ hello stems differ |
| `vm/kr32/examples/hello.c` | `examples/hello.c` | |
| `krc/examples/members.cpp` | `examples/members.cpp` | |
| `vm/kr232/examples/balanced-tree.cpp` | `examples/balanced-tree.cpp` | |
| `krc/examples/sleep-print.cpp` | `examples/sleep-print.cpp` | |
| `vm/kr32/examples/types.c` | `examples/types.c` | exit 0 on all three; at `426cce7` KR216 prints `%.2f`/`%.4f` literally (G-235), the working-tree G-235 fix prints `6.25`/`10.5625` |
| `vm/kr32/examples/floats.c` | `examples/floats.c` | exit 0 on all three; at `426cce7` KR216 prints `%f` literally (G-235), the working-tree G-235 fix prints `20`/`-20.142857` |
| `vm/kr32/examples/varargs.c` | `examples/varargs.c` | |
| `vm/kr32/examples/cxx_libc.cpp` | `examples/cxx_libc.cpp` | |
| `vm/kr216/examples/exceptions.cpp` | `examples/exceptions.cpp` | |

Promoted at this restage (Batch 2 fixes + G-234 short transcript):

| Source (repository) | Destination | Evidence on the staged tree (234dd12) |
|---|---|---|
| `vm/kr32/examples/binarytree.c` | `examples/binarytree.c` | exit 0 on all three; KR216 needed `strdup`/`strcat` |
| `vm/kr32/examples/strings.c` | `examples/strings.c` | exit 0 on all three; KR216 needed the string surface |
| `vm/kr216/examples/containers.cpp` | `examples/containers.cpp` | exit 42 on all three; `kr216 ready: 4 values, last=9`; KR32 `Invoke` layout fix |
| `vm/kr216/examples/virtual.cpp` | `examples/virtual.cpp` | exit 42 on all three; `area_x100=625`; KR232 F0 f64 indirect-return fix |
| `krc/examples/blackjack.cpp` | `examples/blackjack.cpp` | exit 0 and transcript regex true on all three |
| `krc/examples/tictactoe.cpp` | `examples/tictactoe.cpp` | exit 0 and transcript regex true on all three |
| `krc/examples/startrek.cpp` | `examples/startrek.cpp` | exit 0 and short-transcript regex true on all three (`com 1 she 100 xxx`); long 13-command transcript is the KR216/KR232 page limit (G-234) |

## Still pending (`examples/pending/`)

| Source (repository) | Destination | Blocking difference |
|---|---|---|
| `vm/kr32/examples/cxx_tls.cpp` | `examples/pending/cxx_tls.cpp` | KR232 profile lacks `long long` |
| `vm/kr32/examples/matrix.cpp` | `examples/pending/matrix.cpp` | KR32 matrix intrinsics |
| `vm/kr32/examples/libc-test.c` | `examples/pending/libc-test.c` | KR32 `_heapwalk`/`struct heap_info` |
| `vm/kr32/examples/fileio.c` | `examples/pending/fileio.c` | needs a file-system root and files |

## Target-specific directories

- `examples/kr32/`: `krc-test-compiler.c`, `KRlibcpp.cpp`, `KRlibcpp.krc.cpp`,
  `ttt.c` (all from `krc/examples/`), plus `README-krc.md` (the repository
  `krc/examples/README.md`). `hello.cpp` is a duplicate of `hello-class.cpp` and
  is pruned.
- `examples/kr232/`: the `vm/kr232/examples/` files that are not portable or
  pending (`counter.c`, `display-resize-test.cpp`, `formtest.cpp`, `letters.c`,
  `mandelbrot.cpp`, `README.md`, `squares.c`, `throwtest.cpp`) plus
  `startrek.kr232.c` from `krc/examples/`.
- `examples/kr216/`: not created; its three examples are promoted and the stale
  `build.sh` is not staged (the recipes in `examples/README.md` replace it).

## Not staged

- `examples/build/` (generated objects/images/logs) — never shipped.
- `vm/kr216/examples/build.sh` — old-layout recipe; not staged.
- CTest input fixtures under `vm/*/examples/*.txt` (for example a
  `startrek_kr216.txt` short transcript) — not staged; the portable sessions are
  documented in `examples/README.md` and the matrix writes its own inputs under
  `examples/build/`.
- `krc/examples/hello.cpp` duplicate in `vm/kr32/examples/` — pruned from
  `examples/kr32/` (the flat `hello-class.cpp` is the canonical copy).
