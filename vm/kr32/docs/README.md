# KR32 documentation index

Start here, then follow the topic. Each subject has one owner; the other
documents link to it.

| Document | Contents |
| --- | --- |
| [KR32ProgrammersReference.md](KR32ProgrammersReference.md) | **Start here to run a program.** Building an image, running it, the machine a program sees, and every instruction. |
| [isa-v1.md](isa-v1.md) | Frozen v1 instruction encodings, flags, exceptions, control registers, and the machine memory map. |
| [devices.md](devices.md) | Device contract: MMIO map, timer, block, console, serial, framebuffer, keyboard, terminal, graphics, IRQ routing, multicore. |
| [container.md](container.md) | `.kr32` object and executable format, header, sections, symbols, relocations. |
| [host.md](host.md) | Host syscalls, file sandbox, shell, and DAP. |
| [debug.md](debug.md) | `.debug_info` records and the `DebugSession` the CLI, GUI, and DAP share. |
| [ui.md](ui.md) | Windowed debugger layout, panels, controls, and headless rendering. |
| [terminal.md](terminal.md) | Host terminal and graphics-command devices: register contract and rendering model. |
| [display-abi.md](display-abi.md) | The common display device on kr32: SYS 60 binding, canonical block, debugger and kr32OS user-mode routing, guest runtime/packaging, presentation, transcript and tests. The command semantics are `../../krcm/docs/display-abi.md`. |
| [display.md](display.md) | Framebuffer v2 and host presentation design; the device contract is `devices.md`. |
| [graphics.md](graphics.md) | The graphics and console API presented to guest programs. |
| [testing.md](testing.md) | Test layout, focused runs, and the full gate. |
| [debug-instruments.md](../debug-instruments.md) | `--watch`, `--break`, `--watch-page`, `--watch-fp` and the trace options. |
| [HowToDebugUsingKR32.md](../HowToDebugUsingKR32.md) | Running and debugging an externally built `.kr32` image with the CLI, DAP, and GUI. |
| [arm64-tester.md](arm64-tester.md) | Instructions for the ARM64 tester; results go in `arm64-test-log.md`. |

## Where the toolchain lives

KR32 owns the machine: the ISA, the emulator, the container reader, the devices,
the debugger, the guest ABI, and KR32OS. Guest C/C++, the assembler, the linker,
the C runtime and the C++ support library are owned by KRCompiler, which ships
`krc` and `krld` and the `krc-toolchain` package.

| Subject | Owner |
| --- | --- |
| C and C++ language support, optimizations, roadmap | KRCompiler `docs/plan.md`, `docs/implementation.md` |
| Guest ABI: calling convention, data layout, TCB, mangling, exceptions | [abi.md](abi.md) — revision 1; KRCompiler's `docs/abi.md` inherits it for KR32 |
| Assembler syntax, directives, and object/linker options | KRCompiler `docs/krc-user-manual.md` |
| Guest libc, headers, templates | KRCompiler `docs/krc-user-manual.md` |
| Building and linking a guest program | KRCompiler `docs/krc-user-manual.md` |
| The six-tree build and gate guide | KRCompiler `docs/kr-build-instructions.md` |

The in-repo documents below were written when the compiler was in this
repository. They are kept as pointers, not as references:

| Document | Now |
| --- | --- |
| [libc.md](libc.md) | The guest libc comes from the krc sysroot. |
| [templates.md](templates.md) | Template support is the krc C++ front end's. |
| [optimizations.md](optimizations.md) | `-O1` passes are krc's. |
| [roadmap.md](roadmap.md) | Compiler roadmap status is KRCompiler's. |
| [cpp-plan.md](cpp-plan.md), [cpp-impl.md](../cpp-impl.md) | The M9 C++ plan and tracker now live in KRCompiler. |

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
| [handoff-2026-11-19.md](../handoff-2026-11-19.md) | The 2026-11-19 session handoff, kept for its history. |
| [KR32-plan.md](../KR32-plan.md) | Historical architecture and decisions, including sections that predate the krc move. |

## Changing a contract

A device, container, ISA, or ABI change edits its owner document and the code in
the same change. Where a contract is still a proposal, record the open point at
the end of that document rather than in a second place; one owner per contract is
what keeps two documents from disagreeing.
