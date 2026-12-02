# KR32OS

KR32OS is a small operating system for the KR32 virtual machine.

## Scope

- All sources in this directory target the KR32 ISA and KR32 toolchain.
- Host compilers (MSVC, GCC, Clang) must not compile or include these sources.
- The root CMake build does not compile these sources either: it runs the build
  script below to generate the embedded BIOS and kernel images.

## Status

M0-M4 boot path is implemented: BIOS boot and paging, serial shell, exception
reporting, timer IRQ, initrd loading, process table, and a first user-mode init
process. Remaining M4 infrastructure work is listed in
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
`KRC`; the root configure passes the krc it resolved. Kernel and user C sources
are compiled with the compiler default (`-O2`); set `KR32OS_OPT` (or pass `-Opt` to
`build.ps1`) to choose a different optimization level, for example
`-Opt "-O0"` on PowerShell or `KR32OS_OPT=-O0` on Linux.

Run by hand, Windows writes to `kr32os/build/windows` and WSL/Linux to
`kr32os/build/linux`. Keeping them separate prevents a Linux test build from
overwriting Windows `.kr32` files and their Windows debug source paths. The root
CMake build instead passes its own output directory
(`build/<preset>/os-images`). Both scripts also accept `KR32OS_BUILD_DIR`;
`build.ps1` additionally accepts `-Out <dir>`.

The build emits:

- `bios.bin` / `kernel.bin` — flat images loaded at `0xFFFF_0000` and
  `0x0002_0000`;
- `bios.kr32` / `kernel.kr32` — container images with debug information;
- `bios.sym` / `kernel.sym` — symbol sidecars for the flat images, read by
  `kr32 gui --os` when it loads a raw `.bin` pair.

## Source debugging

`gui --os` loads source records from either form. With `.kr32` containers it
merges their `.debug_info`; with a raw `.bin` pair it loads the sibling `.sym`
sidecar and checks it against the image's CRC. Both show `kr32os/kernel/*.c`
and the assembly entry sources.

```text
kr32 gui --os build/windows-msvc/os-images/kernel.kr32 --bios build/windows-msvc/os-images/bios.kr32
```

A raw pair without a sidecar boots but has no source records, so the debugger
shows disassembly only:

```text
kr32 os kr32os/build/windows/kernel.bin --bios kr32os/build/windows/bios.bin
```

The containers are accepted by `os` as well:

```text
kr32 os kr32os/build/windows/kernel.kr32 --bios kr32os/build/windows/bios.kr32
```

For a scripted session:

```text
kr32 os kr32os/build/windows/kernel.bin --bios kr32os/build/windows/bios.bin \
    --serial-input "ls
run init
exit
"
```

## Layout

```text
kr32os/
  bios/       reset vector, ROM bootstrap, page tables, firmware stubs
  boot/       kernel entry and BIOS handoff
  kernel/     traps, memory, console, syscalls
  libc/       OS-specific crt0 and syscall wrappers
  user/       shell and test programs
  include/    shared KR32OS headers
  build/      host-side build scripts and generated artifacts (ignored)
```
