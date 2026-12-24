# Runtime sources

Guest-side runtime/CRT sources for each target. Compiled runtime objects live in
`share/krc/sysroot`, because that is the prefix layout `krc` reads.

```text
runtime/
  common/runtime/memory.inc     shared SYS 61 memory-request block
  kr32/                         libc.c, display.c + crt0.s, fileio.s, eh.s, display_call.s
                                include/kr32/  guest ABI headers used by KR32OS
  kr216/                        libc.c, display.c, printf_standard.c, printf_minimal.c,
                                printf_internal.h + crt0.s, syscalls.s, eh.s
  kr232/                        libc.c, libc_full.c, libc_user.c, fileio_full.s,
                                syscall.s, syscall6.s, crt0*.s, eh.s, display/gfx/fb/input/cons
                                include/kr232/  guest ABI headers
  build.ps1                     rebuilds the prebuilt objects below from these sources
```

## Relationship to the sysroot

This tree ships two build paths over the same runtime sources. Both are
supported; the difference is who compiles what.

| Target | Prebuilt objects (example/manual recipes) | Sources kept in the sysroot for the toolchain |
|---|---|---|
| kr32 | `share/krc/sysroot/kr32/lib/libkrcrt.kro`, `display.kro` | `crt0.s`, `fileio.s`, `eh.s`, `display_call.s` (assembled at link) |
| kr216 | `share/krc/sysroot/kr216/lib/prebuilt/*.kro` (`crt0`, `syscalls`, `eh`, `libc`, `display`, `printf_standard`) | `share/krc/sysroot/kr216/lib/{crt0.s,syscalls.s,eh.s,libc.c,display.c,printf_standard.c,printf_minimal.c,printf_internal.h}` |
| kr232 | narrow+far packages directly in `share/krc/sysroot/kr232/lib`; full-runtime objects in `share/krc/sysroot/kr232/lib/debug-runtime/prebuilt/*.kro` | `share/krc/sysroot/kr232/lib/debug-runtime/{libc_full.c,fileio_full.s,eh.s}` and the far packages |

**Contract (decided for this release):**

1. **`runtime/` is the canonical source copy.** `runtime/build.ps1` rebuilds the
   prebuilt objects in `share/krc/sysroot` from these sources, with
   `--source-root=<release root>`, so their KDBG records name `runtime/<target>/...`
   and resolve from the release root. The prebuilt objects are what the example
   recipes in `examples/README.md` link.
2. **The generic toolchain compiles the sysroot source copies.** The debugger's
   host build chain and project builder compile kr216 runtime sources from
   `share/krc/sysroot/kr216/lib` and kr232's full runtime from
   `share/krc/sysroot/kr232/lib/debug-runtime`; kr32 links its prebuilt
   `libkrcrt.kro`/`display.kro` and assembles the `.s` stubs. Their images record
   `share/krc/sysroot/<target>/lib/...` (the link's `--source-root` remaps the
   sysroot sources, which exist in the release tree), while user sources record
   their release-relative path. That path is verified by building a kr216 image
   from the staged sysroot sources and reading its KDBG records with
   `krc --dump-symbols`.
3. **Prebuilt objects are an acceleration, not a replacement source of truth.**
   This release does not change the toolchain to consume the prebuilt objects;
   if a runtime source changes, rebuild with `runtime/build.ps1` and the
   toolchain's source compile picks up the same change from the sysroot. The two
   paths are checked independently: the example matrix exercises the prebuilt
   path and the toolchain's own rows exercise the source path.

KR32 `getchar` reads the DISPLAY line editor, so `libkrcrt.kro` references
`display_read_line`; link `display.kro` and `display_call.s` with it. The KR32
recipes and the `LinkRuntime`/`krc image` paths include them.

## Rebuild recipe

```powershell
.\runtime\build.ps1
```

The rebuild compiles the runtime sources with `--source-root=<release root>`;
the trial verified the resulting objects and their `runtime/...` debug paths.
It is a Windows PowerShell recipe; the repository's CMake build performs the
same steps on both hosts, and a `build.sh` equivalent is still a follow-up for
the Linux release.

## Layout notes

1. Runtime sources include `../../common/runtime/memory.inc`. Under
   `runtime/<target>/` the shared file is `../common/runtime/memory.inc`; the
   staged copies are rewritten to that spelling. The canonical repository keeps
   the deeper path (`krc/targets/<target>/runtime` → `krc/targets/common/runtime`),
   so a canonical move would update the four source files.
2. `runtime/build.ps1` expects `bin/krc.exe`, `share/krc/sysroot` and
   `runtime/<target>/` under one release root, which is the layout this tree
   stages.
3. Prebuilt objects never ship in the repository or the CMake install prefix;
   the staged tree creates them from `runtime/` after copying the install. That
   keeps one source of truth for the runtime and lets `runtime/build.ps1` own the
   prebuilt bytes.
