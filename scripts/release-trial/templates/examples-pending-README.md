# Pending examples

These candidate sources are staged for the trial but are not yet declared
portable. See `../README.md` for the blocking difference for each. Target-
specific originals remain under `../kr32` and `../kr232`.

Promoted at the Batch 2 restage: `binarytree.c`, `strings.c`, `containers.cpp`,
`virtual.cpp`, `blackjack.cpp`, `tictactoe.cpp`, and `startrek.cpp` (with the
short `com 1 she 100 xxx` transcript; the long 13-command transcript remains the
display-page limit recorded as G-234). Those files now live flat under
`../` and were removed here and from the target directories.

Still pending:

- `cxx_tls.cpp` — KR232 profile lacks `long long` (kr32/kr216 pass 42).
- `matrix.cpp` — KR32 matrix intrinsics; target-specific.
- `libc-test.c` — uses the `_heapwalk`/`struct heap_info` allocator surface;
  KR32-targeted.
- `fileio.c` — requires a file-system root and specific files; a bare run exits 2
  on all three.
