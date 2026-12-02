# kr232

A 32-bit teaching virtual machine: `kr216` 1.0 widened to 32-bit registers and a 4 GiB address
space, with a protected kernel mode and a host-rendered display, console, keyboard and graphics
command set shaped after `kr32`.

**Status.** The machine is implemented and the two drafts are frozen: `kr232-isa.md` and
`kr232-devices.md` are at 1.0, tagged `isa-1.0` and `devices-1.0`; milestones M0–M5 are complete.
The Windows debug gate builds the emulator, the disassembler and the guest kernel, and runs 42
CTest rows, the kernel, package and display rows included. The emulator presents its own display
through `krcm::presenter` (ADR 0074) instead of relying on a debugger: a run with no `--display` and
no `--screenshot` opens the platform window (Win32 on Windows, SDL2 on Linux), `--display=null` runs
the null backend, `--display-source` selects the committed frame or the terminal grid, and
`--screenshot` writes the presented image as a PPM. `--max-steps` defaults to `0`, which means no
limit.

| Document | Version | Holds |
|---|---|---|
| [kr232-isa.md](kr232-isa.md) | 1.0 | the machine: registers, encodings, traps, the memory map, `SYS` |
| [kr232-devices.md](kr232-devices.md) | 1.0 | device registers, the display, the guest packages |
| [kr232-plan.md](kr232-plan.md) | 0.18 | milestone scope, order and exit criteria |
| [kr232-impl.md](kr232-impl.md) | 0.1 | tasks, commands, hosts, the log and gate records |

## Check it

The spec lint is the check that the two drafts still agree with each other. Node is its only
requirement:

```sh
node tools/check-isa.mjs
```

It prints one line and exits 0 when Appendix A's encoding vectors round-trip, Appendix B covers
every first byte, Appendix C tiles the 4 GiB map, both device page tables tile their window, and
every table is well formed.

## Build it

The host build needs CMake 3.28 or newer, Ninja, and MSVC on Windows or GCC on Linux. It links the
installed `krcm::display`, `krcm::vmcli` and `krcm::presenter` packages from the compiler prefix
(`KR232_KRC_PREFIX`; a machine that only compiles the emulator can configure with
`-DKR232_WITH_PRESENTER=OFF`, but such a build cannot run a guest — presentation, headless included,
is the presenter package). The guest kernel and the test fixtures also need `krc` and `krld` from
the sibling `krcompiler` tree. From a Visual Studio developer environment on Windows:

```sh
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug -j 10
ctest --preset windows-msvc-debug
```

`scripts/gate-windows.ps1` is the one-command gate: it runs the lint, configures and builds the
host tree, runs the default suite, and with `-Krc` and `-Krld` it also builds the kernel tree and
runs its 42 rows. On Linux, `bash scripts/gate-linux.sh linux-gcc-debug` runs the same checks
against `krc` and `krld` on `PATH`. `AGENTS.local.md` carries the host and toolchain notes;
`kr232-impl.md` §1 carries every preset and the mirror rule.

## Run it

`kr232 vm <image>` runs an image until the machine stops: the budget defaults to `0`, meaning no
limit, so a guest that never halts runs until it traps or the window is closed. Presentation is on
by default, so the run opens a platform window; headless automation opts out explicitly with a
budget of its own:

```sh
kr232 vm image.kr232 --display=null --max-steps 1000000
```

`--display=null` (or `headless`) selects the presenter's null backend; `--display=window` and
`--display=auto` keep the platform window. `--screenshot shot.ppm` without `--display` stays
headless and writes the last presented image without opening a window. `--help` prints the
generated surface-1 help with every option's default.

## Read next

[AGENTS.md](AGENTS.md) carries the standing rules; [AGENTS.local.md](AGENTS.local.md) carries this
repository's own. The two drafts are the authority for the machine, the plan for the milestones, and
the implementation plan for the work in front of you.
