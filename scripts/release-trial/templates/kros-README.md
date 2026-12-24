# kros — OS, kernel and BIOS sources

`kros/<target>/` holds the guest OS/kernel/BIOS sources for that target and an
`images/` directory for images built from them. Kernel/BIOS images should carry
debug information with paths under `kros/<target>/...`, so the debugger resolves
them from the release root.

## Status in the trial

| Directory | Contents | Debug |
|---|---|---|
| `kr32/` | complete KR32OS source tree (`bios/`, `boot/`, `kernel/`, `libc/`, `user/`, `tools/`) + built images | `kernel.kr32` has 12 KDBG sources under `kros/kr32/...`; all resolve. BIOS is assembly with no KDBG. The in-VM debugger's OS loader is retired and the kr32 catalog deliberately has no boot group (G-263(b)), so these images have no supported host loader. |
| `kr232/` | minimal test kernel (`kernel/kernel.s`) and `images/kernel.kr232`; no BIOS or full OS yet | `kernel.kr232` has KDBG source `kros/kr232/kernel/kernel.s`, resolved live in `kr232 dbg`. |
| `kr216/` | placeholder only; no kernel or BIOS source, and deliberately no boot group (no kernel/privilege split, G-263(c)) | — |
| future | add `<arch>/` with the same conventions; do not create empty architecture directories | — |

## Adding a target

Use the status table in this README and follow the existing shapes:

```text
kros/<target>/
  README.md
  kernel/        # kernel sources
  bios/          # if the machine has a BIOS/boot ROM
  boot/ libc/ user/ tools/   # optional, as the OS needs
  images/        # built images + maps/symbols; sources stay outside images/
```

Keep built images separate from sources so source trees are reviewable and image
outputs can be regenerated.

## Trial notes

- `kros/kr32` was copied from `vm/kr32/kr32os`; its staged `build.ps1` was
  adjusted for the `kr` root, the new include path (`runtime/kr32/include`) and
  `images/` output. The canonical build scripts need the same layout support.
- KR32OS kernel image source paths were verified by `krc --dump-symbols` and by
  file existence under the trial root; live stepping of that image needs an OS
  loader in the debugger (the former `dbg os` path is retired).
- `kros/kr232/kernel/kernel.s` is the existing minimal test kernel, not a full
  KR232 OS; full OS/BIOS support remains future work.
