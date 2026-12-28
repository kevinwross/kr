# KR32 documentation index

Start here, then follow the topic. Each subject has one owner; the other
documents link to it. This index and most of its subsystem documents were
imported with the KR32 component from the pre-merge repository; the current
reference is [KR32ProgrammersReference.md](KR32ProgrammersReference.md), and the
merged tree's documentation index is [../../../docs/README.md](../../../docs/README.md).

| Document | Contents |
| --- | --- |
| [KR32ProgrammersReference.md](KR32ProgrammersReference.md) | **Start here to run a program.** Building an image, running it, the machine a program sees, and every instruction. |
| [KRDbgUserGuide.md](../../../debugger/docs/KRDbgUserGuide.md) | The current embedded `<vm> dbg` debugger: window, source/assembly debugging, display, projects, DAP and headless automation. |
| [isa-v1.md](isa-v1.md) | Frozen v1 instruction encodings, flags, exceptions, control registers, and the machine memory map. |
| [devices.md](devices.md) | Device contract: MMIO map, timer, block, console, serial, framebuffer, keyboard, terminal, graphics, IRQ routing, multicore. |
| [container.md](container.md) | `.kr32` object and executable format, header, sections, symbols, relocations. |
| [host.md](host.md) | Host syscalls, file sandbox, display routing, and the current host-service map. |
| [debug.md](debug.md) | `.debug_info` records and the `DebugSession` the debugger uses. |
| [ui.md](ui.md) | Historical M6 window design (`kr32 gui`, `--os`); the current window is in `KRDbgUserGuide.md`. |
| [terminal.md](terminal.md) | Host terminal and graphics-command devices: register contract and rendering model. |
| [display-abi.md](display-abi.md) | The common display device on kr32: SYS 60 binding, canonical block, debugger and kr32OS user-mode routing, guest runtime/packaging, presentation, transcript and tests. The command semantics are `../../krcm/docs/display-abi.md`. |
| [display.md](display.md) | Framebuffer v2 and host presentation design; the device contract is `devices.md`. |
| [graphics.md](graphics.md) | The graphics and console API presented to guest programs. |
| [testing.md](testing.md) | Test layout, focused runs, and the full gate. |
| [debug-instruments.md](../debug-instruments.md) | `--watch`, `--break`, `--watch-page`, `--watch-fp` and the trace options. |
| [ARM64 build and test](../../../docs/arm64-build-test.md) | Current native ARM64 build/test procedure for the Raspberry Pi builders; historical results are in `arm64-test-log.md`. |

## Where the toolchain lives

The merged tree builds the machine and the toolchain together: KR32 owns the ISA,
emulator, container reader, devices, debugger adapter, guest ABI and KR32OS;
`krc` and `krld` are built from `krc/` in the same repository.

| Subject | Owner |
| --- | --- |
| C and C++ language support, optimizations, roadmap | [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md) (current); `krc/docs/plan.md` and `krc/docs/implementation.md` are imported pre-merge records |
| Guest ABI: calling convention, data layout, TCB, mangling, exceptions | [abi.md](abi.md) — revision 1; `krc/docs/abi.md` inherits it for KR32 |
| Assembler syntax, directives, and object/linker options | [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md); container in [container.md](container.md) |
| Guest libc, headers, templates | [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md); [stdlib.md](../../../krc/docs/stdlib.md) |
| Building and linking a guest program | [KrcKrldUserGuide.md](../../../krc/docs/KrcKrldUserGuide.md) |
| Debugger | [KRDbgUserGuide.md](../../../debugger/docs/KRDbgUserGuide.md); [../debug-instruments.md](../debug-instruments.md) |
| Build, gate and release | [../../../README.md](../../../README.md), [../../../migration.md](../../../migration.md) |
| The six-tree build and gate guide (historical) | [../../../krc/docs/kr-build-instructions.md](../../../krc/docs/kr-build-instructions.md) |

The imported documents below were written when the compiler was in this
repository. They are kept as pointers, not as references:

| Document | Now |
| --- | --- |
| [libc.md](libc.md) | The guest libc comes from the krc sysroot. |
| [templates.md](templates.md) | Template support is the krc C++ front end's. |
| [optimizations.md](optimizations.md) | `-O1` passes are krc's. |
| [roadmap.md](roadmap.md) | Imported compiler roadmap; current status is in the merged tree's records. |
| [cpp-plan.md](cpp-plan.md), [cpp-impl.md](../cpp-impl.md) | Imported history of the M9 C++ plan and tracker. |

## Decision records and history

These record why a decision was made, in the state it was made in. They are not
updated to describe current behaviour.

| Document | Records |
| --- | --- |
| [isa-v1-freeze.md](isa-v1-freeze.md) | The Q9 and Q10 decisions that froze ISA v1. |
| [cxx-gap-signoff.md](cxx-gap-signoff.md) | The C++ corpus differences accepted as permanent. |
| [adopt-krc-log.md](adopt-krc-log.md) | The append-only krc adoption log. |
| [release-note-0.3.0.md](release-note-0.3.0.md) | The 0.3.0 release that removed the built-in toolchain. |
| [release-note-both-toolchains.md](release-note-both-toolchains.md) | The 0.2.0 release that shipped both toolchains. |
| [arm64-test-log.md](arm64-test-log.md) | Append-only ARM64 gate results. |
| [KR32-plan.md](../KR32-plan.md) | Historical architecture and decisions, including sections that predate the krc move. |

## Changing a contract

A device, container, ISA, or ABI change edits its owner document and the code in
the same change. Where a contract is still a proposal, record the open point at
the end of that document rather than in a second place; one owner per contract is
what keeps two documents from disagreeing.
