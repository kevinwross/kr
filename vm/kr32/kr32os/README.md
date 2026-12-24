# KR32OS

KR32OS is a small operating system for the KR32 virtual machine.

## Scope

- All sources in this directory target the KR32 ISA and KR32 toolchain.
- Host compilers (MSVC, GCC, Clang) must not compile or include these sources.
- The root CMake build does not compile these sources or embed the images.
  `kr32` has no OS/BIOS loader, no debugger OS mode, and its target catalog has
  no `section: "boot"` group. By owner decision, OS/BIOS loading is retired
  (G-263(b)): these files remain in-tree as unbuilt source for independent OS
  work, not as a host feature waiting to be wired. The build scripts below are
  retained for that independent work.

## Status

M0-M4 boot path is implemented inside these guest sources: BIOS boot and paging,
serial shell, exception reporting, timer IRQ, initrd loading, process table,
and a first user-mode init process. This does not make the images loadable by
the current host: `kr32` and the project builder have no OS/BIOS loader path,
and a kr32 project has no Boot card because its catalog declares no boot group.
Remaining M4 infrastructure work is listed in
[kr32os-impl.md](kr32os-impl.md). Architecture is recorded in
[DESIGN.md](DESIGN.md).

## Build

Windows:

```text
powershell -ExecutionPolicy Bypass -File kr32os/build.ps1
```

WSL/Linux:

```text
bash kr32os/build.sh
```

Both scripts compile with the installed krc toolchain: pass `-Krc <path>`, or set
`KRC`. They are standalone now; the root configure does not invoke them. Kernel and user C sources
are compiled with the compiler default (`-O2`); set `KR32OS_OPT` (or pass `-Opt` to
`build.ps1`) to choose a different optimization level, for example
`-Opt "-O0"` on PowerShell or `KR32OS_OPT=-O0` on Linux.

Run by hand, Windows writes to `kr32os/build/windows` and WSL/Linux to
`kr32os/build/linux`. Keeping them separate prevents a Linux test build from
overwriting Windows `.kr32` files and their Windows debug source paths. Both scripts also accept `KR32OS_BUILD_DIR`;
`build.ps1` additionally accepts `-Out <dir>`.

The build emits:

- `bios.bin` / `kernel.bin` — flat images loaded at `0xFFFF_0000` and
  `0x0002_0000`;
- `bios.kr32` / `kernel.kr32` — container images with debug information;
- `bios.sym` / `kernel.sym` — symbol sidecars for the flat images (the retired
  `kr32 gui --os` once read them when it loaded a raw `.bin` pair; the current
  host has no loader).

## Running the OS

The `kr32` executable does not boot OS or BIOS images. There is no loader and no
catalog boot group for kr32; by owner decision (G-263(b)) OS/BIOS loading stays
retired and no host loader work is planned. The images built above are for
independent OS development and have no supported host execution path. The guest
sources remain independent of the host CLI and project builder.
