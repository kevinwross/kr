# krc and krld user manual

This manual is for programmers who write C or C++ that runs on a KR-family
virtual machine. It covers two host programs:

- **`krc`** — the compiler driver. It preprocesses, parses, checks, lowers, and
  emits target assembly or a relocatable object. It can also link, through the
  `krc image` command.
- **`krld`** — the linker. It combines relocatable objects, assembly sources, and
  archives into the image a VM loads and runs.

The tools are host programs; KR32, KR216, and KR232 are output targets.
This manual describes the command line of `krc 0.2.0` and `krld 0.2.0`. Run
`krc --version` and `krld --version` to see the version and build of the copy you
are using.

Contents:

1. [The build model](#1-the-build-model)
2. [Before the first build](#2-before-the-first-build)
3. [Hello, world for KR32](#3-hello-world-for-kr32)
4. [Choosing a target](#4-choosing-a-target)
5. [KR32](#5-kr32)
6. [KR16 (removed)](#6-kr16-removed)
7. [KR232](#7-kr232)
8. [KR216](#8-kr216)
9. [KR64](#9-kr64)
10. [C++](#10-c)
11. [Command reference](#11-command-reference)
12. [Files, names, and output](#12-files-names-and-output)
13. [Diagnostics and troubleshooting](#13-diagnostics-and-troubleshooting)
14. [What the tools do not provide](#14-what-the-tools-do-not-provide)
15. [Where the detail lives](#15-where-the-detail-lives)

## 1. The build model

A program is built in two steps, exactly as with a conventional toolchain:

```
source.c ──krc -c──> source.<target>.kro ──krld──> program.kr32
   │                                                 ▲
   └──────────── krc -S ──> source.<target>.s ───────┘
      (assembly; krld assembles it during the link)
```

- `krc -c` writes a **KRO object**: relocatable code, data, symbols, and debug
  information. It does not resolve external symbols.
- `krld` places sections at their final addresses, applies relocations, resolves
  the entry symbol, and writes the **image** the VM loads.
- `krld` also accepts `.s` assembly sources and assembles them itself. That is
  how the startup file joins the link without a separate assembler program.
- `krc image` performs the same link as `krld`, from the same linker code, with
  target-aware output naming, an optional listing, archives, and `--gc-sections`.
  It exists so a build with a single driver can link without a second executable;
  `krld` is the standalone linker and the command this manual uses.

There is no separate assembler binary and no host linker involvement. Object
and image formats are specified in [object.md](object.md); the symbol and debug
payload is specified in [symbols.md](symbols.md).

## 2. Before the first build

### The tools

The tools are host programs built by CMake. Their build output, for a multi-config
generator, is:

```
build\<preset>\host\bin\<Debug|Release>\krc.exe
build\<preset>\host\bin\<Debug|Release>\krld.exe
```

A single-config generator (Ninja on Linux) puts them in `build/<preset>/host/bin/`.
Building the toolchain itself is covered in [../README.md](../README.md); this
manual begins with the tools already built or installed.

The examples below define the paths once, for a Windows Debug build. Substitute
the preset and configuration you built, and drop `.exe` on Linux:

```powershell
$build = "build\windows-msvc-debug"
$krc   = "$build\host\bin\Debug\krc.exe"
$krld  = "$build\host\bin\Debug\krld.exe"
$stage = "$build\stage\sysroot"
```

The runtime paths in the examples (`$rt = "targets\..."`) are relative to the
repository root, so run the commands from there or point `$rt` at the checkout.
The source file (`hello.c`) lives in the directory you are working in.

An installed prefix has a different layout:

```
<prefix>\bin\krc.exe
<prefix>\bin\krld.exe
<prefix>\share\krc\sysroot\        headers, generated bits, and staged runtime
```

`krc` compiled into a build tree knows its staged sysroot by absolute path, so
the examples below need no `--sysroot`. Without `--sysroot`, `krc` first checks
the layouts beside the executable — `<exe-dir>/../share/krc/sysroot`,
`<exe-dir>/../sysroot`, then `<exe-dir>/sysroot`, taking the first that has an
`include/` directory — and only then falls back to the configure-recorded build
stage. An installed prefix (`<prefix>/bin/krc`) therefore finds its own
`share/krc/sysroot` automatically. The repository's Release collection at
`bin/` keeps its sysroot at `bin/share/krc/sysroot`, which is not one of those
relative candidates (`bin/..` is the repository root), so pass it explicitly:

```powershell
& $krc --sysroot C:\krc\bin\share\krc\sysroot -c hello.c
```

### The sysroot

The sysroot supplies the target headers and the prebuilt runtime:

| Path under the sysroot | Contents |
|---|---|
| `include/` | Target-independent C and C++ headers: `stdio.h`, `stdlib.h`, `string.h`, `<vector>`, `<string>`, and the rest of the shipped subset |
| `<target>/include/` | Per-target headers, including the generated `bits/types.h`, `bits/stdint.h`, and `bits/float.h` |
| `kr32/lib/`, `kr232/lib/` | Staged runtime objects and startup assembly |

Include search order is: the directory of the including file (for `"..."` only),
then each `-I` directory in command-line order, then the sysroot's `include/`,
then the sysroot's `<target>/include/`. `--sysroot` replaces the whole sysroot;
with a wrong path, an `#include <stdio.h>` fails with `header not found`.

### The runtime

No runtime is linked implicitly by `krld`, or by `krc -c` for KR32, KR216, and
KR232. A program that calls `printf`, `malloc`, or a host service needs the
matching objects on the link line or `krld` reports the symbol as undefined. The

| Target | Startup | C library | Host services | Exception runtime |
|---|---|---|---|---|
| KR32 | `targets/kr32/runtime/crt0.s` | `stage/sysroot/kr32/lib/libkrcrt.kro` | `targets/kr32/runtime/fileio.s`; `display.kro` and `display_call.s` (the SYS 60 common display) in `stage/sysroot/kr32/lib` | `targets/kr32/runtime/eh.s` |
| KR232 | `targets/kr232/runtime/crt0.s` | built from `targets/kr232/runtime/libc.c` or `libc_full.c` | `targets/kr232/runtime/fileio_full.s` for the full library | `targets/kr232/runtime/eh.s` |
| KR216 | `targets/kr216/runtime/crt0.s` | built from `targets/kr216/runtime/libc.c` plus the catalog-selected `runtime/printf_standard.c` (default) or `runtime/printf_minimal.c` | `targets/kr216/runtime/syscalls.s` and `targets/kr216/runtime/display.c` (the SYS 5 text display) | `targets/kr216/runtime/eh.s` |

On KR32, `display.kro` is compiled from `targets/kr32/runtime/display.c` and
`display_call.s` is its trampoline; `cmake/LinkRuntime.cmake` adds both to every
runtime link, so a program that calls the `<krc/display.h>` API links against the
staged runtime. The binding is `../vm/kr32/docs/display-abi.md`.

On KR232 the exception runtime is linked only by a program that throws.
`fileio_full.s` defines `_Unwind_Resume` and `__krc_current_exception` weakly, so
a program that never throws resolves them from the full library and needs no
`eh.s`; a throwing program adds `targets/kr232/runtime/eh.s`, whose strong
definitions replace the stubs and which supplies `__cxa_throw`. A throwing
program linked without `eh.s` fails with
`krld: undefined symbol '__cxa_throw'`.

`crt0.s` defines `_start`, which is the linker's default entry symbol. The
startup calls `main` and passes the returned status to the VM's exit service.
`main` therefore has the usual `int main(void)` shape, and the value it returns
becomes the program's exit status on every target.

### Guest API: millisecond sleep

`<stdlib.h>` declares one krc extension beyond the C standard:

```c
void sleep(unsigned long milliseconds);
```

It releases the calling guest for that many milliseconds on the host and
returns once the time has passed; `0` returns immediately. The unit is
milliseconds and the name is not POSIX's: POSIX `sleep(unsigned int)` counts
seconds and belongs to `<unistd.h>`, which this sysroot does not provide. The
declaration's comment carries the same contract.

The host blocks on the operating system's sleep — `Sleep` on Windows,
`nanosleep` on Unix — so the guest retires no instructions while it waits and
the host does not busy-wait. The guest-visible call is SYS 64 on all three
targets: KR32 passes the duration in `R0`; KR216 passes the 32-bit `unsigned
long` in the `R2:R3` pair with the low word in `R2`; KR232 passes it in `R2`.
The host answers `0`. ADR 0081 records the ABI.

The linked runtime supplies the wrapper: `targets/kr32/runtime/fileio.s` stubs
SYS 64 for `libc.c`; `targets/kr216/runtime/syscalls.s` holds `__krc_sleep` for
`libc.c`; on KR232 the full and minimal kernel runtimes (`libc_full.c`,
`libc.c`) and the user runtime (`libc_user.c`) each define `sleep`. A user
program under the KR232 kernel reaches the call through `SYSCALL 64`, which the
guest kernel forwards. `kr32 vm`, `kr32 dbg` and the debugger adapter route SYS
64, so a loaded guest sleeps the same way as a plain run.

### The VM

The VMs are separate programs, not part of this repository. The CTest suite
finds them through `KRC_KR32_VM`, `KRC_KR232_VM`, and
`KRC_KR216_VM`; a sibling checkout typically builds them at:

```
..\kr32\build\windows-msvc\Debug\kr32.exe
..\kr232\build\gate-kernel\kr232.exe
..\kr216\build\windows-msvc-debug\tools\kr216-emu\Debug\kr216.exe
```

The command shape used by the test suite, and by this manual, is:

```powershell
$vm32  = "..\kr32\build\windows-msvc\Debug\kr32.exe"
$vm232 = "..\kr232\build\gate-kernel\kr232.exe"

& $vm32 vm program.kr32 --max-steps 20000000 --fs-root .
& $vm232 vm program.kr232 --max-steps 200000 --transcript
```

The KR32 VM prints a register dump and `HALTED exit=N` and returns the
program's exit status and prints only the program's console output. The KR232
emulator prints `halted status N` and, with `--transcript`, the console grid the
program wrote. `--fs-root` roots the guest's file services at a host directory;
without it the VM defaults to `./sandbox`, where opens fail.

## 3. Hello, world for KR32

`hello.c`:

```c
#include <stdio.h>

int main(void) {
    puts("Hello from krc");
    return 0;
}
```

Compile and link (the backtick continues a PowerShell line; a POSIX shell uses
`\`):

```powershell
$rt = "targets\kr32\runtime"
& $krc -c hello.c
& $krld "$rt\crt0.s" hello.kr32.kro "$stage\kr32\lib\libkrcrt.kro" `
        "$stage\kr32\lib\display.kro" "$stage\kr32\lib\display_call.s" `
        "$rt\fileio.s" "$rt\eh.s" -o hello.kr32
```

The link prints:

```
krld: linked 5 object(s) to hello.kr32 (entry 65536)
```

`entry 65536` is `0x10000`, the KR32 image base, where this link placed `_start`.

Run it:

```powershell
& $vm32 vm hello.kr32 --max-steps 20000000 --fs-root .
```

The program's output is the first line; the VM then prints its register dump
(abridged here) and `HALTED exit=0`:

```
Hello from krc
R0=0 R1=134217728 R2=0 ... PC=0x00010028 SP=0x0800FFF0 FLAGS=0x00000025 ticks=499
HALTED exit=0
```

Why each input is on the link line:

- `crt0.s` supplies `_start`; without it the linker reports
  `entry symbol '_start' is not defined`.
- `hello.kr32.kro` is your object. `krc -c` without `-o` named it
  `hello.kr32.kro`: the source stem, the target name, then `.kro`.
- `libkrcrt.kro` supplies `puts`, `printf`, `malloc`, the string functions, the
  C++ ABI support, and the 64-bit helpers.
- `fileio.s` supplies the `krc_sys_*` host-service stubs. `libkrcrt.kro`
  references them, so it is required even when the program does no file I/O.
- `eh.s` supplies the exception runtime. `libkrcrt.kro` references
  `__krc_current_exception`, so it is required for the same reason.
- `display.kro` and `display_call.s` supply the common DISPLAY device and its
  SYS 60 trampoline. `libkrcrt.kro`'s `getchar` reads the display line editor
  (matching kr216/kr232), so these objects are required even for a program that
  only calls `getchar`; `LinkRuntime` adds them automatically when they exist in
  the runtime directory.

Linking a subset is a link error, not a smaller image: leaving out `fileio.s`
leaves an undefined `krc_sys_*` host-service stub, leaving out `eh.s` gives
`krld: undefined symbol '__krc_current_exception'`, and leaving out
`display.kro`/`display_call.s` leaves `display_read_line` undefined because
`getchar` reads the common DISPLAY line editor.

The same image can be linked with `krc` itself. `krc image` assembles `.s` inputs
and takes the target from `--target`:

```powershell
& $krc image --target=kr32 hello.kr32.kro "$rt\crt0.s" `
    "$stage\kr32\lib\libkrcrt.kro" "$stage\kr32\lib\display.kro" `
    "$stage\kr32\lib\display_call.s" "$rt\fileio.s" "$rt\eh.s" -o hello-image.kr32
```

Both commands use the same linker and produce a runnable image. `krc image`
appends the target's image extension when `-o` has no suffix and refuses an `-o`
whose suffix names a different target.

## 4. Choosing a target

`--target=NAME` selects the output target. The default is `kr32`. Ask the
compiler what it accepts:

```powershell
& $krc --list-targets
```

```
kr32  register  pointer=32  data=ilp32  backend=yes
kr64  register  pointer=64  data=lp64  backend=no
kr216  register  pointer=16  data=ip16-long32  backend=yes
kr232  register  pointer=32  data=ilp32  backend=yes
```

| Target | Data model | `int` / `long` / pointer | 64-bit integer | `float`/`double` | Address space | Code generation |
|---|---|---|---|---|---|---|
| `kr32` | ILP32 | 32 / 32 / 32 | yes | 32 / 64 | 4 GiB | C and C++ |
| `kr232` | ILP32, no 64-bit type | 32 / 32 / 32 | no | 64 / 64 | 4 GiB | C and C++ |
| `kr216` | Ip16Long32 | 16 / 32 / 16 | yes | 32 / 64 | 64 KiB | C and C++ |
| `kr64` | LP64 (profile placeholder) | 32 / 64 / 64 | yes | 32 / 64 | — | none |

Other widths follow the profile: `char` is signed and 8 bits on KR32, KR216, and
tables are [targets/kr32.md](targets/kr32.md),
[abi-kr216.md](abi-kr216.md), and [abi-kr232.md](abi-kr232.md).

A target is chosen once per `krc` invocation; every input in that invocation is
compiled for it. Compiling the same source for several targets is several
invocations with different output paths. The default object name carries the
target (`hello.kr32.kro`, `hello.kr216.kro`), so the outputs can share a directory.

## 5. KR32

KR32 is the most complete target: 32-bit ILP32, floating point, `long long`,
exceptions, RTTI, and C++ classes with virtual dispatch.

### Compiling

```powershell
# Object for the linker
& $krc -c hello.c                       # writes hello.kr32.kro

# Assembly instead of an object
& $krc -S hello.c -o hello.s            # writes exactly hello.s

# Check only, no code generation
& $krc -fsyntax-only hello.c
```

`-c` accepts only C and C++ sources for KR32; it rejects `.s` input with
`error: target 'kr32' does not accept assembly input for -c`. Assembly files go
to `krld` or to `krc image`, which assemble them during the link.

### Linking

The complete C link line is the one in section 3. The runtime objects can be
taken from the staged sysroot and the assembly from the target sources:

```powershell
$rt = "targets\kr32\runtime"
& $krld "$rt\crt0.s" hello.kr32.kro "$stage\kr32\lib\libkrcrt.kro" `
        "$stage\kr32\lib\display.kro" "$stage\kr32\lib\display_call.s" `
        "$rt\fileio.s" "$rt\eh.s" -o hello.kr32
```

Useful link options:

```powershell
# Deterministic map: base, entry, every section and symbol
& $krld ... -o hello.kr32 --map=hello.map

# Section sizes on stdout
& $krld ... -o hello.kr32 --print-size

# KR32 symbol sidecar: the image sections plus the CRC of the flat form
& $krld ... -o hello.kr32 --sym=hello.sym

# Raw image with no container header, for a loader that reads a flat image
& $krld ... -o hello.bin --flat

# Section-level garbage collection: keep only what the entry reaches
& $krld ... -o hello.kr32 --gc-sections
```

`--sym` writes a sidecar for KR32 only. On any other target — declared with `--target` or inferred
from the input objects — both `krld` and `krc image` refuse the request before creating the image
or sidecar, report `--sym is defined for kr32 images; this target wrote none`, and exit non-zero,
leaving no output on disk.

Each function is emitted in its own `.text.<symbol>` section. `--gc-sections`
therefore drops an unreachable function inside a translation unit and prunes its
`.cpp_except` record with it; `.data` stays one section per object. Section GC
remains opt-in on KR32: `LinkRuntime` links without it unless `GC_SECTIONS=ON`
is passed, and the debugger's setting keeps `ld.gc_sections` false. Without GC
the loaded byte count is the same as with the monolithic layout, but function
addresses and the image bytes differ because the named sections are laid out in
name order, and file bytes grow with one section header per function.

### Running

```powershell
& $vm32 vm hello.kr32 --max-steps 20000000 --fs-root .
```

### C++ on KR32

C++ mode is selected by the source extension (`.cpp`, `.cc`, `.cxx`) or by
`-std=c++17` (also accepted: `-std=c++11`, `-std=c++14`). The compiler and the
runtime provide classes, single inheritance, virtual dispatch, RTTI, exceptions
with cleanup, `new`/`delete`, function and class templates within the recorded
subset, and references.

```cpp
#include <stdio.h>

class Shape {
public:
    virtual ~Shape() {}
    virtual int sides() const = 0;
};

class Triangle final : public Shape {
public:
    int sides() const override { return 3; }
};

int main() {
    Triangle triangle;
    Shape* shape = &triangle;
    printf("a shape has %d sides\n", shape->sides());
    return 0;
}
```

```powershell
& $krc -c hello.cpp                       # writes hello.kr32.kro
& $krld "$rt\crt0.s" hello.kr32.kro "$stage\kr32\lib\libkrcrt.kro" `
        "$stage\kr32\lib\display.kro" "$stage\kr32\lib\display_call.s" `
        "$rt\fileio.s" "$rt\eh.s" -o hello.kr32
& $vm32 vm hello.kr32 --max-steps 20000000 --fs-root .
```

Output:

```
a shape has 3 sides
HALTED exit=0
```

The same link line as C works because `libkrcrt.kro` contains the C++ ABI
support. Exceptions additionally use `eh.s`, which is already on the line.

## 6. KR16 (removed)

The kr16 target is not part of this tree. [ADR 0076](decisions/0076-remove-kr16-target.md)
removed its profile, backend, assembler, object writer, image writer, runtime,
sysroot and fixtures, and `krc --target=kr16` now fails with a named
diagnostic. Its historical profile and ABI documents remain under
[targets/kr16.md](targets/kr16.md) and [abi-kr16.md](abi-kr16.md).

## 7. KR232

KR232 is 32-bit ILP32 without any 64-bit integer type: `long long`, `__int64`,
and anything that needs one are diagnosed. `float` and `double` share a binary64
datapath. `krc -c` writes an object, and the startup and library are
linked separately. Each function is emitted in its own `.text.<symbol>` section;
`.data` stays one section per object. `--gc-sections` therefore drops unreachable
functions inside a translation unit, and `.cpp_except` records whose function is
dropped are pruned with them.

### Console output through the device page

The smallest complete program writes the console page directly through
`<kr232/cons.h>`:

```c
#include <kr232/cons.h>

int main(void) {
    cons_puts("Hello from krc\n");
    return 0;
}
```

```powershell
$rt = "targets\kr232\runtime"
& $krc -c --target=kr232 console.c -o console.kr232.kro
& $krc -c --target=kr232 "$rt\crt0.s" -o crt0.kr232.kro
& $krc -c --target=kr232 "$rt\cons.c" -o cons.kr232.kro
& $krld --entry=_start console.kr232.kro crt0.kr232.kro cons.kr232.kro `
        -o console.kr232
& $vm232 vm console.kr232 --max-steps 200000 --transcript
```

```
halted status 0 after 895 steps
console:
Hello from krc
```

`<kr232/cons.h>` is found through `sysroot/kr232/include`, which `krc` searches
automatically. `cons.c` writes the console page directly; link it when the
program may access that page. The staged `stage/sysroot/kr232/lib` also carries
`cons_user.kro`, the same interface over the kernel's syscall path, for a
user-mode build.

### The full C library: `printf`, `malloc`, strings

`libc.c` for KR232 is the small library (`putchar_`, `puts_`, `strlen`,
`malloc`, and the like). The full C library is `libc_full.c`, and it needs the
host layer `fileio_full.s`. Both are in `targets/kr232/runtime`:

```powershell
& $krc -c --target=kr232 --far-calls hello.c -o hello.kr232.kro
& $krc -c --target=kr232 "$rt\crt0.s" -o crt0.kr232.kro
& $krc -c --target=kr232 --far-calls "$rt\libc_full.c" -o libc_full.kr232.kro
& $krc -c --target=kr232 --far-calls "$rt\fileio_full.s" -o fileio_full.kr232.kro
& $krld --entry=_start hello.kr232.kro crt0.kr232.kro `
        libc_full.kr232.kro fileio_full.kr232.kro -o hello.kr232
& $vm232 vm hello.kr232 --max-steps 200000 --transcript
```

```
halted status 0 after 681 steps
console:
Hello from krc
```

`--far-calls` is required here, on the program and on both library objects. KR232
calls use a two-byte displacement by default, and the full library is large
enough that a call cannot reach its target. Without the flag the link stops
with:

```
krld: link relocation overflows its width (value 0x825C, width 2, offset 26,
section '.text.main', target 'printf'; a PC-relative displacement must be in -32768..32767);
a call or branch this far from its target needs --far-calls (krc -c --far-calls)
```

The flag is a compile-time decision because the call encoding is fixed when the
object is written; adding it to `krld` afterwards cannot widen an emitted call.
With per-function sections and `--gc-sections`, the retained subset can be small
enough for narrow calls: a `printf` image was 16,466 B loaded with `--far-calls`
and 16,276 B without it, while the uncollected full-runtime link still needs the
flag.

A program that throws adds `targets/kr232/runtime/eh.s` to the link line; one
that never throws needs no unwinder (the runtime table in section 2).

The normal recipes do not make a program pay for the full library up front. The
debugger and project builder first link the packages alone, then retry with
`fileio_full` for file/console programs, and only then link `libc_full`. That
last retry compiles the program and runtime wide and requires the far-call
package copies staged under `kr232/lib/debug-runtime/far`; reusing the narrow
packages would overflow rel16 inside the package layer (for example `cons_putc`
→ `__kr232_syscall6`). A prefix without those copies fails the full retry with a
message naming the far directory and telling you to refresh the toolchain prefix;
the fileio-only retry does not need them. `BuildAndRunKr232`'s full-runtime rows
pass `FAR_PACKAGES=ON` and link the same far-call package copies; its narrow
package-only, fileio-first and display rows keep the narrow packages, and an old
prefix without the far copies fails explicitly. The external
`vm/kr232/examples/stng` recipe compiles its packages wide for the same reason,
and the native stng row opts out of GC to match that recipe's eleven retained
sources.

### Entry and base

`krld`'s default entry `_start` and the KR232 startup work together: `crt0.s`
calls `main` and exits with the status in `R2`. The default image base is
`0x200`, above the reset word and interrupt vectors. `--entry=NAME` and
`--base=ADDR` override them.

## 8. KR216

KR216 has 16-bit pointers with 32-bit `long` and 64-bit integers, and it has
floating point. The backend, assembler, and `K216` image container are
implemented; this repository's test suite covers KR216 at the assembly and
object level, and links and executes images when the sibling `kr216` repository's
emulator is configured (the `KRC_KR216_VM` cache variable). The sibling
repository carries the VM, and its guest tests run the images this tree produces.

Compile and link a C program:

```powershell
$rt = "targets\kr216\runtime"
& $krc -c --target=kr216 hello.c -o hello.kr216.kro
& $krc -c --target=kr216 "$rt\crt0.s" -o crt0.kr216.kro
& $krc -c --target=kr216 "$rt\libc.c" -o libc.kr216.kro
& $krc -c --target=kr216 "$rt\display.c" -o display.kr216.kro
& $krc -c --target=kr216 "$rt\syscalls.s" -o syscalls.kr216.kro
& $krc -c --target=kr216 "$rt\eh.s" -o eh.kr216.kro
& $krld --target=kr216 crt0.kr216.kro hello.kr216.kro libc.kr216.kro `
        display.kr216.kro syscalls.kr216.kro eh.kr216.kro -o hello.kr216
```

`--target=kr216` is needed because `crt0.s` is an assembly input. The default
base is `0x200` and the default entry is `_start`.

`display.c` is part of the runtime, not an optional package: the C library routes
standard input and output through the SYS 5 text display. `putchar`, `puts` and
`printf` write the screen (`PUT_CHAR`/`PUT_STRING`); `getchar` and `getc` read
host-edited lines from the display line editor (`READ_LINE`) and answer `-1` at
end of input. The console device (SYS 1/SYS 2, `0xFF00`–`0xFF04`) is the debug
serial port: a program writes it explicitly with `__krc_debug_write` or
`__krc_write` and nothing in stdio uses it. The display ABI is
[display-abi.md](display-abi.md); the kr216 binding, including the emulator's
`--display-input`/`--display-dump` test options, is
`../kr216/kr216-display.md`.

The `.kr216` container carries KDBG symbol and debug data, so the image can be
inspected without running it:

```powershell
& $krc --dump-symbols hello.kr216
```

C++ compiles for KR216 as well; link it with the same runtime objects. When the
sibling emulator is configured, the suite also links and runs C++ images on
KR216.

## 9. KR64

KR64 has a target profile (`lp64`, 64-bit pointers) and no code generator. The
front end works: preprocessing, parsing, semantic analysis, AST dumps, IR, and
syntax checks.

```powershell
& $krc --target=kr64 -fsyntax-only hello.c     # succeeds
& $krc --target=kr64 -E hello.c                # succeeds
& $krc --target=kr64 -S hello.c                # fails
```

```
error: target 'kr64' has no code generator yet
```

## 10. C++

### Selecting C++

- A source ending in `.cpp`, `.cc`, or `.cxx` is compiled as C++.
- `-std=c++17` (or `c++11`, `c++14`) selects C++ for any source, including a
  `.c` file.
- `-std=c11` is the C default. No other dialect is accepted:
  `only -std=c11 and the C++ subset are supported`.

### The language subset

The front end implements a C++17 subset: classes, single inheritance, virtual
functions and dispatch, RTTI, exceptions within each target's ABI (a KR32
exception must be a class type), constructors, destructors with
block-scope cleanup, `new`/`delete` including
arrays, default copy construction and assignment, references, `nullptr`, `auto`,
`decltype`, range-`for`, scoped enums, `constexpr`, and function, class, and
non-type template parameters. [release-notes.md](release-notes.md) lists what the
release leaves out; [cxx-front-end-gaps.md](cxx-front-end-gaps.md) records the
rejected constructs with reproducers.

Assignment follows the copy/move rules the language requires. A class's declared
copy assignment operator runs for an lvalue operand and its declared move
assignment operator for an rvalue; both may be defined in the class body or out of
line, and the two are distinct overloads. A class that declares no assignment
operator gets an implicit member-wise one, which assigns bases, members and array
elements through each subobject's own assignment operator. A user-declared move
constructor or move assignment operator deletes the implicit copy assignment, so
an assignment that would use it is rejected with `call to implicitly deleted
assignment operator`. A member initialiser's prvalue, such as
`Outer() : inner(Inner(5))` or one returned by a call (`inner(make_inner())`),
initialises the member in place: the constructor runs once and no copy or move
constructor runs. A file-scope `S copy(source);` copy-initialises the global from
the lvalue of the same class, so the copy constructor runs. A file-scope
`S by_value(5);` or `S by_value{5};` calls the constructor that matches its
arguments, so a class that declares both a default and a value constructor gets
the value one; a bare `S by_default;` still default-constructs.

A constant global initialiser is written into the object's data section where the
object format can hold it. In particular a floating-point constant — a literal, a
signed or integer-converted literal, or a floating array element or record member
— is emitted as data bytes holding the target's IEEE bit pattern at the type's
width, not as a zero fill plus a later store, so a translation unit that never
runs a global initialiser still reads the value. `float` is binary32 on KR32 and
KR216 and binary64 on KR232. A block-scope
static with a constant initialiser takes the same path. An initialiser that is
not a constant expression keeps a run-time store in its translation unit's
`__krc_init_globals`; that translation unit's initializer runs before `main` and
its destructors run after `main` returns. A non-main unit with a constructor
global registers its initializer and destructor in `.init_array`/`.fini_array`;
the `main` unit's wrapper keeps its own sequence. A pointer initialised with a
string literal or function address is stored as the relocated address.

Known limits:

- `throw` of a scalar is rejected; throw a class type.
- A `new` expression with a runtime bound is rejected; the bound must be a
  constant.
- A `goto` that leaves a scope is supported and runs that scope's cleanups. A
  `goto` into a scope it does not execute — the scope of a variable declared
  before the label — or into a `catch` handler is rejected with a diagnostic
  naming the label, because the transfer would skip the object's construction or
  the catch's start.
- Functional casts accept scalar types and scalar/pointer/reference/enum/`void`
  typedef names (including `using` aliases), pointer-to-array and
  pointer-to-function typedefs, and value-initialising `T()` for pointer/enum
  typedefs; `void(x)` evaluates the operand and yields void. Array and function
  typedef casts parse and are diagnosed (`functional cast to array type is not
  allowed`, `invalid cast to function type`); pointer casts reject floating and
  record operands and enum casts require arithmetic operands. Typedef names
  shadowed by parameters, locals, `for`-init variables, lambdas and constructor
  member-initialiser parameters are treated as values, and `int T` / `T T`
  declarators keep the parameter named. Multi-word/cv spellings such as
  `unsigned long(x)` are not functional-cast syntax; write
  `static_cast<unsigned long>(x)` or `(unsigned long)x` (a parenthesised comma
  `int((a,b))` works). Zero-argument functional casts for class and dependent
  types remain rejected: `T()` for a class or a template parameter, and
  `T value{}` / `T value = {}` when instantiated for a scalar. In a class
  template, `new (slot) T()` is accepted but does not value-initialise a scalar
  `T` (it emits no store). `<vector>`'s value-initialising members (`resize(n)`,
  `emplace_back()`) zero the slot before default-constructing the element for
  this reason.
- `constexpr` functions and variables now carry floating values as well as
  integers and pointers: floating parameters/returns, local/global
  `constexpr double`/`float`, conditionals, loops, recursion, assignment and
  floating `++`/`--` evaluate at compile time (with target-width rounding).
  Pointer/address constants work in constant expressions: string literals
  (including `""`) and `&` of globals/functions are non-null pointers, pointer
  casts preserve nullness, and `static_assert(bool("abc"))`,
  `static_assert("abc")`, address-of-function and null comparisons fold.
  Runtime `&function`, `Fn(&f)`, `(&f)()`, function-pointer globals,
  single-inheritance data and virtual member pointers (`&Class::method`,
  `.*`/`->*`) and dependent `T::*` are supported; virtual member-pointer calls
  dispatch through the dynamic object's vtable slot. `constexpr` class
  construction/methods and objects are evaluated, including overloaded
  constexpr free functions (same TU) and constexpr arrays. Overloaded ordinary
  and constexpr free functions may be declared in one TU and defined in
  another; `&overloaded_function` resolves against the target function-pointer
  type. Runtime-bound `new T[n]`, `new T[n]()`, class/dependent `T()` value-init
  and scalar `new` allocation-failure results (null before initialization) work.
  Limitations: multiple-inheritance adjustments and distinct non-null pointer
  comparisons remain; `1e400` is accepted as floating infinity at compile time
  (no hang).
- A bare `return;` in a void function does not run the destructors of the
  function's local objects or by-value parameters; `return expression;` and a
  trailing exit do. Keep an owning function to one exit until that is fixed.
- `get<I>` and the parts of `<tuple>` that need it are absent.
- Member templates, callables as template parameters, and `<threads.h>` are
  absent. The VM is single-threaded; `thread_local` is static storage with a
  guarded initializer.
- KR232 has no 64-bit integer type.

### The standard library

`sysroot/include` ships a freestanding subset, not a full C++ standard library:
`<array>`, `<exception>`, `<functional>`, `<memory>`, `<stdexcept>`, `<string>`,
`<tuple>`, `<typeinfo>`, `<utility>`, and `<vector>`. [stdlib.md](stdlib.md) is
the reference for the subset: it names every reachable declaration per header,
the element requirements, the declarations that are present but not reachable,
and the facilities the subset omits.

A vector inserts and removes elements at any position. `insert(position, value)`
inserts one element, `insert(position, count, value)` inserts `count` copies and
`insert(position, first, last)` inserts a half-open range; each shifts the
elements at and after `position` to the right by assignment and grows the storage
with `reserve` when the result does not fit. `erase(position)` removes one
element and `erase(first, last)` removes the half-open range; both shift the
survivors down by assignment and destroy each removed element exactly once. The
element type must be default-constructible and copy-assignable, and its own
assignment operator runs for every shift, so a vector of a resource-owning type
moves that resource rather than field-copying it. `erase` carries its range form
as a defaulted second parameter rather than a second declaration; that call
syntax is the standard one.

A vector also grows and checks: `resize(n)` appends value-initialised elements (a
zero for a scalar) and `resize(n, value)` appends copies of `value`, both
destroying the trailing elements when the new size is smaller; `emplace_back()`
constructs the new last element in place (the zero-argument form only, because a
member function template is absent); and `at(index)` is the bounds-checked
accessor, throwing `std::out_of_range` on KR32, KR216 and KR232, while
`operator[]` stays unchecked.

A string owns a NUL-terminated byte sequence. `push_back(char)` and `pop_back()`
grow and shrink it one byte at a time; `find` takes a character, a C string or
another string and reports the first position at or after an optional offset, or
`std::string::npos`; and `compare` reports the byte order of two sequences.
`std::string::npos` is an enumerator with the value -1, so a comparison with the
position `find` returns behaves as the standard's constant does; [stdlib.md](stdlib.md)
records why it is not a static data member, and why `substr` is absent from the
subset for now.

A same-name member function is selected by its argument list: candidates of the
matching arity are ranked by the same conversion rules an ordinary call uses, so
`f(int)` and `f(const char*)` both work, and a call no overload can serve is
diagnosed as not viable or ambiguous instead of taking the first declaration. A
declared assignment operator is selected from its operand: a class's copy and
move assignment operators serve an lvalue and an rvalue, and a non-copy
`operator=` such as `<string>`'s `operator=(const char*)` is selected by its
argument's conversion, so `text = "literal"` calls it. [stdlib.md](stdlib.md)
records the parameter forms and the subset that does work. The rest of the
subset compiles and runs on the targets that support C++.

Exceptions use the C++ ABI runtime — `libkrcrt.kro` on KR32, `libc.c` on KR216,
`libc_full.c` on KR232 — plus `eh.s`. A program that throws must link both,
exactly as the C link line does; on KR232 a program that never throws needs no
`eh.s`.

A destructor and a copy or move constructor are non-throwing unless declared
`noexcept(false)`, as the language requires. An exception that escapes one of
them terminates the program with the uncaught-exception status 134 instead of
propagating to an enclosing handler: that covers a destructor that throws while
the stack is already unwinding, a by-value parameter's copy constructor, a
`delete` that dispatches through a virtual destructor slot, and a call inside a
lambda body invoked through its function pointer
([ADR 0068](decisions/0068-implicit-noexcept.md), with its dated
amendments). A function declared `noexcept` carries the same contract wherever it
is called directly, and an indirect call enforces the contract it can prove: the
declared type of a function pointer — a pointer whose element type is
`noexcept` — is itself a non-throwing contract, so a call through it terminates
without the compiler having to know which function it names, and the contract
stays with the pointer's type across assignment. Otherwise an indirect call is
enforced when the compiler can prove the target: a cast call such as
`((Hook)target)()`, or a pointer loaded from a constant initializer naming one
function — a file-scope function pointer initialised with a function address is
such an initializer. A call through a function pointer whose type carries no
contract and whose target is not statically known is not routed to a terminate
pad, because a `noexcept(false)` target may legally throw. A synthesized member
destructor or global constructor/destructor wrapper owns the pad its own
destructor calls need.

## 11. Command reference

### `krc`

```
krc [options] files...
krc image [options] objects... -o image
```

| Option | Meaning |
|---|---|
| `--version` | Print `krc <version>` and the build line |
| `--help`, `-h` | Print usage |
| `--list-targets` | Print each target's family, pointer width, data model, and whether a backend exists |
| `--target=NAME`, `--target NAME` | Select `kr32` (default), `kr216`, `kr232`, or `kr64` |
| `-std=c11` | C11, the default |
| `-std=c++11`, `-std=c++14`, `-std=c++17` | Compile as C++ |
| `-fno-exceptions` | Reject `throw`, `try`, and `catch` with `exception handling is disabled by -fno-exceptions`, and suppress cleanup landing pads; exception handling is enabled when the flag is absent |
| `-fno-rtti` | Reject `typeid` and `dynamic_cast` with `RTTI is disabled by -fno-rtti`; clear each vtable's reserved RTTI slot and omit class typeinfo that only those constructs would name. Virtual dispatch and exception matching are unchanged. The flag applies per translation unit: a program that splits it must not use `typeid` or `dynamic_cast` on a class whose vtable is emitted in a `-fno-rtti` unit |
| `-E` | Preprocess only; tokens go to stdout |
| `-fsyntax-only` | Preprocess, parse, and check; no code generation |
| `--dump-ast` | Print the parsed AST |
| `--dump-ir` | Lower to typed SSA IR and print it |
| `--dump-stats` | Print per-function IR instruction and block counts |
| `-O0` | No optimiser passes; every value lives in a frame slot |
| `-O1`, `-O` | Run the optimiser passes documented in [optimize.md](optimize.md); the default |
| `-O2` | Run the text pipeline to a second fixed point |
| `-Os` | The size tier: the `-O2` passes with a no-growth inlining policy and the size-only text peepholes; its text is never larger than `-O2`'s and is smaller on the fixtures in `tests/fixtures/c/os_size.*` |
| `-S` | Emit target assembly |
| `-c` | Emit a relocatable object |

| `--far-calls` | KR232: emit calls in the wide form; needed for a large runtime |
| `-o FILE` | Output path |
| `-I DIR`, `-IDIR` | Add an include directory, before the sysroot |
| `-D NAME[=VALUE]`, `-DNAME[=VALUE]` | Define a preprocessor macro after the target's predefined macros. A name with no value is defined as `1`; `NAME=VALUE` applies the value as one replacement token, so a value containing whitespace does not expand to several tokens. `NAME` must be a C identifier and a present value must not be empty; a malformed definition is a usage error reported before any source is read |
| `--sysroot DIR`, `--sysroot=DIR` | Replace the target sysroot |
| `--source-root DIR`, `--source-root=DIR` | Record debug source paths relative to `DIR`, which must be absolute. Only absolute paths under `DIR` are rewritten, before the debug data and generated assembly exist, so the object does not depend on where it was built. Relative inputs are unchanged; a relative root is refused, and an absolute input outside `DIR` (and outside every `--root-map`) is refused unless `--record-absolute-paths` is given |
| `--root-map FROM=TO`, repeated | Map an absolute external root (the staged sysroot in particular) to a stable relative prefix: an absolute path under `FROM` records `TO` plus its `/`-separated remainder. The first matching entry wins, and the maps are applied before `--source-root`. `FROM` must be absolute and `TO` non-empty relative without `.` or `..` components. Every absolute input must be under `--source-root` or one of the maps when the option is used, and a path the compiler records that no map covers is refused (see `--record-absolute-paths`) |
| `--record-absolute-paths` | Opt out of the fail-closed recorded-path policy: in a build that passes `--source-root` or `--root-map`, an absolute recorded path no option covers is recorded unchanged instead of refusing the translation unit. It changes no rewrite and is a compile-stage option, not a link one. Use it for a debugging session that wants the physical external paths; a cross-host build wants the `--root-map` instead |
| `-l [FILE]`, `--listing=FILE` | Write a listing; the default name derives from the output name or the source. A bare `-l` consumes the next argument only when it ends in `.lst`; use `--listing=FILE` for any other name |
| `--dump-symbols FILE` | Decode KDBG from a `.kr32`, `.kr216`, or `.kr232` image |
| `--json` | JSON output for `--dump-symbols`; `--json` without `--dump-symbols` is a usage error (exit 2) |

With several inputs, `krc` compiles each independently. Without `-o`, every
output is named from its own source, so several objects can be produced in one
invocation. One `-o` with several `-c`/`-S` inputs is refused as a usage error
(exit 2) instead of silently overwriting; pass one input per invocation when
`-o` is used, or omit `-o` for per-source outputs. Linking several inputs into
one `-o` image is normal.

`krc`, `krc image` and `krld` share the exit-status convention in
[§13](#13-diagnostics-and-troubleshooting): `0` success (and `--help`/`--version`
where accepted), `1` processing/I/O/link/malformed-input failure, `2` usage
error. `krc image` accepts `--help` only; `krc image --version` is an unknown
option and exits `2`.

A bare `krc --target=kr216 file.c` with no stage flag writes `file.kr216.s`; with
`-o FILE` it writes an object instead. The other targets reject a bare invocation
with `no output requested` rather than choosing an output for you.

### `krc image`

```
krc image [options] objects... -o image
```

| Option | Meaning |
|---|---|
| `--target=NAME` | Target for `.s` inputs and for the output-extension check (default `kr32`) |
| `--entry=NAME` | Entry symbol (default `_start`); an empty `--entry=` is a usage error (exit 2) |
| `--base=ADDR` | Image base; decimal or `0x` hex. Omit `--base` for the target default; an explicit `--base=0` is refused as a usage error (exit 2) |
| `--flat` | Write a raw image instead of a container |
| `--source-root=DIR` | At link time, rewrite debug source paths that are still absolute under `DIR`; paths the compiler already made relative are left alone |
| `--root-map=FROM=TO`, repeated | At link time, map bridge records under the absolute `FROM` to the stable relative `TO` before the `--source-root` rewrite; the first matching entry wins and a record already made portable is left alone |
| `--map=FILE` | Write the deterministic map |
| `--sym=FILE` | Write the KR32 symbol sidecar |
| `--layout=FILE` | Place named sections from `NAME ADDRESS` lines, the same layout file `krld` reads |
| `--print-size` | Print each section's address, size, and alignment, in the same format as `krld` |
| `-l [FILE]`, `--listing=FILE` | Write a linked listing |
| `--whole-archive` | Accepted for compatibility; every archive is already linked whole, so it has no extra effect |
| `--gc-sections` | Drop sections the entry cannot reach (opt-in); same rules as `krld` |
| `-o FILE` | Output image |

Inputs may be KRO objects, `.s` assembly, or `ar` archives. Archive members are
expanded eagerly, exactly as `krld` reads them, so an archive is always whole;
`--whole-archive` is a compatibility no-op and there is no `--no-whole-archive`.
`--gc-sections` then drops the members and sections the entry cannot reach. With
`-o` and no suffix, `krc image` appends `.kr32`, `.kr216`, or `.kr232` (or `.flat`
under `--flat`). A suffix naming another target is refused:

```
krc image: 'program.kr216' says kr216 but --target is kr32
```

### `krld`

```
krld [options] objects... -o image
```

| Option | Meaning |
|---|---|
| `--version` | Print the version and build |
| `--help`, `-h` | Print usage |
| `--target=NAME` | Target used to assemble `.s` inputs (default `kr32`); the linked objects determine the image target |
| `--entry=NAME` | Entry symbol (default `_start`); an empty `--entry=` is a usage error (exit 2) |
| `--base=ADDR` | Image base, decimal or `0x` hex; default is per target: `0x10000` KR32/KR64, `0x200` KR216/KR232. Omit `--base` for the default; an explicit `--base=0` is refused as a usage error (exit 2). The KR216 `0x200` default was confirmed by the Q2/H-08 review decision (2026-12-27); `krc image` and `krld` agree. |
| `-o FILE` | Output image; the name is used exactly, with no suffix appended |
| `--flat` | Write the raw image: allocated sections at their addresses, no header |
| `--map=FILE`, `--map FILE` | Write the deterministic image map |
| `--sym=FILE`, `--sym FILE` | Write the KR32 symbol sidecar |
| `--layout=FILE` | Place named sections from `NAME ADDRESS` lines (same parser as `krc image`) |
| `--source-root=DIR` | Rewrite debug source paths that are still absolute under `DIR`; a path already made relative by `krc --source-root` is left alone |
| `--root-map=FROM=TO`, repeated | Rewrite debug source paths under the absolute `FROM` to the stable relative `TO` before the `--source-root` rewrite; the first matching entry wins and a path already made portable is left alone |
| `--print-size` | Print each section's address, size, and alignment (same format as `krc image`) |
| `--whole-archive` | Accepted for compatibility; every archive is already linked whole, so it has no extra effect |
| `--gc-sections` | Drop sections the entry cannot reach; roots are the entry symbol and every `.init_array`/`.fini_array` |

`--gc-sections` is section-level. A relocation from a reachable section keeps the
section of the definition it resolves to, using the same rules as the final
symbol table: a local symbol resolves only within its own object; a global or
weak name resolves to its strong definition, else the first definition in input
order. Each `.init_array` and `.fini_array` is a root, so constructors and
destructors stay even though startup reaches the arrays only through the
synthetic `__init_array_start/end` bounds. A `.cpp_except` record whose function
section was collected is pruned and the surviving records are rebased; the table
stays one contiguous allocation. An object that keeps a section contributes its debug
data and one with no reachable section contributes none. Function, line and
symbol records whose labels were collected are dropped when the bridge is
attached, and V/W/I variable records are dropped with the function whose text
section was collected; records for retained functions stay. With GC off every
debug record is merged unchanged.

A GC link also trims `KDBG` detail no retained function can use: redundant
per-instruction line records inside one contiguous `(source, line)` run of a
function coalesce to the run's first address; sources with no retained line,
types unreachable from retained functions/variables/globals, and local static
`G` records no retained relocation references are dropped. Exported globals and
the records of retained functions stay, and line lookup, stepping and the
once-per-function line-breakpoint contract are unchanged. With GC off the
`.kdbg` payload is the producer's, byte for byte.

KR216 names a function's variables and scope by a resolution identity, not its
display name: external definitions use their symbol, and internal or weak
definitions use the per-object debug id because their symbol can repeat. `F`
carries the display name; `K`'s name field is the display name for internal or
weak definitions and the symbol for external ones. Two `main` rows (wrapper and
user) or overloaded members therefore remain distinguishable without hiding
their source names.

KR216's guest link recipes (`BuildAndRunKr216`, the VM's `BuildGuestProgram`,
`RunGuestFileIo`, and `LinkRuntime` when given a kr216 runtime),
`LinkKr216Display`, KR232's recipes (`BuildAndRunKr232`,
`BuildAndRunStartrekng` for kr232) and the debugger's KR216 and KR232 builds pass
`--gc-sections` by default. Pass `GC_SECTIONS=OFF` to a CMake helper or set
`ld.gc_sections` false in the debugger to keep the full runtime; KR32 links
remain opt-in, and `LinkRuntime` takes `GC_SECTIONS=ON` for a KR32 link to run
the same section GC over the per-function text sections. The KR232 fileio-first
and full-runtime retries inherit the debugger's GC choice: the opt-out omits
`--gc-sections` on every retry link too.

`LinkRuntime` serves KR32 and KR216 only. KR232's normal link owns a package
directory plus a runtime-dependent fallback (packages, then `fileio_full`, then
`libc_full` with far-call packages), so that retry contract stays in
`BuildAndRunKr232`, `BuildAndRunStartrekng` and the debugger's build chains
rather than in the single-recipe `LinkRuntime` helper. The full-runtime retry
requires the far-call package copies under `kr232/lib/debug-runtime/far`;
`BuildAndRunKr232` selects them with `FAR_PACKAGES=ON`, and the debugger and
project fallback select them the same way. A prefix without them fails the retry
with an error naming that directory and asking you to refresh the toolchain
prefix. The fileio-only retry before it keeps the narrow packages and needs no
far copies.

Inputs may be KRO objects, `.s` assembly, or archives. Content decides, not the
suffix: an object named `program.s` still links. Mixing targets in one link is
refused:

```
krld: objects have different target IDs
```

`krld` and `krc image` use the shared exit-status convention in
[§13](#13-diagnostics-and-troubleshooting): `0` success, `1` processing, I/O,
link or malformed-input failure, `2` command-line usage error.

An undefined **weak** reference resolves to 0, as with GNU ld; a strong
undefined reference is still an error. The KRO reader validates section-payload
and string-table bounds component-wise and rejects relocation records whose
offset/width leaves their source section or whose width is unsupported, naming
the object/record instead of reading out of bounds.

## 12. Files, names, and output

### File kinds

| Extension | Produced by | Consumed by |
|---|---|---|
| `.c`, `.cpp`, `.cc`, `.cxx` | you | `krc` |
| `.s` | `krc -S`, hand-written startup | `krc` (KR216/KR232 `-c`), `krld`, `krc image` |
| `.kro` | `krc -c`, `krc -c --emit-object` | `krld`, `krc image` |
| `.kr32`, `.kr216`, `.kr232` | `krld`, `krc image` | the matching VM |
| `.flat` | `krld --flat`, `krc image --flat` | a loader that reads a raw image |
| `.lst` | `krc -l`, `krc image -l` | you |
| `.map` | `krld --map`, `krc image --map` | you |
| `.sym` | `krld --sym`, `krc image --sym` (KR32 only) | the KR32 OS symbol loader |

### Default names

| Command | Output without `-o` |
|---|---|
| `krc -S hello.c` | `hello.kr32.s` (the source's filename with the target inserted), in the current directory |
| `krc -c hello.c` | `hello.kr32.kro` |


| `krc -c --target=kr232 hello.c` | `hello.kr232.kro` |
| `krc -c --target=kr216 hello.c` | `hello.kr216.kro` |
| `krc image ... -o hello` | `hello.kr32` (the target extension is appended) |
| `krld ... -o hello` | `hello` (nothing is appended) |

For every target with a backend, `-S` names the assembly file after the source's
filename, not its path: `src/hello.c` writes `hello.kr32.s` in the working
directory.

### Objects, symbols, and determinism

A `.kro` object carries sections, symbols, relocations, and a `.debug_info`
bridge. `krld` converts the bridge into a `.kdbg` section in the image. Both
formats are documented in [object.md](object.md) and [symbols.md](symbols.md).

`krc --dump-symbols IMAGE` prints the KDBG records as text; `--json` prints them
as JSON. A statically linked image includes the runtime's symbols, so the dump
of a program linked with `libkrcrt.kro` is dominated by `printf`, `malloc`, and
the other runtime functions. The image's own functions appear with their source
ranges and scopes.

On KR32 and KR216, each function's first line record is its definition
line, at the function symbol's address. A breakpoint on
`int add(int a, int b) {` stops before the prologue, so the saved frame pointer,
the stack adjustment, and the parameter stores are the instructions that follow.
KR232's assembler-built bridge does not carry C source lines yet, so its entry
label is visible in a disassembly but cannot carry a breakpoint at the definition.

`-O2` is not a supported level for source-level debugging on KR216 or KR232. They
have no register-location record, so the compiler keeps named locals in their
frame slots at every level, but inlining and reordering can still remove the
function a stop is in or change the line a pc belongs to. Debug at `-O0` or `-O1`
until a location producer exists (ADR 0052).

The same inputs produce byte-identical objects and images. There are no
timestamps in the output. Recorded source paths are the ones passed to `krc`,
rewritten to `/`-separated paths relative to `--source-root` when that option
names their absolute prefix: at compile time the rewrite happens before the
debug data and the generated assembly exist, so an object built under one
absolute root is identical to the same source built under another. A build that
passes relative paths already records portable paths, and
`--source-root` has nothing to rewrite there. The link-time rewrite acts on
records the compiler left absolute, which is what keeps a link of objects built
without the option portable; passing the same root at both stages changes
nothing on the second pass. A build without `-O` and one with `-O1` are
byte-identical; `-O0` changes instructions, not the ABI.

A header reached through an external root — the sysroot in particular — records
that root's absolute path unless a repeatable `--root-map=FROM=TO` maps it to a
stable prefix. The first matching entry wins, and the maps apply before
`--source-root`, so a staged sysroot nested under a checkout records
`sysroot/include/stdarg.h` rather than `build/<preset>/stage/sysroot/...`. The
same maps apply at link time to records the compiler left absolute. A build that
passes no map keeps its historical recorded paths.

A remap build is fail-closed about the roots it does not cover. When
`--source-root` or a `--root-map` is given, every absolute path the compiler
records must be under one of them; a path under neither — a header from an
absolute `-I` tree whose root was never mapped, for example — is refused before
the object and the generated assembly exist, and the diagnostic names the path
and the map to add:

```
error: recorded path 'C:/sdk/include/sdk/mathx.h' is absolute and covered by no
--root-map; add --root-map=<absolute directory>=<token> to name its origin, or
pass --record-absolute-paths to record host paths
```

A relative path is never refused, a header that contributes no code records
nothing, and a build that passes no remap option records exactly what it did
before. `--record-absolute-paths` opts out for a debugging session that wants the
physical paths; it changes no rewrite and is a compile-stage option. The
link-time rewrite stays tolerant, because `krld` and `krc image` may be given
objects compiled without the policy.

```powershell
# The same source compiles to the same object from two different checkouts.
& $krc -c C:\work\checkout-a\src\prog.c --source-root=C:\work\checkout-a -o prog-a.kro
& $krc -c C:\work\checkout-b\src\prog.c --source-root=C:\work\checkout-b -o prog-b.kro
# prog-a.kro and prog-b.kro are byte-identical; both record src/prog.c.

# Headers under each host's staged sysroot record the same `sysroot/` prefix.
& $krc -c C:\work\checkout-a\src\vec.cpp --source-root=C:\work\checkout-a `
    --root-map=C:\work\checkout-a\build\stage\sysroot=sysroot -o vec-a.kro
& $krc -c C:\work\checkout-b\src\vec.cpp --source-root=C:\work\checkout-b `
    --root-map=C:\work\checkout-b\build\stage\sysroot=sysroot -o vec-b.kro
# vec-a.kro and vec-b.kro are byte-identical; each records sysroot/include/....

# An external SDK's headers record its stable token, not the host root.
& $krc -c C:\work\checkout-a\src\prog.c --source-root=C:\work\checkout-a `
    -I C:\sdk-a\include --root-map=C:\sdk-a=external -o prog-a.kro
& $krc -c C:\work\checkout-b\src\prog.c --source-root=C:\work\checkout-b `
    -I C:\sdk-b\include --root-map=C:\sdk-b=external -o prog-b.kro
# Both objects record external/include/...; without the two maps the first
# compile is refused, and --record-absolute-paths would record C:\sdk-a\... and
# C:\sdk-b\... instead.
```

`__FILE__` and diagnostics still quote the physical path. A build that wants
host-independent objects must map every external root it reaches; the fail-closed
compile refuses one it missed rather than shipping the host path.

The build sets `KRC_BUILD_PATH_REMAP` (default `ON`) and `KRC_SYSROOT_TOKEN`
(default `sysroot`) to pass these options to the `krc` invocations that produce
the staged runtimes and to the link recipe that builds test images. The staged
runtime objects' bytes therefore change with the option on — only the recorded
path strings and the debug-label hashes that cover them, not instructions or
layout — and a build with `-DKRC_BUILD_PATH_REMAP=OFF` reproduces the historical
bytes.

### Listings and maps

```powershell
& $krc -c hello.c -l hello.lst -o hello.kr32.kro
& $krld hello.kr32.kro ... -o hello.kr32 --map=hello.map
```

The listing is an annotated assembly document: section, offset, encoded bytes,
and the statement as written. The map is the linked view: base, entry, each
section with its address and size, and every symbol with its address.

## 13. Diagnostics and troubleshooting

`krc` reports source diagnostics as `file:line:column: error: message`, quotes
the line, and marks the column. Linker errors are one-line `krld:` messages.

`krc`, `krc image` and `krld` share one exit-status convention (Q5 decision, 2026-12-27):
**0** success (and `--help`/`--version` where accepted: `krc` and `krld` accept both, while
`krc image` accepts `--help` only and treats `--version` as an unknown option); **1** processing,
I/O, link or malformed-input failure (missing source/image, compile or link error, bad layout,
failed `--dump-symbols`); **2** command-line usage error (unknown option or target, missing
operand or option value, conflicting flags such as `-S -c` or one `-o` with multiple `-c`/`-S`
inputs, invalid option value, target/suffix contradiction, `no output requested`, or bare
`krc`/`krld`; usage goes to stderr). The VM commands keep their own guest/124/125/126 policy.

| Message | Cause | Action |
|---|---|---|
| `header not found: 'stdio.h'` | Wrong or missing sysroot, or no `-I` | Check `--sysroot`; the path must contain `include/stdio.h` |
| `undefined symbol 'puts'` | The runtime object was not linked | Add `libkrcrt.kro` (and the target's other runtime objects) |
| `undefined symbol 'krc_sys_getchar'` | `fileio.s` is missing on a KR32 link | Add `targets/kr32/runtime/fileio.s` |
| `undefined symbol '__krc_current_exception'` | `eh.s` is missing on a KR32 link | Add `targets/kr32/runtime/eh.s` |
| `undefined symbol '__cxa_throw'` | `eh.s` is missing on a KR232 link of a throwing program | Add `targets/kr232/runtime/eh.s` |
| `duplicate symbol 'main'` | The same object was listed twice, or two sources define the symbol | Link each object once |
| `entry symbol '_start' is not defined` | No startup object, or a custom entry name | Add `crt0.s` or pass `--entry=NAME` |
| `objects have different target IDs` | A KR32 object and a KR216 object in one link | Link one target at a time |
| `link relocation overflows its width ... needs --far-calls` | A KR232 call cannot reach its target | Recompile the program and runtime with `--far-calls` |

| `target 'kr32' does not accept assembly input for -c` | `krc -c` was given a `.s` file for KR32 | Pass the `.s` file to `krld` or `krc image` |
| `-S and -c both write to -o; run them separately` | Both output-selecting flags with one `-o` | Run two invocations |
| `recorded path '<path>' is absolute and covered by no --root-map` | A build that passed `--source-root` or `--root-map` included an absolute external root no option covers (an SDK's `-I` tree, for example) | Add `--root-map=<absolute directory>=<token>` for that root, or `--record-absolute-paths` to record the host path |
| `unknown target 'kr128'` | Misspelled target | Use `--list-targets` |
| `error: target 'kr64' has no code generator yet` | Code generation requested for KR64 (`-S` or `-c`) | Use `-fsyntax-only`, `-E`, `--dump-ast`, or `--dump-ir` |

A missing file input is reported before compilation:
`unable to open 'hello.c'`. A diagnostic exits `1`; a usage error exits `2`.

## 14. What the tools do not provide

- **No `-U` or `-include`.** Macros are added with `-D`; there is no way to
  remove a predefined macro or to force-include a header from the command line.
- **No `-g`.** Debug information is always produced and always linked; there is
  no level to turn it off. `--source-root`, `--root-map` (at compile or link
  time), `--record-absolute-paths` (compile time) and `--dump-symbols` are the
  controls that exist.
- **No library search path.** `-L` and a library `-l` do not exist; every runtime
  object is named on the link line. (`krc -l` is a listing request, not a
  library.) `krld` and `krc image` read KRO archives if one is given, eagerly:
  every member is linked, so archives are always whole and `--whole-archive` is
  accepted only as a compatibility no-op. There is no lazy member extraction
  (measured and declined in `docs/runtime-splitting-p4.md` §4), no
  `--no-whole-archive`, and no archiver in the tree.
- **No separate assembler.** `krld` and `krc` assemble `.s` inputs themselves.
- **No incremental build system.** `krc` compiles translation units; dependency
  tracking and rebuild decisions belong to the build system around it.
- **No host C library.** The target sees only the sysroot headers and the
  runtime objects it links; the host's headers and libraries are not visible.
- **No implicit runtime.** `krc -c` does not link for KR32, KR216, or KR232.
- **Deferred debug-format limits.** KDBG scope records have no 64-bit form:
  their start/end are u32 and truncate on images wider than 4 GiB (only
  reachable with the profile-only kr64 target; deferred). KR32 images retain
  the consumed `.debug_info` bridge section (asymmetric with KR216/KR232,
  which drop it); this is retained for compatibility and is deferred bloat
  cleanup, not a correctness issue.

## 15. Where the detail lives

- [../README.md](../README.md) — what the project is and how to build the tools.
- [tree.md](tree.md) — host/target boundary and build output layout.
- [object.md](object.md) — the KRO object and image container.
- [symbols.md](symbols.md) — KDBG symbol and debug data.
- [abi.md](abi.md) — KR32 C/C++ ABI, calling convention, mangling.
- [abi-kr216.md](abi-kr216.md),
  [abi-kr232.md](abi-kr232.md) — per-target ABI details. The removed kr16
  target's profile and ABI remain as history: [abi-kr16.md](abi-kr16.md),
  [targets/kr16.md](targets/kr16.md).
- [targets/kr32.md](targets/kr32.md) — target profiles.
- [host-services.md](host-services.md) — host service calls on KR32, KR216 and KR232.
- [optimize.md](optimize.md) — what `-O1` runs.
- [cxx-front-end-gaps.md](cxx-front-end-gaps.md) — C++ constructs the compiler
  rejects, with reproducers.
- [toolchain-embedding.md](toolchain-embedding.md) — using the compiler as a
  library instead of running `krc`.
